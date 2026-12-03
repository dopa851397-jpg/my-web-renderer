# MW — Ultra Desktop Framework's Single Build System

MW is **the one build system** that owns the project's entire lifecycle:
project discovery, manifests, Module Registry, dependency resolution,
Precision Build planning, codegen orchestration (WebIDL/mojom), C/C++
compilation, linking, caching, incremental builds, tests, packaging, and
final Windows application production. There is no second build system
(no GN, no Ninja — see `BUILD_SYSTEM_REMOVAL.md` and `BUILD_SYSTEM.md`).

## Status (this increment: v0.1.0 core)

Implemented and unit-tested (dependency-free C++17):

| Piece | File | Notes |
|---|---|---|
| Strict-JSON parser/serializer, canonical (sorted-key) dump | `src/json.{h,cpp}` | manifests & fingerprints |
| SHA-256 (FIPS 180-4, known vectors tested) | `src/sha256.{h,cpp}` | content hashing |
| Project manifest + Module Registry model | `src/manifest.{h,cpp}` | `mw.json` + registry JSON |
| Precision Build resolver | `src/resolve.{h,cpp}` | feature→module selection, transitive deps, exclusion safety rules, deterministic topological order, cycle detection |
| Build Fingerprint | `src/fingerprint.{h,cpp}` | deterministic hash over manifest+registry+plan (mw-fingerprint-v1) |
| CLI | `src/main.cpp` | `version` / `plan` / `fingerprint` / `doctor` |
| Tests | `tests/test_mw.cpp` | `make test` |
| Example registry + app | `examples/` | mirrors RUNTIME_ARCHITECTURE.md modules |

Not yet implemented (roadmap in `BUILD_SYSTEM.md`): compile/link execution,
codegen orchestration (hooks into `tools/codegen/webidl_pipeline.py`), build
cache, incremental builds, MSVC toolchain driver, packaging.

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
```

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