// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// MW-2: Code generation orchestration.
//
// MW owns the codegen lifecycle: a declarative registry of generators
// (script + args + inputs + outputs + deps), content-hash based input
// stamping, a content-addressed store (CAS) for output blobs, per-generator
// state, incremental skip, file-level materialization (unchanged outputs keep
// their mtime), stale/missing detection, and fingerprint integration.
//
// Upstream generator semantics are untouched: MW invokes the restored
// Chromium/V8 tools with the exact arguments upstream BUILD.gn defines; MW
// only manages state, dependencies, caching, and results.

#ifndef MW_SRC_CODEGEN_H_
#define MW_SRC_CODEGEN_H_

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "cas.h"
#include "filehash.h"
#include "json.h"

namespace mw {

// ---------------------------------------------------------------- registry --

struct GeneratorInputs {
  std::vector<std::string> files;       // repo-relative files (stamped)
  std::string resolve_list;             // repo-relative list file; each line
                                        // is a repo-relative file to stamp
  std::vector<std::string> list_extra_files;  // extra repo-relative files
                                        // appended to the resolved list when
                                        // the engine materializes @LIST@
  std::vector<std::string> tool_dirs;   // repo-relative dirs hashed whole
  // repo-relative paths copied into the generator's staging dir before the
  // script runs (files as-is; directories recursively). Entry syntax:
  //   "<src-rel>"                 -> copied to <stage>/<src-rel>
  //   "<src-rel>::<dest-rel>"     -> copied to <stage>/<dest-rel>
  // Copied paths are content-stamped as inputs. Mirrors upstream GN's
  // shared target_gen_dir semantics (e.g. mojom parser modules feeding the
  // bindings generator) without losing hermetic staging.
  std::vector<std::string> stage_copy;
};

struct GeneratorOutputs {
  std::string base;                     // gen-root-relative output base dir
  std::vector<std::string> files;       // explicit files under base
  std::vector<std::string> scan;        // dirs under base, enumerated after run
  // Suffixes skipped when enumerating scan dirs (e.g. "-module" for the
  // mojom parsers' compiled-module files that stage_copy brings into the
  // generator's staging tree but which belong to another generator).
  std::vector<std::string> scan_exclude;
};

// MW-6d: per-generator output contract — the audited postconditions MW
// enforces. "Exit code 0" is never sufficient: a generator that exits 0 but
// produces missing, empty, truncated, or marker-less outputs is a FAILURE.
// Enforced in two places:
//   1. RunGenerator — checked against the staged outputs BEFORE anything is
//      put into CAS or recorded in state (a violating run is marked failed).
//   2. Verify (`mw codegen-verify`) — re-checked against the recorded
//      outputs on disk (catches partial/stale state from older runs).
// Clauses are registry data with provenance notes; the contract is audit
// policy, not generator semantics, so it is deliberately NOT part of
// ToIdentityJson (changing a contract never forces a rerun).
struct GenContract {
  bool enabled = false;                 // true iff a "contract" object exists
  size_t min_files = 1;                 // total outputs must be >= this
  size_t min_bytes = 1;                 // every output must be >= this many
                                        // bytes (catches 0-byte/partial)
  std::vector<std::string> contains;    // every output must contain each
                                        // marker (raw-bytes substring)
  std::string magic_hex;                // required leading bytes (hex, even
                                        // length; "" = no magic clause)
  std::vector<std::string> expect;      // generator-relative paths that must
                                        // be recorded (plugs the silent
                                        // skip of missing declared files)
  std::string notes;                    // provenance of markers/floors
};

struct CodegenGenerator {
  std::string name;
  std::string script;                   // repo-relative
  std::string interpreter = "python3";
  bool enabled = true;                  // false => catalog-only registration
                                        // (described for audit, never run)
  std::vector<std::string> args;        // placeholders: @repo@ @gen@ @stage@
                                        // @mw@ @LIST@
  std::vector<std::string> deps;        // generator names (run first)
  GeneratorInputs inputs;
  GeneratorOutputs outputs;
  GenContract contract;                 // MW-6d output contract (optional)
  std::vector<std::string> pythonpath;  // repo-relative dirs for PYTHONPATH
  int timeout_sec = 3600;
  std::string notes;                    // informational only

  static CodegenGenerator FromJson(const Json& j, std::string* err);
  Json ToIdentityJson() const;  // canonical semantic identity (no notes)
};

struct CodegenRegistry {
  std::vector<CodegenGenerator> generators;  // execution order
  std::map<std::string, size_t> index;
  std::string source_path;
  std::string source_bytes;  // raw file content (for fingerprinting)

  static bool LoadFile(const std::string& path, CodegenRegistry* out,
                       std::string* err);
};

// ------------------------------------------------------------------- state --

struct GeneratorState {
  std::string status = "never";  // built | failed | never
  std::string inputs_hash;
  std::string outputs_hash;
  std::map<std::string, std::string> outputs;  // repo-rel path -> sha256
  long long duration_ms = 0;
  std::string last_run_utc;
  std::string command;  // informational
  std::string log_path;
  std::string error;
};

class CodegenStateStore {
 public:
  std::map<std::string, GeneratorState> generators;
  // Build cache (crosses runs): inputs_hash -> outputs_hash, and the full
  // output sets needed to restore from the CAS without rerunning scripts.
  std::map<std::string, std::string> cache;  // inputs_hash -> outputs_hash
  std::map<std::string, std::map<std::string, std::string>> output_sets;
  std::string path;

  bool HasCacheHit(const std::string& inputs_hash,
                   std::string* outputs_hash) const;
  void RecordCache(const std::string& inputs_hash,
                   const std::map<std::string, std::string>& outputs);
  // Bounds the cache. Entries whose inputs_hash is in |protect| (referenced
  // by a current generator state) are never evicted.
  void PruneCache(size_t max_entries,
                  const std::vector<std::string>& protect = {});

  bool Load(const std::string& path);  // false => no state file (fresh start)
  bool Save(const std::string& path) const;
  Json ToJson() const;
  static bool FromJson(const Json& j, CodegenStateStore* out,
                       std::string* err);
};

// ------------------------------------------------------------------ engine --

struct CodegenOptions {
  std::string repo_root;  // absolute
  std::string gen_dir;    // absolute (default <repo_root>/gen)
  std::string mw_root;    // absolute (default <repo_root>/.mw)
  bool force = false;
  bool dry_run = false;
};

enum class GenDecision {
  kUpToDate,
  kRun,
  kRunForced,
  kCacheHit,  // inputs hash matches a previous successful build
  kFailedPrev,
  kNoState,
  kInputMissing,
  kDepFailed,
  kCatalog,   // registered but not wired (enabled=false): described, never run
};

const char* DecisionName(GenDecision d);

struct GenPlanEntry {
  std::string name;
  GenDecision decision = GenDecision::kRun;
  std::string reason;
  size_t input_file_count = 0;
  uint64_t input_bytes = 0;
  std::string inputs_hash;
  std::vector<std::string> missing_inputs;
};

struct MaterializeStats {
  size_t outputs_total = 0;
  size_t written = 0;       // content changed -> rewritten
  size_t identical = 0;     // already up to date (mtime preserved)
  size_t removed_stale = 0; // old-state outputs no longer produced
  uint64_t removed_bytes = 0;
  std::vector<std::string> stale_removed;
};

struct GeneratorRunResult {
  std::string name;
  bool ok = false;
  bool ran = false;          // false => skipped (up-to-date)
  bool from_cache = false;   // outputs all present via CAS (no script run)
  long long duration_ms = 0;
  MaterializeStats materialize;
  std::string error;
};

struct CodegenRunReport {
  std::vector<GenPlanEntry> plan;
  std::vector<GeneratorRunResult> results;
  std::string state_path;
  std::string outputs_hash;  // aggregate over ran+skipped generators
  bool ok = false;
};

class CodegenEngine {
 public:
  CodegenEngine(const CodegenRegistry& registry, CodegenOptions options, Cas* cas);

  // Stamps inputs; returns canonical inputs hash. Missing files are recorded
  // in |missing| (engine treats them as hard errors for running generators).
  std::string ComputeInputsHash(const CodegenGenerator& g,
                                std::vector<FileStamp>* stamps_out,
                                std::vector<std::string>* missing_out,
                                size_t* file_count_out, uint64_t* bytes_out) const;

  // Plans a single generator (decision + reason).
  GenPlanEntry PlanGenerator(const CodegenGenerator& g,
                             const CodegenStateStore& state) const;

  // Full plan (all generators, or |only| when non-empty).
  std::vector<GenPlanEntry> PlanAll(const CodegenStateStore& state,
                                    const std::string& only) const;

  // Runs generators in registry order (respecting deps). When |only| is set,
  // runs just that generator (deps must already be satisfied on disk).
  CodegenRunReport Run(const CodegenStateStore& prior,
                       const std::string& only, bool write_state);

  // Verifies recorded outputs exist with matching hashes, and re-checks the
  // generator's output contract (MW-6d) against what is on disk.
  struct VerifyIssue {
    std::string generator;
    std::string path;
    std::string problem;  // missing | drift | no-state | contract | count
    std::string detail;   // human-readable contract clause that failed
  };
  std::vector<VerifyIssue> Verify(const CodegenStateStore& state,
                                  const std::string& only) const;

  // One violated contract clause. |rel| is the generator-relative output
  // path ("" for generator-level clauses like min_files).
  struct ContractViolation {
    std::string rel;
    std::string detail;
  };

  // Checks |g|'s contract against candidate outputs. |files| are
  // (generator-relative path, filesystem path to read) pairs — staged files
  // during a run, materialized files during verify. Returns violations in a
  // deterministic order; empty means the contract holds.
  std::vector<ContractViolation> CheckContract(
      const CodegenGenerator& g,
      const std::vector<std::pair<std::string, std::string>>& files) const;

  // Deletes recorded outputs (+ optionally state/cas/staging/logs).
  struct CleanStats {
    size_t outputs_removed = 0;
    uint64_t bytes_freed = 0;
    bool state_removed = false;
    bool cas_purged = false;
    uint64_t cas_bytes_freed = 0;
    bool staging_removed = false;
    bool logs_removed = false;
  };
  CleanStats Clean(const CodegenStateStore& state, bool outputs, bool state_file,
                   bool cas, bool staging, bool logs);

  // Aggregate outputs hash for fingerprinting (canonical over state).
  static std::string StateOutputsHash(const CodegenStateStore& state);

 private:
  bool RunGenerator(const CodegenGenerator& g, GeneratorState* state,
                    GeneratorRunResult* result, std::string* materialized_list_path,
                    const std::string& inputs_hash,
                    const CodegenStateStore* cache_store);
  std::string Substitute(const std::string& in, const std::string& stage) const;
  std::vector<std::pair<std::string, std::string>> EnumerateStagingOutputs(
      const CodegenGenerator& g, const std::string& stage) const;
  FileStamp ToolDirHash(const std::string& rel) const;

  const CodegenRegistry& registry_;
  CodegenOptions options_;
  Cas* cas_;
  mutable std::map<std::string, FileStamp> tool_dir_memo_;
};

}  // namespace mw

#endif  // MW_SRC_CODEGEN_H_