# MW — Ultra Desktop Framework's Single Build System

MW is **the one build system** that owns the project's entire lifecycle:
project discovery, manifests, Module Registry, dependency resolution,
Precision Build planning, codegen orchestration (WebIDL/mojom), C/C++
compilation, linking, caching, incremental builds, tests, packaging, and
final Windows application production. There is no second build system
(no GN, no Ninja — see `BUILD_SYSTEM_REMOVAL.md` and `BUILD_SYSTEM.md`).

## Status (this increment: v0.4.0 — MW-4 C++ compile/link backend)

Implemented and unit-tested (dependency-free C++17):

| Piece | File | Notes |
|---|---|---|
| Strict-JSON parser/serializer, canonical (sorted-key) dump | `src/json.{h,cpp}` | manifests & fingerprints |
| SHA-256 (FIPS 180-4, known vectors tested) | `src/sha256.{h,cpp}` | content hashing |
| Project manifest + Module Registry model | `src/manifest.{h,cpp}` | `mw.json` + registry JSON |
| Precision Build resolver | `src/resolve.{h,cpp}` | feature→module selection, transitive deps, exclusion safety rules, deterministic topological order, cycle detection |
| Build Fingerprint | `src/fingerprint.{h,cpp}` | deterministic hash over manifest+registry+plan (v1) + optional codegen state (v2, `--codegen-state`) |
| File hashing helpers | `src/filehash.{h,cpp}` | file/dir/file-set/IDL-list content hashes; `__pycache__`/`*.pyc` excluded; atomic writes |
| Content-Addressed Store (CAS) | `src/cas.{h,cpp}` | Bazel-style local object cache `objects/<2hex>/<sha>`; dedup; materialize-by-content (unchanged files keep mtime) |
| Process runner | `src/process.{h,cpp}` | POSIX fork/exec + pipes; monotonic-clock deadline, drain-to-EOF on POLLHUP/ERR/NVAL, SIGKILL timeout, cooperative 1 ms poll sleep (no CPU spin — fixes child starvation under tight cgroups); Windows backend lands with the MSVC increment (honest stub error) |
| **Codegen orchestration (MW-2/3)** | `src/codegen.{h,cpp}` | generator registry, per-generator input stamping (incl. `stage_copy` staged inputs + `tool_dirs`), state DB, incremental skip, build cache, CAS materialization, stale removal, `scan_exclude`, catalog-only generators (`enabled=false`), verify/clean, fingerprint fold-in |
| **C++ compile/link backend (MW-4)** | `src/compile.{h,cpp}` | toolchain discovery (`$MW_CXX` → cl.exe → clang++ → g++), `mw-build-v1` manifest, per-object stamps (source+flags+toolchain identity+`.d` dep sets), object workspace + CAS object/output/`.d` cache, incremental compilation (only changed TUs recompile), static libraries (`ar rcsD` deterministic, `rcs` fallback), linking, build-cache restore (missing/tampered outputs materialize from CAS with **no toolchain run**), failure gating + diagnostics, `--force` / `--target` / dry-run plan. MSVC command shapes implemented per documented conventions but **not claimed verified until run on Windows** |
| CLI | `src/main.cpp` | `version` / `plan` / `fingerprint` / `doctor` / `codegen` / `codegen-plan` / `codegen-verify` / `codegen-clean` / `build` / `build-plan` |
| Tests | `tests/test_mw.cpp` | `make test` — 392 checks incl. synthetic codegen pipelines and a real sandbox compile/archive/link/run suite (incremental per-TU reuse, header dep tracking, unaffected-target isolation, CAS restore, tamper healing, determinism, failure gating, retry, state round-trip) |
| Example registry + app | `examples/` | mirrors RUNTIME_ARCHITECTURE.md modules |
| Demo build manifest | `../../mw_build.json` + `../../examples/hello_mw/` + `../../examples/v8_base_probe/` | the repo's actually compiled, archived, linked and run targets: demo lib+exe (MW-4) and **`v8_base` — the first real engine-component library (V8 15.8 `src/base` sources, C++20) plus a probe that links and verifies real V8 code** (MW-6b) |

Codegen **registries** (both loaded and merged by every `mw codegen*`
command; `--registry` is repeatable to override):

- `tools/codegen/mw_codegen.json` — WebIDL pipeline (9 generators: 2
  testing-IDL makers, 4 IDL collectors, database, generate, validate — each
  mirroring one upstream Chromium invocation verbatim).
- `tools/codegen/mw_codegen_mojom.json` — **MW-3**: the
  `//mojo/public/mojom/base` target chain (5 wired generators: C++ template
  precompile, parser, message-ids, shared, main C++ generate) mirroring the
  upstream `mojom()` template actions from
  `mojo/public/tools/bindings/mojom.gni` @ chromium`1de57fa1972`, plus 7
  **catalog-only** generators (Java/TS/JS precompile+generate, type
  mappings) registered with neutral input/output descriptions so no upstream
  generator is silently dropped. See the registry `description` for the
  documented neutral adaptations (`-d ""` + repo-relative filelist ≡ upstream
  rebased paths; `stage_copy` ≡ shared `root_gen_dir`; `--check-imports`
  omitted as GN-only).
- `tools/codegen/mw_buildflags.json` — **MW-6a**: the 9 generated
  `*buildflags.h` headers that Chromium `base`/`partition_alloc` sources
  include (driven by the restored upstream `write_buildflag_header.py`
  scripts, blob-SHA provenance, never modified; the GN templates that drove
  them are build infrastructure and not ported). Flag-value tables encode a
  documented host x64/Linux release configuration; every value's GN
  expression is recorded in `tools/codegen/buildflags/README.md`.

Not yet implemented (roadmap in `BUILD_SYSTEM.md`): engine-module build
graphs (MW-6: real blink/v8/mojo source paths from the module registry),
packaging (MW-7), reports (MW-8), parallel per-target job execution, and a
**Windows-verified** MSVC path (command shapes exist; per the charter, no MSVC
success is claimed until it has actually run on Windows).

## Bootstrap build (host tool only)

```bash
cd tools/mw
make          # builds ./mw
make test     # builds & runs unit tests
```

This Makefile bootstraps **only the mw binary itself** (same philosophy as
upstream bootstrapping GN). Everything else in the project will be built by
`mw` once the execution layer lands.

## Usage

```bash
# Resolve a plan (which modules are included/excluded and why):
./mw plan --manifest examples/minimal_app/mw.json \
          --registry examples/module_registry.json

# Deterministic build fingerprint:
./mw fingerprint --manifest examples/minimal_app/mw.json \
                 --registry examples/module_registry.json

# Environment/source audit:
./mw doctor --root ../..

# Codegen, owned by MW — WebIDL (MW-2) + mojom (MW-3), from repo root.
# Both registries are loaded & merged automatically; --registry (repeatable)
# overrides. Catalog-only generators are planned/described but never run.
./tools/mw/mw codegen      --root .            # run the full pipeline (incremental)
./tools/mw/mw codegen-plan --root .            # plan only: what would run & why
./tools/mw/mw codegen      --root . --task generate_bindings --force
./tools/mw/mw codegen      --root . --task mojom_generate_base_cpp
./tools/mw/mw codegen-verify --root .          # outputs match recorded hashes?
./tools/mw/mw codegen-clean --root . --all     # outputs+state+cas+staging+logs

# Fold codegen state into the build fingerprint (schema mw-fingerprint-v2):
./mw fingerprint --manifest examples/minimal_app/mw.json \
                 --registry examples/module_registry.json \
                 --codegen-state ../../.mw/state/codegen.json

# C++ build (MW-4), from repo root — compiles, archives, links, caches:
./tools/mw/mw build-plan --root .           # dry run: what would build & why
./tools/mw/mw build      --root .           # incremental build (JSON report)
./tools/mw/mw build      --root . --target mw_demo_app
./tools/mw/mw build      --root . --force   # full rebuild (deterministic)
```

State layout (all git-ignored): `.mw/state/codegen.json` (per-generator
state + build cache), `.mw/state/build.json` (per-target/object build state
+ build cache), `.mw/build/<target>/` (disposable object + `.d` workspace),
`.mw/staging/<gen>/` (hermetic codegen write target, deleted after
materialization), `.mw/logs/<gen>.log` (full generator output),
`.mw-cache/objects/` (CAS blobs shared by codegen and build).

## Design rules (binding, from the project charter)

1. **No second build system.** MW manages discovery, analysis, resolution,
   generation, compilation orchestration, state, and results. External
   compilers (MSVC/clang) and linkers are *tools invoked by MW*, never
   independent entry points.
2. **C++ first.** New tooling is C++17, no external dependencies (this
   includes JSON and SHA-256 — deliberately vendored-in-house for hermetic
   builds on Windows without package managers).
3. **Precision Build safety.** A module may only be excluded if it is
   `optional` **and** no selected module depends on it; every include/exclude
   carries a human-readable reason; unresolved features/deps are hard errors.
4. **Determinism.** Plan order and fingerprints are reproducible: canonical
   JSON (sorted keys), id-sorted outputs, tie-broken topological order.
5. **Regenerable, never committed generated code.** Build outputs live under
   `gen/` / `out/` (git-ignored).