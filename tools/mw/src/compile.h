// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// MW-4: the C/C++ compile & link backend inside MW.
//
// MW owns the whole build lifecycle: target discovery from a declarative
// build manifest, toolchain discovery (MSVC cl.exe on Windows, clang++/g++
// on host), per-object input stamping (source + flags + toolchain identity +
// header dependency sets parsed from compiler-generated .d files), an object
// workspace, CAS-backed object/output cache, incremental compilation (only
// changed translation units recompile), static libraries, linking, and
// diagnostics. External compilers/linkers are tools invoked BY MW — never a
// second build system.
//
// Platform honesty (see BUILD_SYSTEM.md):
//   - POSIX (gcc/clang): implemented and tested end-to-end on this host.
//   - MSVC (cl.exe/lib.exe/link.exe): command shapes implemented per the
//     documented MSVC conventions (response files, /showIncludes dep
//     parsing); CANNOT be tested on this Linux host and is therefore NOT
//     claimed as working until run on Windows (charter rule: never claim
//     MSVC success without running it).

#ifndef MW_SRC_COMPILE_H_
#define MW_SRC_COMPILE_H_

#include <map>
#include <string>
#include <vector>

#include "cas.h"

namespace mw {

// ---------------------------------------------------------------- toolchain --

struct Toolchain {
  // Compiler adapter selector. Each kind is an ADAPTER inside MW: the
  // BuildEngine interface (manifest, state, CAS, reports) is unified, but
  // command construction, version probing and dep parsing are per-adapter
  // because the compilers do not share flag surfaces or behavior:
  //   "msvc"  - cl.exe/lib.exe/link.exe, response files, /showIncludes deps
  //   "clang" - clang++ driver, GCC-compatible flags, .d dep files
  //   "gcc"   - g++/c++ driver, same flag family as clang (shared POSIX path)
  //   "zig"   - `zig c++` (clang 22 driver + bundled libc++), `zig ar`;
  //             flag-compatible with the POSIX path, but the driver is a
  //             two-word argv and the version probe is `zig version`.
  //             Zig is NEVER in the default discovery order (opt-in via
  //             $MW_CXX / $MW_TOOLCHAIN) until V8-wide compatibility is
  //             proven — see PROGRESS.md cycle 14.
  std::string kind;     // "msvc" | "clang" | "gcc" | "zig"
  std::string cxx;      // compiler binary (PATH-resolved name or abs path)
  std::string archiver; // "ar" (POSIX) / "lib.exe" (MSVC); unused for zig
                        // (the zig adapter invokes `<cxx> ar` directly)
  std::string version;  // first line of the compiler's version probe

  // Everything that can change compiled bytes: identity feeds every hash.
  std::string identity() const { return kind + "|" + cxx + "|" + version; }
  bool valid() const { return !kind.empty() && !cxx.empty(); }
};

// Discovery order: $MW_CXX override, then MSVC cl.exe (Windows only,
// requires a Developer environment), then clang++, then g++.
// |err| receives a human-readable reason on failure.
bool DiscoverToolchain(std::string* err, Toolchain* out);

// Maps a compiler binary to its MW adapter kind ("zig" | "clang" | "gcc").
// $MW_TOOLCHAIN forces the kind when set; otherwise the binary basename
// decides ("zig"/"zig.exe" -> zig, anything mentioning "clang" -> clang,
// everything else -> gcc). Exposed for unit tests of the adapter dispatch.
std::string DetectCompilerKind(const std::string& cxx);

// ------------------------------------------------------------------ manifest --

struct BuildTarget {
  std::string name;
  // "executable" | "static_library" | "action" (MW-8).
  // An "action" runs |command| (argv, cwd = repo root) to produce |outputs|
  // from |inputs| — the MW-native equivalent of a GN action, used for V8's
  // generator chain (torque, mksnapshot) without GN/Ninja as a parallel
  // build system. Actions have no sources/archives; other targets may list
  // an action in |deps| for ordering (the action produces no archive to
  // link, only outputs on disk + a content stamp).
  std::string type;
  std::vector<std::string> sources;  // repo-relative .cpp/.c/.S files
  std::vector<std::string> includes; // repo-relative -I dirs
  std::vector<std::string> defines;  // -D entries (NAME or NAME=VALUE)
  std::vector<std::string> deps;     // other targets (libraries or actions)
  // Raw positional flags, EXECUTABLE-LINK ONLY (appended after the objects
  // and dep archives). "libs" entries are convenience -l entries (e.g.
  // "pthread" -> -lpthread); "flags"/"ldflags" pass through verbatim
  // (e.g. "-pthread", "-Wl,--start-group"). V8's link lines need -pthread
  // and group markers that the fixed command shape cannot express.
  std::vector<std::string> libs;
  std::vector<std::string> flags;
  std::vector<std::string> ldflags;
  std::string std = "c++17";         // language standard
  // Action-only fields (ignored, and sources rejected, for libraries):
  std::vector<std::string> command;  // argv[0..n], run with cwd = repo root
  std::vector<std::string> inputs;   // repo-relative files/dirs (stamped)
  std::vector<std::string> outputs;  // repo-relative files/dirs (verified)
};

struct BuildManifest {
  std::string schema;  // "mw-build-v1"
  std::vector<BuildTarget> targets;
  std::map<std::string, size_t> index;

  bool LoadFile(const std::string& path, std::string* err);
};

// --------------------------------------------------------------------- state --

struct ObjectState {
  std::string source;      // repo-relative source path
  std::string base_hash;   // sha256(source content + flags + toolchain)
  std::string dep_hash;    // sha256 of the header set recorded in the .d
  std::string dep_list_hash;  // sha256 of the .d file's dependency LIST itself
                              // (catches header add/remove even when contents
                              // are unchanged)
  std::string obj_sha;     // CAS hash of the object file
  std::string dep_file;    // path of the stored .d (under mw_root)
  std::string dep_d_sha;   // CAS hash of the .d file content: dependency
                           // verification still works when the disposable
                           // workspace .d was deleted (objects + deps then
                           // restore purely from CAS)
};

struct TargetState {
  std::string status;        // "built" | "failed"
  std::string toolchain;     // toolchain identity at build time
  std::string inputs_hash;   // target-level stamp (see BuildEngine)
  std::string output_sha;    // CAS hash of the archive/executable; for an
                             // action: content stamp over all output hashes
  std::string output_path;   // repo-relative materialized path ("" for actions)
  // Action targets only: repo-relative output path -> sha256 of its content
  // (a directory output maps to its recursive tree hash). Verified on every
  // up-to-date check so tampering with generated files is detected.
  std::map<std::string, std::string> action_outputs;
  std::vector<ObjectState> objects;
  long long duration_ms = 0;
  std::string last_run_utc;
  std::string command;       // last link/archive command line
  std::string error;
  std::string diagnostics;   // trimmed compiler diagnostics on failure
};

class BuildStateStore {
 public:
  std::string path;
  std::map<std::string, TargetState> targets;

  bool Load(const std::string& path);
  bool Save(const std::string& path) const;
};

// -------------------------------------------------------------------- engine --

struct BuildOptions {
  std::string repo_root;
  std::string out_dir;    // materialization root (default <repo_root>/out)
  std::string mw_root;    // .mw dir: state + object workspace
  std::string cas_root;   // shared CAS root (.mw-cache)
  bool force = false;
  int timeout_sec = 1800;
  // MW-8: parallel compilation within a target. 1 (default) keeps the
  // historical serial behavior; <=0 means "as many as the host has".
  // Objects are compiled by worker threads; CAS puts, dependency hashing
  // and state recording stay on the calling thread, so results are
  // deterministic and byte-identical to the serial build (verified by
  // TestBuildParallel).
  int jobs = 1;
};

enum class BuildDecision {
  kUpToDate,
  kBuild,          // compile/link needed
  kBuildForced,
  kFailedPrev,     // retry after previous failure
  kDepFailed,      // a dependency target did not build in this run
  kInputMissing,
  kNoState,
};

struct BuildPlanEntry {
  std::string name;
  BuildDecision decision = BuildDecision::kBuild;
  std::string reason;
  size_t sources_total = 0;
  size_t sources_stale = 0;  // objects that would recompile
};

struct BuildResult {
  std::string name;
  bool ok = false;
  bool ran = false;          // a compiler/archiver/linker ran in this build
  std::vector<std::string> compiled;  // sources compiled this run
  std::vector<std::string> reused;    // objects reused (workspace or CAS)
  std::string output_path;             // repo-relative
  long long duration_ms = 0;
  std::string error;
  std::string diagnostics;
};

struct BuildReport {
  bool ok = false;
  Toolchain toolchain;
  std::vector<BuildPlanEntry> plan;
  std::vector<BuildResult> results;
  std::string state_path;
  // MW-9: when Build() aborts at toolchain discovery, the reason used to
  // vanish (main.cpp only printed it in plan mode) and CI saw a bare
  // skeleton report with toolchain "||" - run 47313066287. Serialized and
  // echoed to stderr so the next red run names its own cause.
  std::string toolchain_error;
};

class BuildEngine {
 public:
  BuildEngine(const BuildManifest& manifest, const BuildOptions& options,
              Cas* cas)
      : manifest_(manifest), options_(std::move(options)), cas_(cas) {}

  // Builds all targets (or |only|), in dependency order. Catalog semantics:
  // a target whose dependency failed is never built nor reported up-to-date.
  BuildReport Build(const BuildStateStore& prior, const std::string& only,
                    bool write_state);

  // Dry-run plan: what would build and why (no compiler invoked).
  std::vector<BuildPlanEntry> PlanAll(const BuildStateStore& state) const;

  // Discovers the toolchain if not already done (idempotent). Build() and
  // the build-plan CLI call this; returns false with |err| when no compiler
  // is available.
  bool EnsureToolchain(std::string* err);

  // Toolchain used by this engine instance (discovered at construction).
  const Toolchain& toolchain() const { return toolchain_; }
  bool toolchain_ok() const { return toolchain_.valid(); }
  const std::string& toolchain_error() const { return toolchain_error_; }

 private:
  struct ObjectPlan {
    ObjectState state;          // prior state (if any)
    std::string source_abs;
    std::string obj_path;       // workspace object path
    std::string dep_path;       // workspace .d path
    std::string base_hash;      // recomputed base hash
    std::string dep_hash;       // recomputed dep-content hash ("" if no .d)
    std::string dep_list_hash;  // recomputed dep-list hash ("" if no .d)
    bool up_to_date = false;
    std::string missing;        // human-readable missing-input reason
  };

  std::string BaseHash(const BuildTarget& t, const std::string& source_abs,
                       const std::string& source_rel) const;
  // Parses a GCC/clang .d file into (target, deps). Returns false on parse
  // failure. Handles backslash-escaped spaces per makefile conventions.
  static bool ParseDepFile(const std::string& path, std::string* target,
                           std::vector<std::string>* deps);
  // Hashes the dependency set listed in |dep_path| (content hashes of every
  // listed file that exists; missing files make the hash reflect absence).
  std::string DepSetHash(const std::string& dep_path) const;
  std::string DepListHash(const std::string& dep_path) const;

  bool CompileObject(const BuildTarget& t, const ObjectPlan& op,
                     std::string* command_out, std::string* diagnostics_out);
  bool ArchiveOrLink(const BuildTarget& t,
                     const std::vector<std::string>& obj_paths,
                     const std::vector<std::string>& dep_archives,
                     const std::string& out_abs, std::string* command_out,
                     std::string* diagnostics_out);
  std::vector<std::string> CompileArgs(const BuildTarget& t,
                                       const std::string& source_abs,
                                       const std::string& obj_path,
                                       const std::string& dep_path) const;
  std::string OutputRelPath(const BuildTarget& t) const;

  // MW-8: shared stamping/decision logic for "action" targets, used by both
  // Build() and PlanAll() so dry-runs and real runs can never diverge.
  struct ActionPlan {
    BuildDecision decision = BuildDecision::kBuild;
    std::string reason;
    std::string inputs_hash;  // command + input trees + dependency stamps
  };
  ActionPlan PlanAction(const BuildTarget& t, const BuildStateStore& state,
                        bool dep_failed) const;

  const BuildManifest& manifest_;
  BuildOptions options_;
  Cas* cas_;
  Toolchain toolchain_;
  std::string toolchain_error_;
};

}  // namespace mw

#endif  // MW_SRC_COMPILE_H_