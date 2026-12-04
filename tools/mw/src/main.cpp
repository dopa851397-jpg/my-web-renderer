// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// MW — the single build system of Ultra Desktop Framework.
//
// This binary is the MW core. It currently implements:
//   mw version                                  — print version
//   mw plan      --manifest F --registry F      — resolve + print plan JSON
//   mw fingerprint --manifest F --registry F    — build fingerprint JSON
//                  [--codegen-state F]            (folds in codegen state)
//   mw doctor    [--root DIR]                   — environment/source audit
//   mw codegen     [--root DIR] [opts]          — run codegen (MW-2)
//   mw codegen-plan[--root DIR] [opts]          — plan only (no execution)
//   mw codegen-verify [--root DIR] [--task N]   — verify outputs vs state
//   mw codegen-clean [--root DIR] [--outputs|--state|--cas|--staging|--logs|--all]

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "cas.h"
#include "codegen.h"
#include "compile.h"
#include "fingerprint.h"
#include "json.h"
#include "manifest.h"
#include "resolve.h"
#include "sha256.h"

namespace fs = std::filesystem;

namespace {

constexpr const char* kMwVersion = "0.4.0";

std::string ReadFile(const std::string& path, bool* ok) {
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    *ok = false;
    return {};
  }
  std::stringstream ss;
  ss << f.rdbuf();
  *ok = true;
  return ss.str();
}

int WriteOut(const std::string& text, const std::string& out_path) {
  if (out_path.empty() || out_path == "-") {
    std::cout << text << "\n";
    return 0;
  }
  std::ofstream f(out_path, std::ios::binary);
  if (!f) {
    std::cerr << "error: cannot write " << out_path << "\n";
    return 2;
  }
  f << text << "\n";
  return 0;
}

void Usage() {
  std::cerr <<
      "MW — Ultra Desktop Framework build system " << kMwVersion << "\n"
      "\n"
      "usage:\n"
      "  mw version\n"
      "  mw plan      --manifest <mw.json> --registry <registry.json> [--out F|-]\n"
      "  mw fingerprint --manifest <mw.json> --registry <registry.json>\n"
      "                [--codegen-state <state.json>] [--out F|-]\n"
      "  mw doctor    [--root <dir>]\n"
      "  mw codegen      [--root <repo>] [--registry <codegen.json>]\n"
      "                  [--gen-dir <dir>] [--mw-root <dir>] [--cas-root <dir>]\n"
      "                  [--task <name>] [--force] [--dry-run] [--json-out F|-]\n"
      "  mw codegen-plan [--root <repo>] [same options as codegen]\n"
      "  mw codegen-verify [--root <repo>] [--task <name>] [--json-out F|-]\n"
      "  mw codegen-clean [--root <repo>] [--outputs] [--state] [--cas]\n"
      "                  [--staging] [--logs] [--all]\n"
      "  mw build       [--root <repo>] [--manifest <mw_build.json>] [--target <name>]\n"
      "                 [--force] [--jobs N] [--out F|-]\n"
      "  mw build-plan  [--root <repo>] [--manifest <mw_build.json>] [--out F|-]\n";
}

bool HasFlag(int argc, char** argv, const char* name, std::string* value) {
  // argv here is already shifted past the subcommand (argv[0] may be a flag).
  std::string arg = "--";
  arg += name;
  for (int i = 0; i < argc; ++i) {
    std::string a = argv[i];
    if (a == arg && i + 1 < argc) {
      *value = argv[++i];
      return true;
    }
    if (a.rfind(arg + "=", 0) == 0) {
      *value = a.substr(arg.size() + 1);
      return true;
    }
  }
  return false;
}

// Loads manifest+registry or reports the error. Returns false on failure.
bool LoadInputs(const std::string& manifest_path,
                const std::string& registry_path, mw::ProjectManifest* pm,
                mw::Registry* registry, std::string* manifest_bytes,
                std::string* registry_bytes, std::string* err) {
  bool ok = false;
  *manifest_bytes = ReadFile(manifest_path, &ok);
  if (!ok) {
    *err = "cannot read manifest: " + manifest_path;
    return false;
  }
  *registry_bytes = ReadFile(registry_path, &ok);
  if (!ok) {
    *err = "cannot read registry: " + registry_path;
    return false;
  }
  std::string parse_err;
  mw::Json mj = mw::Json::Parse(*manifest_bytes, &parse_err);
  if (!parse_err.empty()) {
    *err = manifest_path + ": " + parse_err;
    return false;
  }
  *pm = mw::ProjectManifest::FromJson(mj, err);
  if (!err->empty()) return false;
  if (!mw::Registry::LoadFile(registry_path, registry, err)) return false;
  return true;
}

int CmdPlan(int argc, char** argv) {
  std::string manifest_path, registry_path, out = "-";
  if (!HasFlag(argc, argv, "manifest", &manifest_path) ||
      !HasFlag(argc, argv, "registry", &registry_path)) {
    std::cerr << "error: --manifest and --registry are required\n";
    Usage();
    return 2;
  }
  HasFlag(argc, argv, "out", &out);

  mw::ProjectManifest pm;
  mw::Registry registry;
  std::string manifest_bytes, registry_bytes, err;
  if (!LoadInputs(manifest_path, registry_path, &pm, &registry,
                  &manifest_bytes, &registry_bytes, &err)) {
    std::cerr << "error: " << err << "\n";
    return 2;
  }
  mw::Plan plan = mw::ResolveProject(pm, registry);
  int rc = WriteOut(plan.ToJson().Dump(2), out);
  if (!plan.ok()) {
    for (const auto& e : plan.errors) std::cerr << "error: " << e << "\n";
    return rc ? rc : 1;
  }
  return rc;
}

int CmdFingerprint(int argc, char** argv) {
  std::string manifest_path, registry_path, out = "-", codegen_state;
  if (!HasFlag(argc, argv, "manifest", &manifest_path) ||
      !HasFlag(argc, argv, "registry", &registry_path)) {
    std::cerr << "error: --manifest and --registry are required\n";
    Usage();
    return 2;
  }
  HasFlag(argc, argv, "out", &out);
  bool want_codegen_state =
      HasFlag(argc, argv, "codegen-state", &codegen_state);

  mw::ProjectManifest pm;
  mw::Registry registry;
  std::string manifest_bytes, registry_bytes, err;
  if (!LoadInputs(manifest_path, registry_path, &pm, &registry,
                  &manifest_bytes, &registry_bytes, &err)) {
    std::cerr << "error: " << err << "\n";
    return 2;
  }
  mw::Plan plan = mw::ResolveProject(pm, registry);

  // MW-2: fold the codegen state (generated-code hashes) into the
  // fingerprint when requested. Deterministic: same state => same hash.
  std::string codegen_outputs_hash;
  if (want_codegen_state) {
    mw::CodegenStateStore state;
    if (!state.Load(codegen_state)) {
      std::cerr << "error: cannot read codegen state: " << codegen_state
                << " (run `mw codegen` first)\n";
      return 2;
    }
    codegen_outputs_hash = mw::CodegenEngine::StateOutputsHash(state);
  }

  mw::Fingerprint fp = mw::ComputeFingerprint(
      pm, registry, plan, manifest_bytes, registry_bytes, codegen_outputs_hash);
  return WriteOut(fp.ToJsonString(2), out);
}

int CmdDoctor(int argc, char** argv) {
  std::string root = ".";
  HasFlag(argc, argv, "root", &root);
  std::vector<std::pair<std::string, bool>> checks;
  const char* dirs[] = {"blink", "v8", "skia", "net", "base", "mojo", "ui",
                        "third_party/blink/renderer/bindings/scripts",
                        "third_party/blink/renderer/build/scripts",
                        "tools/idl_parser",
                        "tools/codegen/webidl_pipeline.py",
                        "gen/third_party/blink/renderer/bindings"};
  for (const char* d : dirs)
    checks.emplace_back(d, fs::exists(fs::path(root) / d));

  const char* tools[] = {"python3", "g++", "clang++", "cl.exe", "node", "git"};
  const char* path_env = std::getenv("PATH");
#ifdef _WIN32
  char sep = ';';
#else
  char sep = ':';
#endif
  for (const char* t : tools) {
    bool found = false;
    if (path_env) {
      std::string p(path_env);
      size_t start = 0;
      while (start <= p.size()) {
        size_t s = p.find(sep, start);
        if (s == std::string::npos) s = p.size();
        fs::path cand = fs::path(p.substr(start, s - start)) / t;
        std::error_code ec;
        if (fs::exists(cand, ec)) { found = true; break; }
        start = s + 1;
      }
    }
    checks.emplace_back(std::string("tool:") + t, found);
  }

  std::vector<mw::Json> arr;
  int missing = 0;
  for (const auto& [name, ok] : checks) {
    std::map<std::string, mw::Json> m;
    m["check"] = mw::Json::String(name);
    m["present"] = mw::Json::Bool(ok);
    arr.push_back(mw::Json::Object(m));
    if (!ok) missing++;
  }
  std::map<std::string, mw::Json> root_map;
  root_map["root"] = mw::Json::String(root);
  root_map["checks"] = mw::Json::Array(arr);
  root_map["missing_count"] = mw::Json::Number(static_cast<double>(missing),
                                               std::to_string(missing));
  std::cout << mw::Json::Object(root_map).Dump(2) << "\n";
  return 0;
}

// ------------------------------------------------------------------ MW-2 ---

struct CodegenPaths {
  std::string repo_root;
  std::vector<std::string> registry_paths;  // repeatable --registry
  std::string gen_dir;
  std::string mw_root;
  std::string cas_root;
  std::string state_path;
};

// Collects every occurrence of --registry (repeatable). When absent, the
// default registries are used: the WebIDL pipeline registry, the mojom
// registry, and the MW-6a buildflags registry (MW owns all registered codegen
// from one command).
bool LoadCodegenPaths(int argc, char** argv, CodegenPaths* p) {
  std::string root = ".";
  HasFlag(argc, argv, "root", &root);
  std::error_code ec;
  p->repo_root = fs::absolute(root, ec).string();
  if (ec) {
    std::cerr << "error: bad --root: " << root << "\n";
    return false;
  }
  const std::string flag = "--registry";
  for (int i = 0; i < argc; ++i) {
    std::string a = argv[i];
    if (a == flag && i + 1 < argc) p->registry_paths.push_back(argv[++i]);
    else if (a.rfind(flag + "=", 0) == 0)
      p->registry_paths.push_back(a.substr(flag.size() + 1));
  }
  if (p->registry_paths.empty()) {
    p->registry_paths.push_back(
        p->repo_root + "/tools/codegen/mw_codegen.json");
    p->registry_paths.push_back(
        p->repo_root + "/tools/codegen/mw_codegen_mojom.json");
    p->registry_paths.push_back(
        p->repo_root + "/tools/codegen/mw_buildflags.json");
  }
  p->gen_dir = p->repo_root + "/gen";
  HasFlag(argc, argv, "gen-dir", &p->gen_dir);
  p->mw_root = p->repo_root + "/.mw";
  HasFlag(argc, argv, "mw-root", &p->mw_root);
  p->cas_root = p->repo_root + "/.mw-cache";
  HasFlag(argc, argv, "cas-root", &p->cas_root);
  p->state_path = p->mw_root + "/state/codegen.json";
  return true;
}

// Loads and merges all registries (generator names are globally unique;
// dependency order = load order, deps must appear earlier).
bool LoadMergedRegistry(const CodegenPaths& paths, mw::CodegenRegistry* out,
                        std::string* err) {
  out->generators.clear();
  out->index.clear();
  for (const auto& rp : paths.registry_paths) {
    mw::CodegenRegistry single;
    if (!mw::CodegenRegistry::LoadFile(rp, &single, err)) return false;
    for (auto& g : single.generators) {
      if (out->index.count(g.name)) {
        *err = "duplicate generator \"" + g.name + "\" across registries";
        return false;
      }
      out->index[g.name] = out->generators.size();
      out->generators.push_back(g);
    }
  }
  // Cross-registry validation.
  for (const auto& g : out->generators) {
    for (const auto& d : g.deps) {
      auto it = out->index.find(d);
      if (it == out->index.end()) {
        *err = "generator \"" + g.name + "\" depends on unknown \"" + d + "\"";
        return false;
      }
      if (g.enabled && !out->generators[it->second].enabled) {
        *err = "generator \"" + g.name + "\" depends on catalog-only \"" + d +
               "\" (not wired)";
        return false;
      }
      if (it->second > out->index.at(g.name)) {
        *err = "generator \"" + g.name + "\" depends on \"" + d +
               "\" which is ordered later";
        return false;
      }
    }
  }
  return true;
}

std::string JsonOfPlan(const std::vector<mw::GenPlanEntry>& plan) {
  std::vector<mw::Json> arr;
  for (const auto& e : plan) {
    std::vector<mw::Json> missing;
    for (const auto& m : e.missing_inputs) missing.push_back(mw::Json::String(m));
    std::map<std::string, mw::Json> m;
    m["name"] = mw::Json::String(e.name);
    m["decision"] = mw::Json::String(mw::DecisionName(e.decision));
    m["reason"] = mw::Json::String(e.reason);
    m["input_files"] = mw::Json::Number(
        static_cast<double>(e.input_file_count),
        std::to_string(e.input_file_count));
    m["input_bytes"] = mw::Json::Number(
        static_cast<double>(e.input_bytes), std::to_string(e.input_bytes));
    m["inputs_sha256"] = mw::Json::String(e.inputs_hash);
    m["missing_inputs"] = mw::Json::Array(missing);
    arr.push_back(mw::Json::Object(m));
  }
  return mw::Json::Array(arr).Dump(2);
}

int CmdCodegen(int argc, char** argv, bool plan_only) {
  CodegenPaths paths;
  if (!LoadCodegenPaths(argc, argv, &paths)) return 2;
  std::string out = "-", task;
  HasFlag(argc, argv, "out", &out);
  HasFlag(argc, argv, "json-out", &out);
  HasFlag(argc, argv, "task", &task);
  bool force = false, dry = false;
  for (int i = 0; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--force") force = true;
    if (a == "--dry-run" || a == "--plan") dry = true;
  }
  if (plan_only) dry = true;

  mw::CodegenRegistry registry;
  std::string err;
  if (!LoadMergedRegistry(paths, &registry, &err)) {
    std::cerr << "error: " << err << "\n";
    return 2;
  }
  if (!task.empty() && !registry.index.count(task)) {
    std::cerr << "error: unknown codegen task \"" << task << "\"\n";
    return 2;
  }

  mw::CodegenOptions options;
  options.repo_root = paths.repo_root;
  options.gen_dir = paths.gen_dir;
  options.mw_root = paths.mw_root;
  options.force = force;
  options.dry_run = dry || plan_only;

  mw::Cas cas(paths.cas_root);
  mw::CodegenEngine engine(registry, options, &cas);

  mw::CodegenStateStore state;
  state.Load(paths.state_path);  // missing => fresh start (not an error)

  if (dry) {
    auto plan = engine.PlanAll(state, task);
    std::map<std::string, mw::Json> root;
    root["repo_root"] = mw::Json::String(paths.repo_root);
    {
      std::string rps;
      for (const auto& rp : paths.registry_paths)
        rps += (rps.empty() ? "" : ",") + rp;
      root["registries"] = mw::Json::String(rps);
    }
    root["gen_dir"] = mw::Json::String(paths.gen_dir);
    root["mw_root"] = mw::Json::String(paths.mw_root);
    root["cas_root"] = mw::Json::String(paths.cas_root);
    root["state_path"] = mw::Json::String(paths.state_path);
    root["force"] = mw::Json::Bool(force);
    root["plan"] = mw::Json::Parse(JsonOfPlan(plan), &err);
    std::map<std::string, mw::Json> counts;
    int run = 0, up = 0;
    for (const auto& e : plan) {
      bool will_run = e.decision != mw::GenDecision::kUpToDate &&
                      e.decision != mw::GenDecision::kInputMissing;
      if (will_run) ++run; else ++up;
    }
    counts["generators"] = mw::Json::Number(
        static_cast<double>(plan.size()), std::to_string(plan.size()));
    counts["to_run"] = mw::Json::Number(static_cast<double>(run),
                                        std::to_string(run));
    counts["up_to_date"] = mw::Json::Number(static_cast<double>(up),
                                            std::to_string(up));
    root["counts"] = mw::Json::Object(counts);
    std::map<std::string, mw::Json> ordered;
    ordered["ok"] = mw::Json::Bool(true);
    ordered["codegen"] = mw::Json::Object(root);
    return WriteOut(mw::Json::Object(ordered).Dump(2), out);
  }

  auto report = engine.Run(state, task, true);
  std::vector<mw::Json> results;
  for (const auto& r : report.results) {
    std::map<std::string, mw::Json> m;
    m["name"] = mw::Json::String(r.name);
    m["ok"] = mw::Json::Bool(r.ok);
    m["ran"] = mw::Json::Bool(r.ran);
    m["from_cache"] = mw::Json::Bool(r.from_cache);
    m["duration_ms"] = mw::Json::Number(
        static_cast<double>(r.duration_ms), std::to_string(r.duration_ms));
    std::map<std::string, mw::Json> mat;
    mat["outputs_total"] = mw::Json::Number(
        static_cast<double>(r.materialize.outputs_total),
        std::to_string(r.materialize.outputs_total));
    mat["written"] = mw::Json::Number(
        static_cast<double>(r.materialize.written),
        std::to_string(r.materialize.written));
    mat["identical"] = mw::Json::Number(
        static_cast<double>(r.materialize.identical),
        std::to_string(r.materialize.identical));
    mat["removed_stale"] = mw::Json::Number(
        static_cast<double>(r.materialize.removed_stale),
        std::to_string(r.materialize.removed_stale));
    m["materialize"] = mw::Json::Object(mat);
    if (!r.error.empty()) m["error"] = mw::Json::String(r.error);
    results.push_back(mw::Json::Object(m));
  }
  std::map<std::string, mw::Json> root;
  root["ok"] = mw::Json::Bool(report.ok);
  root["repo_root"] = mw::Json::String(paths.repo_root);
  {
    std::string rps;
    for (const auto& rp : paths.registry_paths)
      rps += (rps.empty() ? "" : ",") + rp;
    root["registries"] = mw::Json::String(rps);
  }
  root["gen_dir"] = mw::Json::String(paths.gen_dir);
  root["mw_root"] = mw::Json::String(paths.mw_root);
  root["cas_root"] = mw::Json::String(paths.cas_root);
  root["state_path"] = mw::Json::String(report.state_path);
  root["plan"] = mw::Json::Parse(JsonOfPlan(report.plan), &err);
  root["results"] = mw::Json::Array(results);
  root["outputs_sha256"] = mw::Json::String(report.outputs_hash);
  return WriteOut(mw::Json::Object(root).Dump(2), out) == 0
             ? (report.ok ? 0 : 1)
             : 2;
}

int CmdCodegenVerify(int argc, char** argv) {
  CodegenPaths paths;
  if (!LoadCodegenPaths(argc, argv, &paths)) return 2;
  std::string out = "-", task;
  HasFlag(argc, argv, "out", &out);
  HasFlag(argc, argv, "json-out", &out);
  HasFlag(argc, argv, "task", &task);

  mw::CodegenRegistry registry;
  std::string err;
  if (!LoadMergedRegistry(paths, &registry, &err)) {
    std::cerr << "error: " << err << "\n";
    return 2;
  }
  mw::CodegenOptions options;
  options.repo_root = paths.repo_root;
  options.gen_dir = paths.gen_dir;
  options.mw_root = paths.mw_root;
  mw::Cas cas(paths.cas_root);
  mw::CodegenEngine engine(registry, options, &cas);

  mw::CodegenStateStore state;
  if (!state.Load(paths.state_path)) {
    std::cerr << "error: no codegen state at " << paths.state_path
              << " (run `mw codegen` first)\n";
    return 2;
  }
  auto issues = engine.Verify(state, task);
  std::vector<mw::Json> arr;
  for (const auto& i : issues) {
    std::map<std::string, mw::Json> m;
    m["generator"] = mw::Json::String(i.generator);
    m["path"] = mw::Json::String(i.path);
    m["problem"] = mw::Json::String(i.problem);
    if (!i.detail.empty()) m["detail"] = mw::Json::String(i.detail);
    arr.push_back(mw::Json::Object(m));
  }
  std::map<std::string, mw::Json> root;
  root["ok"] = mw::Json::Bool(issues.empty());
  root["state_path"] = mw::Json::String(paths.state_path);
  root["issue_count"] = mw::Json::Number(static_cast<double>(issues.size()),
                                         std::to_string(issues.size()));
  root["issues"] = mw::Json::Array(arr);
  WriteOut(mw::Json::Object(root).Dump(2), out);
  return issues.empty() ? 0 : 1;
}

int CmdCodegenClean(int argc, char** argv) {
  CodegenPaths paths;
  if (!LoadCodegenPaths(argc, argv, &paths)) return 2;
  bool outputs = false, state_file = false, cas_clean = false, staging = false,
       logs = false, all = false;
  for (int i = 0; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--outputs") outputs = true;
    else if (a == "--state") state_file = true;
    else if (a == "--cas") cas_clean = true;
    else if (a == "--staging") staging = true;
    else if (a == "--logs") logs = true;
    else if (a == "--all") all = true;
  }
  if (!all && !outputs && !state_file && !cas_clean && !staging && !logs) {
    std::cerr << "error: nothing selected; pass --outputs/--state/--cas/"
                 "--staging/--logs or --all\n";
    return 2;
  }
  if (all) outputs = state_file = cas_clean = staging = logs = true;

  mw::CodegenRegistry registry;
  std::string err;
  if (!LoadMergedRegistry(paths, &registry, &err)) {
    std::cerr << "error: " << err << "\n";
    return 2;
  }
  mw::CodegenOptions options;
  options.repo_root = paths.repo_root;
  options.gen_dir = paths.gen_dir;
  options.mw_root = paths.mw_root;
  mw::Cas cas(paths.cas_root);
  mw::CodegenEngine engine(registry, options, &cas);

  mw::CodegenStateStore state;
  state.Load(paths.state_path);  // may be absent; still clean dirs
  auto stats = engine.Clean(state, outputs, state_file, cas_clean, staging,
                            logs);
  std::map<std::string, mw::Json> m;
  m["outputs_removed"] = mw::Json::Number(
      static_cast<double>(stats.outputs_removed),
      std::to_string(stats.outputs_removed));
  m["bytes_freed"] = mw::Json::Number(
      static_cast<double>(stats.bytes_freed), std::to_string(stats.bytes_freed));
  m["cas_bytes_freed"] = mw::Json::Number(
      static_cast<double>(stats.cas_bytes_freed),
      std::to_string(stats.cas_bytes_freed));
  m["state_removed"] = mw::Json::Bool(stats.state_removed);
  m["staging_removed"] = mw::Json::Bool(stats.staging_removed);
  m["logs_removed"] = mw::Json::Bool(stats.logs_removed);
  std::cout << mw::Json::Object(m).Dump(2) << "\n";
  return 0;
}

// MW-4: C/C++ compile & link backend CLI.
int CmdBuild(int argc, char** argv, bool plan_only) {
  std::string root = ".";
  HasFlag(argc, argv, "root", &root);
  std::error_code ec;
  std::string repo_root = fs::absolute(root, ec).string();
  if (ec) {
    std::cerr << "error: bad --root: " << root << "\n";
    return 2;
  }
  std::string manifest = repo_root + "/mw_build.json";
  HasFlag(argc, argv, "manifest", &manifest);
  std::string target;
  HasFlag(argc, argv, "target", &target);
  std::string out = "-";
  HasFlag(argc, argv, "out", &out);
  HasFlag(argc, argv, "json-out", &out);
  bool force = false;
  for (int i = 0; i < argc; ++i)
    if (std::string(argv[i]) == "--force") force = true;

  // MW-8: parallel compilation within a target. Default 1 (historical
  // serial behavior); 0 means "one worker per host core"; N > 1 caps it.
  int jobs = 1;
  std::string jobs_s;
  if (HasFlag(argc, argv, "jobs", &jobs_s)) {
    bool bad = jobs_s.empty();
    long v = 0;
    if (!bad) {
      v = std::strtol(jobs_s.c_str(), nullptr, 10);
      if (v < 0 || v > 4096 || std::to_string(v) != jobs_s) bad = true;
    }
    if (bad) {
      std::cerr << "error: --jobs wants a non-negative integer, got \""
                << jobs_s << "\"\n";
      return 2;
    }
    jobs = static_cast<int>(v);
  }

  mw::BuildManifest bm;
  std::string err;
  if (!bm.LoadFile(manifest, &err)) {
    std::cerr << "error: " << err << "\n";
    return 2;
  }
  if (!target.empty() && !bm.index.count(target)) {
    std::cerr << "error: unknown build target \"" << target << "\"\n";
    return 2;
  }

  mw::BuildOptions options;
  options.repo_root = repo_root;
  options.out_dir = repo_root + "/out";
  HasFlag(argc, argv, "out-dir", &options.out_dir);
  options.mw_root = repo_root + "/.mw";
  HasFlag(argc, argv, "mw-root", &options.mw_root);
  options.cas_root = repo_root + "/.mw-cache";
  HasFlag(argc, argv, "cas-root", &options.cas_root);
  options.force = force;
  options.jobs = jobs;

  mw::Cas cas(options.cas_root);
  mw::BuildEngine engine(bm, options, &cas);

  mw::BuildStateStore state;
  state.Load((fs::path(options.mw_root) / "state" / "build.json").string());

  if (plan_only) {
    std::string tc_err;
    if (!engine.EnsureToolchain(&tc_err)) {
      std::cerr << "error: " << tc_err << "\n";
      return 2;
    }
    auto plan = engine.PlanAll(state);
    std::vector<mw::Json> planj;
    for (const auto& p : plan) {
      std::map<std::string, mw::Json> m;
      m["name"] = mw::Json::String(p.name);
      const char* dn = "build";
      switch (p.decision) {
        case mw::BuildDecision::kUpToDate: dn = "up-to-date"; break;
        case mw::BuildDecision::kBuild: dn = "build"; break;
        case mw::BuildDecision::kBuildForced: dn = "build (forced)"; break;
        case mw::BuildDecision::kFailedPrev:
          dn = "build (retry after failure)";
          break;
        case mw::BuildDecision::kDepFailed: dn = "dep-failed"; break;
        case mw::BuildDecision::kInputMissing: dn = "input-missing"; break;
        case mw::BuildDecision::kNoState: dn = "build (no state)"; break;
      }
      m["decision"] = mw::Json::String(dn);
      m["reason"] = mw::Json::String(p.reason);
      m["sources_total"] = mw::Json::Number(
          static_cast<double>(p.sources_total), std::to_string(p.sources_total));
      m["sources_stale"] = mw::Json::Number(
          static_cast<double>(p.sources_stale), std::to_string(p.sources_stale));
      planj.push_back(mw::Json::Object(m));
    }
    std::map<std::string, mw::Json> rootj;
    rootj["ok"] = mw::Json::Bool(true);
    rootj["repo_root"] = mw::Json::String(repo_root);
    rootj["manifest"] = mw::Json::String(manifest);
    rootj["state_path"] = mw::Json::String(
        (fs::path(options.mw_root) / "state" / "build.json").string());
    rootj["toolchain"] = mw::Json::String(engine.toolchain().identity());
    rootj["plan"] = mw::Json::Array(planj);
    int rc = WriteOut(mw::Json::Object(rootj).Dump(2), out);
    return rc;
  }

  auto report = engine.Build(state, target, true);
  std::vector<mw::Json> results;
  for (const auto& r : report.results) {
    std::map<std::string, mw::Json> m;
    m["name"] = mw::Json::String(r.name);
    m["ok"] = mw::Json::Bool(r.ok);
    m["ran"] = mw::Json::Bool(r.ran);
    m["duration_ms"] = mw::Json::Number(
        static_cast<double>(r.duration_ms), std::to_string(r.duration_ms));
    m["output_path"] = mw::Json::String(r.output_path);
    std::vector<mw::Json> compiled, reused;
    for (const auto& s : r.compiled) compiled.push_back(mw::Json::String(s));
    for (const auto& s : r.reused) reused.push_back(mw::Json::String(s));
    m["compiled"] = mw::Json::Array(compiled);
    m["reused"] = mw::Json::Array(reused);
    if (!r.error.empty()) m["error"] = mw::Json::String(r.error);
    if (!r.diagnostics.empty())
      m["diagnostics"] = mw::Json::String(r.diagnostics);
    results.push_back(mw::Json::Object(m));
  }
  std::vector<mw::Json> planj;
  for (const auto& p : report.plan) {
    std::map<std::string, mw::Json> m;
    m["name"] = mw::Json::String(p.name);
    const char* dn = "build";
    switch (p.decision) {
      case mw::BuildDecision::kUpToDate: dn = "up-to-date"; break;
      case mw::BuildDecision::kBuild: dn = "build"; break;
      case mw::BuildDecision::kBuildForced: dn = "build (forced)"; break;
      case mw::BuildDecision::kFailedPrev: dn = "build (retry after failure)"; break;
      case mw::BuildDecision::kDepFailed: dn = "dep-failed"; break;
      case mw::BuildDecision::kInputMissing: dn = "input-missing"; break;
      case mw::BuildDecision::kNoState: dn = "build (no state)"; break;
    }
    m["decision"] = mw::Json::String(dn);
    m["reason"] = mw::Json::String(p.reason);
    m["sources_total"] = mw::Json::Number(
        static_cast<double>(p.sources_total), std::to_string(p.sources_total));
    m["sources_stale"] = mw::Json::Number(
        static_cast<double>(p.sources_stale), std::to_string(p.sources_stale));
    planj.push_back(mw::Json::Object(m));
  }
  std::map<std::string, mw::Json> rootj;
  rootj["ok"] = mw::Json::Bool(report.ok);
  rootj["repo_root"] = mw::Json::String(repo_root);
  rootj["manifest"] = mw::Json::String(manifest);
  rootj["state_path"] = mw::Json::String(report.state_path);
  rootj["toolchain"] = mw::Json::String(report.toolchain.identity());
  // MW-9: a toolchain-discovery abort used to be invisible - the report was
  // a bare skeleton (toolchain "||", empty plan/results) with no error text
  // (CI run 47313066287). Echo it to stderr and serialize it.
  if (!report.toolchain_error.empty()) {
    std::cerr << "error: " << report.toolchain_error << "\n";
    rootj["toolchain_error"] = mw::Json::String(report.toolchain_error);
  }
  rootj["plan"] = mw::Json::Array(planj);
  rootj["results"] = mw::Json::Array(results);
  int rc = WriteOut(mw::Json::Object(rootj).Dump(2), out);
  return rc == 0 ? (report.ok ? 0 : 1) : rc;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    Usage();
    return 2;
  }
  std::string cmd = argv[1];
  if (cmd == "version") {
    std::cout << "mw " << kMwVersion << "\n";
    return 0;
  }
  if (cmd == "plan") return CmdPlan(argc - 2, argv + 2);
  if (cmd == "fingerprint") return CmdFingerprint(argc - 2, argv + 2);
  if (cmd == "doctor") return CmdDoctor(argc - 2, argv + 2);
  if (cmd == "codegen") return CmdCodegen(argc - 2, argv + 2, false);
  if (cmd == "codegen-plan") return CmdCodegen(argc - 2, argv + 2, true);
  if (cmd == "codegen-verify") return CmdCodegenVerify(argc - 2, argv + 2);
  if (cmd == "codegen-clean") return CmdCodegenClean(argc - 2, argv + 2);
  if (cmd == "build") return CmdBuild(argc - 2, argv + 2, false);
  if (cmd == "build-plan") return CmdBuild(argc - 2, argv + 2, true);
  if (cmd == "help" || cmd == "--help" || cmd == "-h") {
    Usage();
    return 0;
  }
  std::cerr << "error: unknown command \"" << cmd << "\"\n";
  Usage();
  return 2;
}