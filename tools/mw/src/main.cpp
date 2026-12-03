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
//   mw doctor    [--root DIR]                   — environment/source audit
//
// Later increments (see BUILD_SYSTEM.md): codegen orchestration, compile/
// link execution, caching, incremental builds, packaging.

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "fingerprint.h"
#include "json.h"
#include "manifest.h"
#include "resolve.h"
#include "sha256.h"

namespace fs = std::filesystem;

namespace {

constexpr const char* kMwVersion = "0.1.0";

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
      "  mw fingerprint --manifest <mw.json> --registry <registry.json> [--out F|-]\n"
      "  mw doctor    [--root <dir>]\n";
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
  mw::Fingerprint fp =
      mw::ComputeFingerprint(pm, registry, plan, manifest_bytes, registry_bytes);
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
  if (cmd == "help" || cmd == "--help" || cmd == "-h") {
    Usage();
    return 0;
  }
  std::cerr << "error: unknown command \"" << cmd << "\"\n";
  Usage();
  return 2;
}