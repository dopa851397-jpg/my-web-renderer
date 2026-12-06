// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// MW-4: C/C++ compile & link backend (see compile.h for platform honesty).

#include "compile.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <sstream>
#include <thread>

#include "filehash.h"
#include "json.h"
#include "platform_process.h"
#include "sha256.h"

namespace fs = std::filesystem;

namespace mw {

namespace {

long long NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::string UtfNow() {
  auto now = std::chrono::system_clock::now();
  auto t = std::chrono::system_clock::to_time_t(now);
  std::ostringstream os;
  os << std::put_time(std::gmtime(&t), "%Y-%m-%dT%H:%M:%SZ");
  return os.str();
}

std::string RelGeneric(const fs::path& p, const fs::path& base) {
  std::error_code ec;
  std::string r = fs::relative(p, base, ec).generic_string();
  if (ec || r.empty()) r = p.generic_string();
  return r;
}

std::string FirstLine(const std::string& s) {
  size_t nl = s.find('\n');
  return nl == std::string::npos ? s : s.substr(0, nl);
}

// Keeps lines that look like compiler diagnostics (error/fatal), bounded to
// |max_lines| lines. Used for honest failure reporting.
std::string ExtractDiagnostics(const std::string& output, size_t max_lines) {
  std::ostringstream os;
  size_t kept = 0;
  std::istringstream is(output);
  std::string line;
  while (std::getline(is, line) && kept < max_lines) {
    if (line.find("error") != std::string::npos ||
        line.find("Error") != std::string::npos ||
        line.find("fatal") != std::string::npos)
      os << line << "\n";
  }
  return os.str();
}

ProcessResult RunTool(const std::vector<std::string>& argv,
                      const std::string& cwd, int timeout_sec) {
  ProcessOptions o;
  o.cwd = cwd;
  o.timeout_sec = timeout_sec;
  return RunProcess(argv, o);
}

std::string SourceStem(const std::string& source_rel) {
  fs::path p(source_rel);
  std::string stem = p.stem().string();
  std::replace(stem.begin(), stem.end(), '.', '_');
  return stem;
}

// MW-8: workspace object/dep-file name for a source. The stem alone collides
// when two sources in one target share a basename (V8 is full of those:
// src/compiler/x64/backend.cc vs src/compiler/arm64/backend.cc, multiple
// builtins-*.cc families, ...), which would make them overwrite each other's
// .o/.d. A short content-independent hash of the repo-relative source path
// keeps names unique and stable across runs (it is a path property, not a
// content property, so it never invalidates stamps).
std::string WorkspaceName(const std::string& source_rel) {
  return SourceStem(source_rel) + "-" + Sha256Hex(source_rel).substr(0, 12);
}

bool IsAsmSource(const std::string& source_rel) {
  fs::path p(source_rel);
  std::string ext = p.extension().string();
  return ext == ".S" || ext == ".s";
}

// Content stamp for one input/output entry: a file hashes to its sha256; a
// directory hashes to sha256 over the sorted (repo-relative path, file sha256)
// list, so adds/removes/changes inside it all move the stamp. Missing paths
// report an error through |err|.
bool HashPathTree(const std::string& abs_path, std::string* hash_out,
                  std::string* err) {
  std::error_code ec;
  if (!fs::exists(abs_path, ec)) {
    *err = "path not found: " + abs_path;
    return false;
  }
  if (fs::is_regular_file(abs_path, ec)) {
    FileStamp sf = HashFile(abs_path);
    if (!sf.exists) {
      *err = "cannot hash file: " + abs_path;
      return false;
    }
    *hash_out = sf.sha256;
    return true;
  }
  if (!fs::is_directory(abs_path, ec)) {
    *err = "not a file or directory: " + abs_path;
    return false;
  }
  std::vector<std::pair<std::string, std::string>> entries;
  fs::recursive_directory_iterator it(abs_path, fs::directory_options::skip_permission_denied, ec), end;
  if (ec) {
    *err = "cannot walk directory: " + abs_path + " (" + ec.message() + ")";
    return false;
  }
  for (; it != end; it.increment(ec)) {
    if (ec) {
      *err = "directory walk failed in " + abs_path + " (" + ec.message() + ")";
      return false;
    }
    if (!it->is_regular_file(ec)) continue;
    FileStamp sf = HashFile(it->path().string());
    if (!sf.exists) continue;  // unreadable file: absence is part of the stamp
    std::string rel = RelGeneric(it->path(), fs::path(abs_path).parent_path());
    entries.emplace_back(rel, sf.sha256);
  }
  std::sort(entries.begin(), entries.end());
  std::ostringstream os;
  for (const auto& [rel, sha] : entries) os << rel << ":" << sha << "\n";
  *hash_out = Sha256Hex(os.str());
  return true;
}

}  // namespace

// --------------------------------------------------------------- toolchain --

// Maps a compiler binary to its MW adapter kind. $MW_TOOLCHAIN forces the
// kind (escape hatch for renamed binaries / wrapper scripts); otherwise the
// binary basename decides: "zig" -> zig adapter, anything mentioning
// "clang" -> clang, everything else -> gcc. The MSVC adapter is never
// selected here (it is discovered by probing cl.exe on Windows, above).
std::string DetectCompilerKind(const std::string& cxx) {
  const char* forced = std::getenv("MW_TOOLCHAIN");
  if (forced && *forced) return forced;
  std::string base = fs::path(cxx).filename().string();
  if (base == "zig" || base == "zig.exe") return "zig";
  if (cxx.find("clang") != std::string::npos) return "clang";
  return "gcc";
}

bool DiscoverToolchain(std::string* err, Toolchain* out) {
  err->clear();
  const char* override_cxx = std::getenv("MW_CXX");
  const char* override_ar = std::getenv("MW_AR");
  std::string msvc_probe_fail;  // filled under _WIN32; read below the #endif

#ifdef _WIN32
  // MSVC first on Windows: cl.exe is on PATH only inside a Developer
  // environment, so "it starts" is the discovery signal. Bare `cl.exe`
  // prints its version banner on stdout and exits nonzero — that is
  // expected; the banner (first line) becomes the recorded toolchain
  // version. NOT TESTED on this host (Linux) — chartered rule: never claim
  // MSVC success without running.
  if (!override_cxx || *override_cxx == '\0') {
    ProcessResult pr = RunTool({"cl.exe"}, "", 60);
    if (pr.started && !pr.timed_out && pr.error.empty()) {
      out->kind = "msvc";
      out->cxx = "cl.exe";
      out->archiver =
          (override_ar && *override_ar) ? override_ar : std::string("lib.exe");
      std::string v = FirstLine(pr.output);
      out->version = v.empty() ? std::string("msvc") : v;
      return true;
    }
    // MW-9: name the failure instead of discarding it - run 47313066287
    // left only an empty toolchain field in the CI report.
    if (!pr.error.empty())
      msvc_probe_fail = "cl.exe probe: " + pr.error;
    else if (pr.timed_out)
      msvc_probe_fail = "cl.exe probe timed out (60s)";
    else if (!pr.started)
      msvc_probe_fail = "cl.exe probe did not start";
    else
      msvc_probe_fail = "cl.exe probe exited nonzero with empty output";
  }
#endif
  // Host compilers: clang++ preferred, then g++, then c++. $MW_CXX overrides.
  // Zig is deliberately NOT a default candidate (opt-in via $MW_CXX=zig or
  // $MW_TOOLCHAIN=zig until V8-wide compatibility is proven); when selected,
  // its version probe is `zig version` (no --version flag at top level) and
  // the recorded version is the zig release (e.g. "0.17.1"), which is what
  // actually changes compiled bytes via the bundled clang/libc++.
  const char* candidates[] = {"clang++", "g++", "c++"};
  for (const char* cand : candidates) {
    std::string cxx = cand;
    if (override_cxx && *override_cxx) cxx = override_cxx;
    std::string kind = DetectCompilerKind(cxx);
    std::vector<std::string> probe = {cxx, kind == "zig" ? "version" : "--version"};
    ProcessResult pr = RunTool(probe, "", 60);
    if (!pr.started || pr.timed_out || !pr.ok()) continue;
    out->kind = kind;
    out->cxx = cxx;
    out->version = FirstLine(pr.output);
    out->archiver =
        (override_ar && *override_ar) ? override_ar : std::string("ar");
    return true;
  }
  *err = "no C++ compiler found (tried $MW_CXX, clang++, g++, c++)";
  if (!msvc_probe_fail.empty()) *err += "; MSVC path: " + msvc_probe_fail;
  return false;
}

// ----------------------------------------------------------------- manifest --

bool BuildManifest::LoadFile(const std::string& path, std::string* err) {
  std::string text;
  if (!ReadFileBytes(path, &text)) {
    *err = "cannot read build manifest: " + path;
    return false;
  }
  Json j = Json::Parse(text, err);
  if (!err->empty()) {
    *err = path + ": " + *err;
    return false;
  }
  schema = j.get_string("schema");
  if (schema != "mw-build-v1") {
    *err = path + ": unsupported schema \"" + schema + "\" (want mw-build-v1)";
    return false;
  }
  targets.clear();
  index.clear();
  for (const Json& tj : j.get_array("targets")) {
    BuildTarget t;
    t.name = tj.get_string("name");
    t.type = tj.get_string("type");
    if (t.name.empty()) {
      *err = path + ": target without name";
      return false;
    }
    if (t.type != "executable" && t.type != "static_library" &&
        t.type != "action") {
      *err = path + ": target \"" + t.name + "\" has bad type \"" + t.type +
             "\" (executable|static_library|action)";
      return false;
    }
    for (const Json& s : tj.get_array("sources"))
      if (s.is_string()) t.sources.push_back(s.string_value());
    for (const Json& s : tj.get_array("includes"))
      if (s.is_string()) t.includes.push_back(s.string_value());
    for (const Json& s : tj.get_array("defines"))
      if (s.is_string()) t.defines.push_back(s.string_value());
    for (const Json& s : tj.get_array("deps"))
      if (s.is_string()) t.deps.push_back(s.string_value());
    for (const Json& s : tj.get_array("libs"))
      if (s.is_string()) t.libs.push_back(s.string_value());
    for (const Json& s : tj.get_array("flags"))
      if (s.is_string()) t.flags.push_back(s.string_value());
    for (const Json& s : tj.get_array("ldflags"))
      if (s.is_string()) t.ldflags.push_back(s.string_value());
    for (const Json& s : tj.get_array("command"))
      if (s.is_string()) t.command.push_back(s.string_value());
    for (const Json& s : tj.get_array("inputs"))
      if (s.is_string()) t.inputs.push_back(s.string_value());
    for (const Json& s : tj.get_array("outputs"))
      if (s.is_string()) t.outputs.push_back(s.string_value());
    t.std = tj.get_string("std", "c++17");
    if (t.type == "action") {
      // MW-8 action targets: a command that turns |inputs| into |outputs|.
      if (t.command.empty()) {
        *err = path + ": action target \"" + t.name + "\" has no command";
        return false;
      }
      if (t.outputs.empty()) {
        *err = path + ": action target \"" + t.name +
               "\" declares no outputs (nothing to verify)";
        return false;
      }
      if (!t.sources.empty()) {
        *err = path + ": action target \"" + t.name +
               "\" must not list sources (it runs a command, not a compiler)";
        return false;
      }
    } else if (t.type == "static_library" && t.sources.empty()) {
      // Executables may have no sources of their own (pure link targets,
      // e.g. torque_executable: deps-only, all objects come from the
      // dependency archives). Action targets are checked above.
      *err = path + ": target \"" + t.name + "\" has no sources";
      return false;
    }
    if (index.count(t.name)) {
      *err = path + ": duplicate target \"" + t.name + "\"";
      return false;
    }
    index[t.name] = targets.size();
    targets.push_back(t);
  }
  for (const auto& t : targets)
    for (const auto& d : t.deps)
      if (!index.count(d)) {
        *err = path + ": target \"" + t.name + "\" depends on unknown \"" + d +
               "\"";
        return false;
      }
  // Cycle detection (DFS, three-color).
  std::map<std::string, int> color;
  bool cyclic = false;
  std::function<void(const std::string&)> dfs = [&](const std::string& n) {
    if (cyclic) return;
    int& c = color[n];
    if (c == 1) {
      *err = "build manifest has a dependency cycle involving \"" + n + "\"";
      cyclic = true;
      return;
    }
    if (c == 2) return;
    c = 1;
    for (const auto& d : targets[index[n]].deps) dfs(d);
    c = 2;
  };
  for (const auto& t : targets) dfs(t.name);
  return !cyclic;
}

// -------------------------------------------------------------------- state --

namespace {

Json TargetStateJson(const std::string& name, const TargetState& st) {
  std::map<std::string, Json> m;
  m["name"] = Json::String(name);
  m["status"] = Json::String(st.status);
  m["toolchain"] = Json::String(st.toolchain);
  m["inputs_hash"] = Json::String(st.inputs_hash);
  m["output_sha"] = Json::String(st.output_sha);
  m["output_path"] = Json::String(st.output_path);
  m["duration_ms"] = Json::Number(static_cast<double>(st.duration_ms),
                                  std::to_string(st.duration_ms));
  m["last_run_utc"] = Json::String(st.last_run_utc);
  m["command"] = Json::String(st.command);
  m["error"] = Json::String(st.error);
  m["diagnostics"] = Json::String(st.diagnostics);
  std::vector<Json> objs;
  for (const auto& o : st.objects) {
    std::map<std::string, Json> om;
    om["source"] = Json::String(o.source);
    om["base_hash"] = Json::String(o.base_hash);
    om["dep_hash"] = Json::String(o.dep_hash);
    om["dep_list_hash"] = Json::String(o.dep_list_hash);
    om["obj_sha"] = Json::String(o.obj_sha);
    om["dep_file"] = Json::String(o.dep_file);
    om["dep_d_sha"] = Json::String(o.dep_d_sha);
    objs.push_back(Json::Object(om));
  }
  m["objects"] = Json::Array(objs);
  std::map<std::string, Json> aom;
  for (const auto& [p, h] : st.action_outputs) aom[p] = Json::String(h);
  m["action_outputs"] = Json::Object(aom);
  return Json::Object(m);
}

TargetState TargetStateFromJson(const Json& j) {
  TargetState st;
  st.status = j.get_string("status");
  st.toolchain = j.get_string("toolchain");
  st.inputs_hash = j.get_string("inputs_hash");
  st.output_sha = j.get_string("output_sha");
  st.output_path = j.get_string("output_path");
  if (j.has("duration_ms") && j.at("duration_ms").is_number())
    st.duration_ms = static_cast<long long>(j.at("duration_ms").number_value());
  st.last_run_utc = j.get_string("last_run_utc");
  st.command = j.get_string("command");
  st.error = j.get_string("error");
  st.diagnostics = j.get_string("diagnostics");
  for (const Json& oj : j.get_array("objects")) {
    ObjectState o;
    o.source = oj.get_string("source");
    o.base_hash = oj.get_string("base_hash");
    o.dep_hash = oj.get_string("dep_hash");
    o.dep_list_hash = oj.get_string("dep_list_hash");
    o.obj_sha = oj.get_string("obj_sha");
    o.dep_file = oj.get_string("dep_file");
    o.dep_d_sha = oj.get_string("dep_d_sha");
    st.objects.push_back(o);
  }
  // Optional (MW-8): absent in state files written before action targets.
  if (j.has("action_outputs") && j.at("action_outputs").is_object()) {
    for (const auto& [k, v] : j.at("action_outputs").object_value())
      if (v.is_string()) st.action_outputs[k] = v.string_value();
  }
  return st;
}

}  // namespace

bool BuildStateStore::Load(const std::string& path) {
  this->path = path;
  targets.clear();
  std::string text;
  if (!ReadFileBytes(path, &text)) return false;  // no state yet
  std::string err;
  Json j = Json::Parse(text, &err);
  if (!err.empty()) return false;
  if (j.get_string("schema") != "mw-build-state-v1") return false;
  for (const Json& tj : j.get_array("targets")) {
    std::string name = tj.get_string("name");
    if (name.empty()) return false;
    targets[name] = TargetStateFromJson(tj);
  }
  return true;
}

bool BuildStateStore::Save(const std::string& path) const {
  std::vector<Json> arr;
  for (const auto& [name, st] : targets) arr.push_back(TargetStateJson(name, st));
  std::map<std::string, Json> root;
  root["schema"] = Json::String("mw-build-state-v1");
  root["targets"] = Json::Array(arr);
  return WriteFileAtomic(path, Json::Object(root).Dump(2) + "\n");
}

// ------------------------------------------------------------------ hashing --

std::string BuildEngine::BaseHash(const BuildTarget& t,
                                  const std::string& source_abs,
                                  const std::string& source_rel) const {
  FileStamp s = HashFile(source_abs);
  std::ostringstream payload;
  payload << "mw-obj-v1\n"
          << "toolchain:" << toolchain_.identity() << "\n"
          << "std:" << t.std << "\n"
          << "target:" << t.name << ":" << t.type << "\n";
  for (const auto& d : t.defines) payload << "D:" << d << "\n";
  for (const auto& i : t.includes) payload << "I:" << i << "\n";
  payload << "src:" << source_rel << ":" << s.sha256 << ":" << s.size << "\n";
  return Sha256Hex(payload.str());
}

// Parses a GCC/clang .d file: "target: dep1 dep2 \\/escaped path.h ...".
// Returns false when there is no colon (malformed).
bool BuildEngine::ParseDepFile(const std::string& path, std::string* target,
                               std::vector<std::string>* deps) {
  std::string text;
  if (!ReadFileBytes(path, &text)) return false;
  size_t colon = text.find(':');
  if (colon == std::string::npos) return false;
  *target = text.substr(0, colon);
  // Join line continuations, then tokenize on unescaped spaces.
  std::string rest;
  for (size_t i = colon + 1; i < text.size(); ++i) {
    if (text[i] == '\\' && i + 1 < text.size() && text[i + 1] == '\n') {
      ++i;
      continue;
    }
    rest.push_back(text[i]);
  }
  std::istringstream is(rest);
  std::string tok;
  while (is >> tok) {
    std::string clean;
    for (size_t i = 0; i < tok.size(); ++i) {
      if (tok[i] == '\\' && i + 1 < tok.size() && tok[i + 1] == ' ') {
        clean.push_back(' ');
        ++i;
      } else {
        clean.push_back(tok[i]);
      }
    }
    if (!clean.empty()) deps->push_back(clean);
  }
  return true;
}

std::string DepSetHashFromContent(const std::string& text) {
  std::string target;
  std::vector<std::string> deps;
  // Minimal inline parse (same rules as ParseDepFile).
  size_t colon = text.find(':');
  if (colon == std::string::npos) return "";
  target = text.substr(0, colon);
  std::string rest;
  for (size_t i = colon + 1; i < text.size(); ++i) {
    if (text[i] == '\\' && i + 1 < text.size() && text[i + 1] == '\n') {
      ++i;
      continue;
    }
    rest.push_back(text[i]);
  }
  std::istringstream is(rest);
  std::string tok;
  while (is >> tok) {
    std::string clean;
    for (size_t i = 0; i < tok.size(); ++i) {
      if (tok[i] == '\\' && i + 1 < tok.size() && tok[i + 1] == ' ') {
        clean.push_back(' ');
        ++i;
      } else {
        clean.push_back(tok[i]);
      }
    }
    if (!clean.empty()) deps.push_back(clean);
  }
  std::vector<std::pair<std::string, std::string>> entries;
  for (const auto& d : deps) {
    if (d == target) continue;
    FileStamp s = HashFile(d);
    entries.emplace_back(d, s.exists ? s.sha256 : std::string("MISSING"));
  }
  std::sort(entries.begin(), entries.end());
  std::ostringstream os;
  for (const auto& [p, h] : entries) os << p << ":" << h << "\n";
  return Sha256Hex(os.str());
}

std::string DepListHashFromContent(const std::string& text) {
  std::string target;
  std::vector<std::string> deps;
  size_t colon = text.find(':');
  if (colon == std::string::npos) return "";
  target = text.substr(0, colon);
  std::string rest;
  for (size_t i = colon + 1; i < text.size(); ++i) {
    if (text[i] == '\\' && i + 1 < text.size() && text[i + 1] == '\n') {
      ++i;
      continue;
    }
    rest.push_back(text[i]);
  }
  std::istringstream is(rest);
  std::string tok;
  while (is >> tok) {
    std::string clean;
    for (size_t i = 0; i < tok.size(); ++i) {
      if (tok[i] == '\\' && i + 1 < tok.size() && tok[i + 1] == ' ') {
        clean.push_back(' ');
        ++i;
      } else {
        clean.push_back(tok[i]);
      }
    }
    if (!clean.empty()) deps.push_back(clean);
  }
  std::sort(deps.begin(), deps.end());
  std::ostringstream os;
  for (const auto& d : deps) os << d << "\n";
  return Sha256Hex(os.str());
}

std::string BuildEngine::DepSetHash(const std::string& dep_path) const {
  std::string text;
  if (!ReadFileBytes(dep_path, &text)) return "";
  return DepSetHashFromContent(text);
}

std::string BuildEngine::DepListHash(const std::string& dep_path) const {
  std::string text;
  if (!ReadFileBytes(dep_path, &text)) return "";
  return DepListHashFromContent(text);
}

// ------------------------------------------------------------------- engine --

std::string BuildEngine::OutputRelPath(const BuildTarget& t) const {
  fs::path out = fs::path(options_.out_dir) / t.name;
#ifdef _WIN32
  if (t.type == "static_library")
    return RelGeneric(out / ("lib" + t.name + ".lib"),
                      fs::path(options_.repo_root));
  return RelGeneric(out / (t.name + ".exe"), fs::path(options_.repo_root));
#else
  if (t.type == "static_library")
    return RelGeneric(out / ("lib" + t.name + ".a"),
                      fs::path(options_.repo_root));
  return RelGeneric(out / t.name, fs::path(options_.repo_root));
#endif
}

std::vector<std::string> BuildEngine::CompileArgs(
    const BuildTarget& t, const std::string& source_abs,
    const std::string& obj_path, const std::string& dep_path) const {
  std::vector<std::string> argv;
  if (toolchain_.kind == "msvc") {
    // MSVC: flags via response file (documented convention; untested here).
    // Language selection is left to the file extension (.cpp -> C++, .c -> C,
    // cl.exe default). An earlier revision passed /Tc, which forces C
    // compilation and could never build a C++ TU — removed in MW-7 after the
    // Task-4 audit of the untested path.
    argv.push_back("@" + dep_path + ".rsp");
    argv.push_back("/Fo" + obj_path);
    argv.push_back(source_abs);
    return argv;
  }
  argv.push_back(toolchain_.cxx);
  // Zig adapter: the driver is the two-word `zig c++` (clang 22 under the
  // hood). Everything after this is the shared POSIX/clang flag surface
  // (-std, -c, -o, -I, -D, -MD/-MF), verified against zig 0.17.1: it
  // accepts the same flags and emits the same .d dependency files, so the
  // GCC/clang path below is reused verbatim. GCC/clang argv is unchanged
  // (no subcommand is pushed for them).
  if (toolchain_.kind == "zig") argv.push_back("c++");
  argv.push_back("-std=" + t.std);
  argv.push_back("-c");
  argv.push_back(source_abs);
  argv.push_back("-o");
  argv.push_back(obj_path);
  for (const auto& i : t.includes)
    argv.push_back("-I" + (fs::path(options_.repo_root) / i).string());
  for (const auto& d : t.defines) argv.push_back("-D" + d);
  argv.push_back("-MD");
  argv.push_back("-MF");
  argv.push_back(dep_path);
  return argv;
}

bool BuildEngine::CompileObject(const BuildTarget& t, const ObjectPlan& op,
                                std::string* command_out,
                                std::string* diagnostics_out) {
  fs::path mw_root(options_.mw_root);
  fs::path tdir = mw_root / "build" / t.name;
  std::error_code ec;
  fs::create_directories(tdir, ec);

  // Use the workspace paths the planner assigned (MW-8: unique per source
  // path via WorkspaceName; previously recomputed from the stem here, which
  // collided for same-basename sources and could drift from the plan).
  std::string dep_path = op.dep_path;
  std::vector<std::string> argv =
      CompileArgs(t, op.source_abs, op.obj_path, dep_path);

  if (toolchain_.kind == "msvc") {
    // Write the response file: one argument per line.
    std::ostringstream rsp;
    // MW-9 (/Zc:__cplusplus): MSVC reports __cplusplus=199711L regardless of
    // /std:cNN unless this conformance flag is on, so v8config.h:12
    // (#if __cplusplus <= 201703L -> #error "C++20 or later required.")
    // killed every C++ TU on windows-latest (CI run 47314791473: C1189 on
    // v8/src/base/bits.cc etc.). Upstream sets this in Chromium's
    // build/config/compiler (not vendored in this tree), so MW's own
    // response file must carry it.
    rsp << "/nologo\n/c\n/std:" << t.std << "\n/Zc:__cplusplus\n/showIncludes\n";
    for (const auto& i : t.includes)
      rsp << "/I\"" << (fs::path(options_.repo_root) / i).string() << "\"\n";
    for (const auto& d : t.defines) {
      // cl.exe /D parser: escape embedded quotes (e.g. MACRO="value" stamps).
      // No outer quoting — it would collide with the embedded quotes.
      rsp << "/D";
      for (char ch : d) {
        if (ch == '"') rsp << "\\\"";
        rsp << ch;
      }
      rsp << "\n";
    }
    if (!WriteFileAtomic(dep_path + ".rsp", rsp.str())) {
      *diagnostics_out = "cannot write response file";
      return false;
    }
    argv.insert(argv.begin(), toolchain_.cxx);
    // /showIncludes prints dependency notes on stdout; parsed post-run.
  }

  std::string command_line;
  for (const auto& a : argv)
    command_line += (command_line.empty() ? "" : " ") + a;
  *command_out = command_line;

  ProcessResult pr = RunTool(argv, options_.repo_root, options_.timeout_sec);
  if (!pr.started) {
    *diagnostics_out = pr.error;
    return false;
  }
  if (pr.timed_out) {
    *diagnostics_out =
        "timeout after " + std::to_string(options_.timeout_sec) + "s";
    return false;
  }
  if (!pr.ok()) {
    *diagnostics_out = ExtractDiagnostics(pr.output, 40);
    if (diagnostics_out->empty()) *diagnostics_out = pr.output;
    return false;
  }
  if (toolchain_.kind == "msvc") {
    // Parse "Note: including file: <path>" lines into the .d file (English
    // locale; documented limitation).
    std::vector<std::string> deps;
    std::istringstream is(pr.output);
    std::string line;
    while (std::getline(is, line)) {
      size_t pos = line.find("including file:");
      if (pos == std::string::npos) continue;
      std::string p = line.substr(pos + 15);
      size_t b = p.find_first_not_of(" \t");
      if (b != std::string::npos) deps.push_back(p.substr(b));
    }
    std::ostringstream d;
    d << op.obj_path << ": " << op.source_abs << "\n";
    for (const auto& p : deps) d << "  " << p << " \\\n";
    WriteFileAtomic(dep_path, d.str());
  }
  return true;
}

bool BuildEngine::ArchiveOrLink(const BuildTarget& t,
                                const std::vector<std::string>& obj_paths,
                                const std::vector<std::string>& dep_archives,
                                const std::string& out_abs,
                                std::string* command_out,
                                std::string* diagnostics_out) {
  fs::path outp(out_abs);
  std::error_code ec;
  fs::create_directories(outp.parent_path(), ec);

  std::vector<std::vector<std::string>> attempts;
  if (t.type == "static_library") {
    if (toolchain_.kind == "msvc") {
      std::vector<std::string> a = {toolchain_.archiver, "/nologo",
                                    "/OUT:" + out_abs};
      for (const auto& o : obj_paths) a.push_back(o);
      attempts.push_back(a);
    } else if (toolchain_.kind == "zig") {
      // Zig adapter: `zig ar` (LLVM Archiver). Same rcsD/rcs shape and the
      // same deterministic-mode fallback as POSIX ar; only the archiver
      // argv differs (two words: <zig> ar). Verified on zig 0.17.1.
      std::vector<std::string> a1 = {toolchain_.cxx, "ar", "rcsD", out_abs};
      std::vector<std::string> a2 = {toolchain_.cxx, "ar", "rcs", out_abs};
      for (const auto& o : obj_paths) {
        a1.push_back(o);
        a2.push_back(o);
      }
      attempts.push_back(a1);
      attempts.push_back(a2);
    } else {
      // D = deterministic mode (no member timestamps): byte-identical
      // archives for identical inputs. Falls back to plain rcs if the
      // archiver rejects D.
      std::vector<std::string> a1 = {toolchain_.archiver, "rcsD", out_abs};
      std::vector<std::string> a2 = {toolchain_.archiver, "rcs", out_abs};
      for (const auto& o : obj_paths) {
        a1.push_back(o);
        a2.push_back(o);
      }
      attempts.push_back(a1);
      attempts.push_back(a2);
    }
  } else {
    if (toolchain_.kind == "msvc") {
      std::vector<std::string> a = {"link.exe", "/nologo", "/OUT:" + out_abs};
      for (const auto& o : obj_paths) a.push_back(o);
      for (const auto& l : dep_archives) a.push_back(l);
      for (const auto& f : t.ldflags) a.push_back(f);
      for (const auto& f : t.flags) a.push_back(f);
      // MW-9: manifest libs -> import libraries, mirroring the POSIX
      // -l<l> handling (e.g. "winmm" -> winmm.lib, needed by
      // v8::base::Clock's timeGetTime). Entries already ending in .lib
      // pass through. System libs go LAST so link.exe resolves their
      // symbols against everything above.
      for (const auto& l : t.libs) {
        if (l.size() > 4 && l.compare(l.size() - 4, 4, ".lib") == 0)
          a.push_back(l);
        else
          a.push_back(l + ".lib");
      }
      attempts.push_back(a);
    } else {
      // POSIX link: target objects, then dependency archives, then raw
      // linker flags. Order matters and is fixed by the manifest:
      //   t.ldflags verbatim (e.g. -Wl,--start-group),
      //   dep archives (manifest-declared order),
      //   t.flags verbatim (e.g. -Wl,--end-group),
      //   -l entries from t.libs (e.g. "pthread" -> -lpthread),
      //   t.ldflags again (trailing -lpthread after group markers, etc.).
      // MW links each executable's own objects first and relies on dep
      // archives appearing after the objects that reference them, like a
      // Makefile. (--start-group is available via ldflags for the cases
      // where archive order alone cannot resolve cyclic references.)
      // Zig adapter: link through the `zig c++` driver (two-word argv);
      // the rest of the POSIX link shape (object/archive order, group
      // markers, -l entries) is shared verbatim. GCC/clang argv unchanged.
      std::vector<std::string> a = {toolchain_.cxx};
      if (toolchain_.kind == "zig") a.push_back("c++");
      a.push_back("-o");
      a.push_back(out_abs);
      for (const auto& f : t.ldflags) a.push_back(f);
      for (const auto& o : obj_paths) a.push_back(o);
      for (const auto& l : dep_archives) a.push_back(l);
      for (const auto& f : t.flags) a.push_back(f);
      for (const auto& l : t.libs) a.push_back("-l" + l);
      for (const auto& f : t.ldflags) a.push_back(f);
      attempts.push_back(a);
    }
  }

  std::string last_command;
  for (size_t i = 0; i < attempts.size(); ++i) {
    const auto& argv = attempts[i];
    std::string command_line;
    for (const auto& a : argv)
      command_line += (command_line.empty() ? "" : " ") + a;
    last_command = command_line;

    ProcessResult pr = RunTool(argv, options_.repo_root, options_.timeout_sec);
    if (!pr.started) {
      *diagnostics_out = pr.error;
      *command_out = last_command;
      return false;
    }
    if (pr.timed_out) {
      *diagnostics_out = "timeout";
      *command_out = last_command;
      return false;
    }
    if (!pr.ok()) {
      // Deterministic-mode fallback (archiver too old for 'D'): retry once.
      if (i + 1 < attempts.size()) continue;
      *diagnostics_out = ExtractDiagnostics(pr.output, 40);
      if (diagnostics_out->empty()) *diagnostics_out = pr.output;
      *command_out = last_command;
      return false;
    }
    *command_out = last_command;
    return true;
  }
  return false;
}

bool BuildEngine::EnsureToolchain(std::string* err) {
  if (toolchain_.valid()) return true;
  if (DiscoverToolchain(err, &toolchain_)) return true;
  toolchain_error_ = *err;
  return false;
}

// MW-8: shared action stamping/decision logic (Build + PlanAll). The stamp
// covers the command argv, the CONTENT of every input (files and directory
// trees), and the dependency targets' output stamps — so neither editing a
// generator invocation nor touching an input nor rebuilding a dep can leave
// a stale action silently in place. Up-to-date additionally re-verifies every
// recorded output hash on disk (tamper-evident, like compile targets).
BuildEngine::ActionPlan BuildEngine::PlanAction(const BuildTarget& t,
                                                const BuildStateStore& state,
                                                bool dep_failed) const {
  ActionPlan ap;
  if (dep_failed) {
    ap.decision = BuildDecision::kDepFailed;
    ap.reason = "dependency did not build in this run";
    return ap;
  }
  std::vector<std::pair<std::string, std::string>> in_hashes;
  for (const auto& in : t.inputs) {
    std::string abs = (fs::path(options_.repo_root) / in).string();
    std::string h, e2;
    if (!HashPathTree(abs, &h, &e2)) {
      ap.decision = BuildDecision::kInputMissing;
      ap.reason = e2;
      return ap;
    }
    in_hashes.emplace_back(in, h);
  }
  std::ostringstream th;
  th << "mw-action-v1\n"
     << "name:" << t.name << "\n";
  for (const auto& c : t.command) th << "cmd:" << c << "\n";
  for (const auto& [p, h] : in_hashes) th << "in:" << p << ":" << h << "\n";
  for (const auto& d : t.deps) {
    auto dit = state.targets.find(d);
    th << "dep:" << d << ":"
       << (dit != state.targets.end() ? dit->second.output_sha
                                      : std::string("MISSING"))
       << "\n";
  }
  ap.inputs_hash = Sha256Hex(th.str());

  auto it = state.targets.find(t.name);
  bool up = false;
  if (it != state.targets.end() && it->second.status == "built" &&
      it->second.inputs_hash == ap.inputs_hash) {
    up = true;
    for (const auto& [p, h] : it->second.action_outputs) {
      std::string now, e2;
      if (!HashPathTree((fs::path(options_.repo_root) / p).string(), &now,
                        &e2) ||
          now != h) {
        up = false;
        break;
      }
    }
  }
  if (up && !options_.force) {
    ap.decision = BuildDecision::kUpToDate;
    ap.reason = "inputs unchanged and outputs verified";
  } else if (it == state.targets.end()) {
    ap.decision = BuildDecision::kNoState;
    ap.reason = "no prior state";
  } else if (it->second.status == "failed") {
    ap.decision = BuildDecision::kFailedPrev;
    ap.reason = "previous run failed; retrying";
  } else if (options_.force) {
    ap.decision = BuildDecision::kBuildForced;
    ap.reason = "forced";
  } else {
    ap.decision = BuildDecision::kBuild;
    ap.reason = "inputs changed or outputs drifted";
  }
  return ap;
}

BuildReport BuildEngine::Build(const BuildStateStore& prior,
                               const std::string& only, bool write_state) {
  BuildReport report;
  report.state_path =
      (fs::path(options_.mw_root) / "state" / "build.json").string();
  BuildStateStore state = prior;
  if (state.path.empty()) state.path = report.state_path;

  if (!EnsureToolchain(&toolchain_error_)) {
    report.toolchain_error = toolchain_error_;
    return report;  // ok=false
  }

  std::error_code ec;
  fs::create_directories(fs::path(options_.mw_root) / "state", ec);
  fs::create_directories(fs::path(options_.mw_root) / "build", ec);
  fs::create_directories(options_.out_dir, ec);

  // Topological execution order (deps before dependents).
  std::vector<const BuildTarget*> order;
  {
    std::map<std::string, int> color;
    std::function<void(const BuildTarget&)> visit = [&](const BuildTarget& t) {
      int& c = color[t.name];
      if (c) return;
      c = 1;
      for (const auto& d : t.deps)
        visit(manifest_.targets[manifest_.index.at(d)]);
      c = 2;
      order.push_back(&t);
    };
    for (const auto& t : manifest_.targets) visit(t);
  }

  std::map<std::string, bool> dep_ok;
  bool aborted = false;
  for (const BuildTarget* tp : order) {
    const BuildTarget& t = *tp;
    if (!only.empty() && t.name != only) continue;

    BuildPlanEntry entry;
    entry.name = t.name;
    auto it = state.targets.find(t.name);

    bool dep_failed = false;
    for (const auto& d : t.deps) {
      auto dit = dep_ok.find(d);
      if (dit != dep_ok.end() && !dit->second) dep_failed = true;
    }

    // ---- MW-8 action targets: run |command|, verify |outputs|, stamp both.
    // Actions are how V8's generator chain (torque, mksnapshot) runs under
    // MW itself - no GN/Ninja as a parallel build system.
    if (t.type == "action") {
      ActionPlan ap = PlanAction(t, state, dep_failed);
      BuildPlanEntry entry;
      entry.name = t.name;
      entry.decision = ap.decision;
      entry.reason = ap.reason;
      report.plan.push_back(entry);
      BuildResult rr;
      rr.name = t.name;
      if (ap.decision == BuildDecision::kUpToDate) {
        rr.ok = true;
        rr.ran = false;
        report.results.push_back(rr);
        dep_ok[t.name] = true;
        continue;
      }
      if (ap.decision == BuildDecision::kDepFailed ||
          ap.decision == BuildDecision::kInputMissing) {
        rr.ok = false;
        rr.error = ap.reason;
        report.results.push_back(rr);
        dep_ok[t.name] = false;
        aborted = true;
        continue;
      }
      // Execute (kNoState / kFailedPrev / kBuild / kBuildForced).
      long long t0 = NowMs();
      std::string cmd_line;
      for (const auto& c : t.command)
        cmd_line += (cmd_line.empty() ? "" : " ") + c;
      // Ninja-equivalent: pre-create the parent directories of every declared
      // output so action writers can open output paths directly. GN relies on
      // ninja for this (e.g. dump_build_config.py opens its output without
      // mkdir; run_torque's per-file outputs need whole subtrees - its wrapper
      // creates those itself).
      for (const auto& outp : t.outputs) {
        std::error_code mdc;
        fs::create_directories(
            (fs::path(options_.repo_root) / outp).parent_path(), mdc);
      }
      ProcessResult pr =
          RunTool(t.command, options_.repo_root, options_.timeout_sec);
      TargetState st;
      st.toolchain = toolchain_.identity();
      st.inputs_hash = ap.inputs_hash;
      st.duration_ms = NowMs() - t0;
      st.last_run_utc = UtfNow();
      st.command = cmd_line;
      rr.duration_ms = st.duration_ms;
      if (!pr.ok()) {
        st.status = "failed";
        st.error = !pr.started
                       ? pr.error
                       : pr.timed_out
                             ? "timeout after " +
                                       std::to_string(options_.timeout_sec) +
                                       "s"
                             : "action exited with code " +
                                   std::to_string(pr.exit_code);
        st.diagnostics = ExtractDiagnostics(pr.output, 40);
        if (st.diagnostics.empty()) st.diagnostics = FirstLine(pr.output);
        state.targets[t.name] = st;
        if (write_state) state.Save(state.path);
        rr.ok = false;
        rr.ran = pr.started;
        rr.error = st.error;
        rr.diagnostics = st.diagnostics;
        report.results.push_back(rr);
        dep_ok[t.name] = false;
        aborted = true;
        continue;
      }
      // Success: every declared output must exist; hash files and trees.
      std::map<std::string, std::string> outs;
      std::string fail_what;
      for (const auto& outp : t.outputs) {
        std::string abs = (fs::path(options_.repo_root) / outp).string();
        std::string h, e2;
        if (!HashPathTree(abs, &h, &e2)) {
          fail_what = "action succeeded but output is missing: " + outp;
          break;
        }
        outs[outp] = h;
      }
      if (!fail_what.empty()) {
        st.status = "failed";
        st.error = fail_what;
        state.targets[t.name] = st;
        if (write_state) state.Save(state.path);
        rr.ok = false;
        rr.ran = true;
        rr.error = fail_what;
        report.results.push_back(rr);
        dep_ok[t.name] = false;
        aborted = true;
        continue;
      }
      std::ostringstream oh;
      for (const auto& [p, h] : outs) oh << p << ":" << h << "\n";
      st.status = "built";
      st.output_sha = Sha256Hex(oh.str());  // content stamp over all outputs
      st.output_path = "";
      st.action_outputs = outs;
      state.targets[t.name] = st;
      if (write_state) state.Save(state.path);
      rr.ok = true;
      rr.ran = true;
      report.results.push_back(rr);
      dep_ok[t.name] = true;
      continue;
    }


    // ---- Plan objects.
    std::vector<ObjectPlan> objs;
    size_t stale = 0;
    std::vector<std::string> missing;
    for (const auto& src : t.sources) {
      ObjectPlan op;
      op.state.source = src;
      op.source_abs = (fs::path(options_.repo_root) / src).string();
      fs::path tdir = fs::path(options_.mw_root) / "build" / t.name;
      // MW-8: unique-per-source-path workspace names (stem alone collided
      // for same-basename sources in one target — common in V8).
      op.obj_path = (tdir / (WorkspaceName(src) + ".o")).string();
      op.dep_path = (tdir / (WorkspaceName(src) + ".d")).string();
      op.base_hash = BaseHash(t, op.source_abs, src);
      FileStamp sf = HashFile(op.source_abs);
      if (!sf.exists) {
        op.missing = "source not found: " + src;
        missing.push_back(src);
      }
      // Honest platform boundary (MW-8): GNU-as .S files cannot be compiled
      // by cl.exe. The Windows embedded-blob path needs V8's win writer
      // (platform-embedded-file-writer-win.cc -> .asm) — future work, and we
      // say so instead of failing with a cryptic assembler error.
      if (op.missing.empty() && toolchain_.kind == "msvc" &&
          IsAsmSource(src)) {
        op.missing = "source not supported by the MSVC toolchain: " + src +
                     " (GNU-as syntax; Windows V8 blob generation is future "
                     "work — see BUILD_SYSTEM.md)";
        missing.push_back(src);
      }
      if (it != state.targets.end())
        for (const auto& po : it->second.objects)
          if (po.source == src) op.state = po;
      if (op.missing.empty() && fs::exists(op.dep_path, ec)) {
        op.dep_hash = DepSetHash(op.dep_path);
        op.dep_list_hash = DepListHash(op.dep_path);
      }
      objs.push_back(op);
    }
    entry.sources_total = objs.size();

    if (dep_failed) {
      entry.decision = BuildDecision::kDepFailed;
      entry.reason = "dependency did not build in this run";
      report.plan.push_back(entry);
      BuildResult rr;
      rr.name = t.name;
      rr.error = entry.reason;
      report.results.push_back(rr);
      dep_ok[t.name] = false;
      aborted = true;
      continue;
    }
    if (!missing.empty()) {
      entry.decision = BuildDecision::kInputMissing;
      entry.reason = missing.front();
      report.plan.push_back(entry);
      BuildResult rr;
      rr.name = t.name;
      rr.error = entry.reason;
      report.results.push_back(rr);
      dep_ok[t.name] = false;
      aborted = true;
      continue;
    }

    // ---- Decide per object.
    for (auto& op : objs) {
      bool ok = false;
      const ObjectState& prior_obj = op.state;
      if (!prior_obj.base_hash.empty() &&
          prior_obj.base_hash == op.base_hash && !options_.force) {
        // Dependency verification: prefer the workspace .d; fall back to the
        // CAS-stored .d content when the disposable workspace was cleaned.
        bool deps_verified = false;
        if (!prior_obj.dep_hash.empty()) {
          std::string dcontent;
          if (fs::exists(op.dep_path, ec)) {
            ReadFileBytes(op.dep_path, &dcontent);
          } else if (!prior_obj.dep_d_sha.empty() &&
                     cas_->Has(prior_obj.dep_d_sha)) {
            cas_->Get(prior_obj.dep_d_sha, &dcontent);
          }
          if (!dcontent.empty()) {
            deps_verified =
                (DepSetHashFromContent(dcontent) == prior_obj.dep_hash &&
                 DepListHashFromContent(dcontent) == prior_obj.dep_list_hash);
            if (deps_verified) {
              op.dep_hash = prior_obj.dep_hash;
              op.dep_list_hash = prior_obj.dep_list_hash;
            }
          }
        }
        if (deps_verified) {
          FileStamp os = HashFile(op.obj_path);
          if (os.exists && os.sha256 == prior_obj.obj_sha) {
            ok = true;
          } else if (cas_->Has(prior_obj.obj_sha)) {
            std::error_code pc;
            fs::create_directories(fs::path(op.obj_path).parent_path(), pc);
            if (cas_->Materialize(prior_obj.obj_sha, op.obj_path) >= 0)
              ok = true;
          }
        }
      }
      op.up_to_date = ok;
      if (!ok) ++stale;
    }
    entry.sources_stale = stale;

    // ---- Target-level stamp (post-run value uses final object hashes).
    auto stamp = [&](const std::vector<ObjectState>* finals) {
      std::ostringstream th;
      th << "mw-target-v1\n"
         << "toolchain:" << toolchain_.identity() << "\n"
         << "name:" << t.name << "\n"
         << "type:" << t.type << "\n"
         << "std:" << t.std << "\n";
      for (const auto& d : t.defines) th << "D:" << d << "\n";
      for (const auto& i : t.includes) th << "I:" << i << "\n";
      for (const auto& f : t.libs) th << "L:" << f << "\n";
      for (const auto& f : t.flags) th << "F:" << f << "\n";
      for (const auto& f : t.ldflags) th << "G:" << f << "\n";
      for (const auto& d : t.deps) {
        auto dit = state.targets.find(d);
        th << "dep:" << d << ":"
           << (dit != state.targets.end() ? dit->second.output_sha
                                          : std::string("MISSING"))
           << "\n";
      }
      if (finals) {
        for (const auto& o : *finals)
          th << "obj:" << o.source << ":" << o.obj_sha << "\n";
      } else {
        for (const auto& op : objs)
          th << "obj:" << op.state.source << ":"
             << (op.up_to_date ? op.state.obj_sha : std::string("STALE"))
             << "\n";
      }
      return Sha256Hex(th.str());
    };
    std::string inputs_hash = stamp(nullptr);

    std::string out_rel = OutputRelPath(t);
    std::string out_abs = (fs::path(options_.repo_root) / out_rel).string();

    bool target_up_to_date = false;
    if (it != state.targets.end() && it->second.status == "built" &&
        it->second.inputs_hash == inputs_hash && stale == 0 &&
        !options_.force) {
      FileStamp ofs = HashFile(out_abs);
      if (ofs.exists && ofs.sha256 == it->second.output_sha)
        target_up_to_date = true;
    }
    if (target_up_to_date) {
      entry.decision = BuildDecision::kUpToDate;
      entry.reason = "inputs unchanged and output verified";
    } else if (it == state.targets.end()) {
      entry.decision = BuildDecision::kNoState;
      entry.reason = "no prior state";
    } else if (it->second.status == "failed") {
      entry.decision = BuildDecision::kFailedPrev;
      entry.reason = "previous build failed; retrying";
    } else if (options_.force) {
      entry.decision = BuildDecision::kBuildForced;
      entry.reason = "forced";
    } else {
      entry.decision = BuildDecision::kBuild;
      entry.reason =
          stale ? std::to_string(stale) + " source(s) changed"
                : "output missing or changed";
    }
    report.plan.push_back(entry);

    if (target_up_to_date) {
      BuildResult rr;
      rr.name = t.name;
      rr.ok = true;
      rr.ran = false;
      rr.output_path = out_rel;
      report.results.push_back(rr);
      dep_ok[t.name] = true;
      continue;
    }

    // ---- Execute.
    long long t0 = NowMs();
    BuildResult rr;
    rr.name = t.name;
    rr.output_path = out_rel;
    std::string command_line;
    std::string diagnostics;
    std::string output_sha;
    bool ok = true;
    bool ran_any = false;

    // Build-cache restore: output missing (or tampered) but the target
    // inputs are byte-identical to the last successful build => materialize
    // the recorded output from CAS without invoking the toolchain at all.
    if (stale == 0 && !options_.force && it != state.targets.end() &&
        it->second.status == "built" &&
        it->second.inputs_hash == inputs_hash &&
        !it->second.output_sha.empty() && cas_->Has(it->second.output_sha)) {
      std::error_code mc;
      fs::create_directories(fs::path(out_abs).parent_path(), mc);
      if (cas_->Materialize(it->second.output_sha, out_abs) >= 0) {
        output_sha = it->second.output_sha;
        command_line = "mw build: restored from cache (no toolchain run)";
      }
    }

    // ---- Compile phase (MW-8: parallel within a target via --jobs).
    // Worker threads ONLY run the compiler process; CAS puts, dependency
    // hashing and all state recording happen afterwards on this thread in
    // source order, so results are byte-identical to the serial build
    // (verified by TestBuildParallel). Fail-fast: the first failing source
    // stops further scheduling; the report names the first failure in
    // source order, exactly as the serial loop did.
    //
    // slots is sized before the pool starts and never resized, so the
    // element references workers take are stable. (An earlier segfault here
    // was NOT a slots race: the bootstrap Makefile's hand-written main.o
    // prerequisites omitted compile.h, so a BuildTarget layout change left
    // a stale main.o linked against the new compile.o - an ODR violation.
    // The Makefile now tracks header deps automatically with -MMD -MP.)
    struct SlotResult {
      bool attempted = false;
      bool ok = false;
      std::string cmd;
      std::string diag;
    };
    std::vector<SlotResult> slots(objs.size());
    std::vector<size_t> stale_idx;
    for (size_t i = 0; i < objs.size(); ++i)
      if (!objs[i].up_to_date) stale_idx.push_back(i);

    std::atomic<size_t> next_task(0);
    std::atomic<bool> stop_scheduling(false);
    auto compile_slot = [&](size_t i) {
      SlotResult& sr = slots[i];
      sr.attempted = true;
      sr.ok = CompileObject(t, objs[i], &sr.cmd, &sr.diag);
    };
    auto work_loop = [&]() {
      for (;;) {
        size_t k = next_task.fetch_add(1);
        if (k >= stale_idx.size() || stop_scheduling.load()) break;
        compile_slot(stale_idx[k]);
        if (!slots[stale_idx[k]].ok) stop_scheduling.store(true);
      }
    };

    int jobs = options_.jobs <= 0
                   ? static_cast<int>(std::thread::hardware_concurrency())
                   : options_.jobs;
    if (jobs < 1) jobs = 1;
    jobs = std::min<int>(jobs, static_cast<int>(stale_idx.size()));
    if (jobs > 1) {
      // RunProcess is fork-guarded for concurrent callers (process.cpp).
      std::vector<std::thread> pool;
      pool.reserve(static_cast<size_t>(jobs - 1));
      for (int w = 1; w < jobs; ++w)
        pool.emplace_back([&]() { work_loop(); });
      work_loop();  // the calling thread is worker 0
      for (auto& th : pool) th.join();
    } else {
      work_loop();
    }

    std::vector<ObjectState> new_objects;
    std::vector<std::string> obj_paths;
    for (size_t i = 0; i < objs.size(); ++i) {
      const ObjectPlan& op = objs[i];
      ObjectState os;
      os.source = op.state.source;
      os.dep_file = op.dep_path;
      if (op.up_to_date) {
        os.base_hash = op.base_hash;
        os.dep_hash = op.dep_hash;
        os.dep_list_hash = op.dep_list_hash;
        os.obj_sha = op.state.obj_sha;
        os.dep_d_sha = op.state.dep_d_sha;  // keep CAS .d for clean workspaces
        rr.reused.push_back(op.state.source);
        new_objects.push_back(os);
        obj_paths.push_back(op.obj_path);
        continue;
      }
      const SlotResult& sr = slots[i];
      if (!sr.attempted) {
        // Unreachable in practice (scheduling is in source order and the
        // loop below breaks at the first failure) — kept as a safety net.
        ok = false;
        if (rr.error.empty())
          rr.error = "source not compiled (earlier failure in this target)";
        break;
      }
      if (!sr.ok) {
        ok = false;
        rr.error = "compile failed: " + op.state.source;
        rr.diagnostics = sr.diag;
        if (command_line.empty()) command_line = sr.cmd;
        break;
      }
      os.base_hash = op.base_hash;
      ran_any = true;
      rr.compiled.push_back(op.state.source);
      if (command_line.empty()) command_line = sr.cmd;
      if (fs::exists(op.dep_path, ec)) {
        os.dep_hash = DepSetHash(op.dep_path);
        os.dep_list_hash = DepListHash(op.dep_path);
        os.dep_d_sha = cas_->PutFile(op.dep_path);
      }
      std::string osha = cas_->PutFile(op.obj_path);
      if (osha.empty()) {
        ok = false;
        rr.error = "CAS put failed for " + op.obj_path;
        break;
      }
      os.obj_sha = osha;
      new_objects.push_back(os);
      obj_paths.push_back(op.obj_path);
    }

    // Archive/link — skipped when the build-cache restore above already
    // produced the output (inputs are byte-identical, so the recorded blob
    // is exactly what the toolchain would produce).
    if (ok && output_sha.empty()) {
      // Dependency archives must exist on disk (built earlier this run or
      // previously recorded).
      std::vector<std::string> dep_archives;
      bool deps_present = true;
      std::string missing_dep;
      for (const auto& d : t.deps) {
        // MW-8: action deps provide ordering + generated inputs only — they
        // have no archive to link (their outputs are files on disk).
        if (manifest_.targets[manifest_.index.at(d)].type == "action") continue;
        auto dit = state.targets.find(d);
        if (dit == state.targets.end() || dit->second.output_path.empty()) {
          deps_present = false;
          missing_dep = d;
          break;
        }
        dep_archives.push_back(
            (fs::path(options_.repo_root) / dit->second.output_path).string());
      }
      if (!deps_present) {
        ok = false;
        rr.error = "dependency not built: " + missing_dep;
      } else {
        std::string cmd;
        if (!ArchiveOrLink(t, obj_paths, dep_archives, out_abs, &cmd,
                           &diagnostics)) {
          ok = false;
          rr.error =
              t.type == "static_library" ? "archive failed" : "link failed";
          rr.diagnostics = diagnostics;
          if (command_line.empty())
            command_line = cmd;
          else
            command_line += " && " + cmd;
        } else {
          ran_any = true;
          if (command_line.empty()) command_line = cmd;
          output_sha = cas_->PutFile(out_abs);
          if (output_sha.empty()) {
            ok = false;
            rr.error = "CAS put failed for " + out_abs;
          }
        }
      }
    }

    // Materialize the output from CAS (identical content => untouched mtime).
    if (ok && !output_sha.empty()) {
      int m = cas_->Materialize(output_sha, out_abs);
      if (m < 0) {
        ok = false;
        rr.error = "materialize failed for " + out_abs;
      }
    }
#ifndef _WIN32
    // CAS blobs are content-addressed and carry no file mode: restore the
    // executable bit on executables after (re)materialization.
    if (ok && t.type == "executable") {
      std::error_code pc;
      auto perm = fs::status(out_abs, pc).permissions();
      if (!pc)
        fs::permissions(out_abs,
                        perm | fs::perms::owner_exec | fs::perms::group_exec |
                            fs::perms::others_exec,
                        pc);
    }
#endif

    // ---- Record state (partial objects on failure are kept: they are valid
    // CAS entries and make the retry incremental).
    TargetState st;
    st.toolchain = toolchain_.identity();
    st.inputs_hash = ok ? stamp(&new_objects) : inputs_hash;
    st.status = ok ? "built" : "failed";
    st.objects = new_objects;
    st.duration_ms = NowMs() - t0;
    st.last_run_utc = UtfNow();
    st.command = command_line;
    if (ok) {
      st.output_sha = output_sha;
      st.output_path = out_rel;
      st.error.clear();
      st.diagnostics.clear();
    } else {
      st.output_sha.clear();
      st.error = rr.error;
      st.diagnostics = rr.diagnostics;
    }
    state.targets[t.name] = st;
    if (write_state) state.Save(state.path);

    rr.ok = ok;
    rr.ran = ran_any;
    rr.duration_ms = st.duration_ms;
    report.results.push_back(rr);
    dep_ok[t.name] = ok;
    if (!ok) aborted = true;
  }

  if (write_state) state.Save(state.path);
  report.ok = !aborted;
  report.toolchain = toolchain_;
  return report;
}

std::vector<BuildPlanEntry> BuildEngine::PlanAll(
    const BuildStateStore& state) const {
  std::vector<BuildPlanEntry> plan;
  if (!toolchain_.valid()) return plan;
  std::map<std::string, bool> dep_ok;
  std::error_code ec;
  for (const auto& t : manifest_.targets) {
    BuildPlanEntry entry;
    entry.name = t.name;
    entry.sources_total = t.sources.size();

    bool dep_failed = false;
    for (const auto& d : t.deps) {
      auto dit = dep_ok.find(d);
      if (dit != dep_ok.end() && !dit->second) dep_failed = true;
    }
    auto it = state.targets.find(t.name);

    // MW-8 action targets: same decision logic as Build (shared PlanAction).
    if (t.type == "action") {
      ActionPlan ap = PlanAction(t, state, dep_failed);
      BuildPlanEntry ae;
      ae.name = t.name;
      ae.decision = ap.decision;
      ae.reason = ap.reason;
      dep_ok[t.name] = ap.decision != BuildDecision::kDepFailed &&
                       ap.decision != BuildDecision::kInputMissing;
      plan.push_back(ae);
      continue;
    }

    // Per-object staleness (same rules as Build, minus execution).
    std::vector<std::pair<std::string, std::string>> obj_shas;  // (src, sha|"STALE")
    size_t stale = 0;
    bool missing = false;
    for (const auto& src : t.sources) {
      std::string source_abs = (fs::path(options_.repo_root) / src).string();
      FileStamp sf = HashFile(source_abs);
      if (!sf.exists) {
        missing = true;
        break;
      }
      std::string base = BaseHash(t, source_abs, src);
      const ObjectState* prior_obj = nullptr;
      if (it != state.targets.end())
        for (const auto& po : it->second.objects)
          if (po.source == src) prior_obj = &po;
      bool up = false;
      std::string sha = "STALE";
      if (prior_obj && !prior_obj->base_hash.empty() &&
          prior_obj->base_hash == base) {
        std::string dep_path =
            ((fs::path(options_.mw_root) / "build" / t.name) /
             (WorkspaceName(src) + ".d"))
                .string();
        if (!prior_obj->dep_hash.empty()) {
          std::string dcontent;
          if (fs::exists(dep_path, ec)) {
            ReadFileBytes(dep_path, &dcontent);
          } else if (!prior_obj->dep_d_sha.empty() &&
                     cas_->Has(prior_obj->dep_d_sha)) {
            cas_->Get(prior_obj->dep_d_sha, &dcontent);
          }
          up = !dcontent.empty() &&
               (DepSetHashFromContent(dcontent) == prior_obj->dep_hash &&
                DepListHashFromContent(dcontent) == prior_obj->dep_list_hash);
          if (up) {
            std::string obj_path =
                ((fs::path(options_.mw_root) / "build" / t.name) /
                 (WorkspaceName(src) + ".o"))
                    .string();
            FileStamp os = HashFile(obj_path);
            up = (os.exists && os.sha256 == prior_obj->obj_sha) ||
                 cas_->Has(prior_obj->obj_sha);
            if (up) sha = prior_obj->obj_sha;
          }
        }
      }
      if (!up) ++stale;
      obj_shas.emplace_back(src, sha);
    }
    entry.sources_stale = stale;

    if (dep_failed) {
      entry.decision = BuildDecision::kDepFailed;
      entry.reason = "a dependency did not build successfully";
    } else if (missing) {
      entry.decision = BuildDecision::kInputMissing;
      entry.reason = "a source file is missing";
    } else {
      // Target stamp (mirrors Build's rule exactly).
      std::ostringstream th;
      th << "mw-target-v1\n"
         << "toolchain:" << toolchain_.identity() << "\n"
         << "name:" << t.name << "\n"
         << "type:" << t.type << "\n"
         << "std:" << t.std << "\n";
      for (const auto& d : t.defines) th << "D:" << d << "\n";
      for (const auto& i : t.includes) th << "I:" << i << "\n";
      for (const auto& f : t.libs) th << "L:" << f << "\n";
      for (const auto& f : t.flags) th << "F:" << f << "\n";
      for (const auto& f : t.ldflags) th << "G:" << f << "\n";
      for (const auto& d : t.deps) {
        auto dit = state.targets.find(d);
        th << "dep:" << d << ":"
           << (dit != state.targets.end() ? dit->second.output_sha
                                          : std::string("MISSING"))
           << "\n";
      }
      for (const auto& [src, sha] : obj_shas) th << "obj:" << src << ":" << sha << "\n";
      std::string inputs_hash = Sha256Hex(th.str());
      std::string out_rel = OutputRelPath(t);
      std::string out_abs = (fs::path(options_.repo_root) / out_rel).string();
      if (it != state.targets.end() && it->second.status == "built" &&
          it->second.inputs_hash == inputs_hash && stale == 0) {
        FileStamp ofs = HashFile(out_abs);
        if (ofs.exists && ofs.sha256 == it->second.output_sha) {
          entry.decision = BuildDecision::kUpToDate;
          entry.reason = "inputs unchanged and output verified";
        }
      }
      if (entry.decision != BuildDecision::kUpToDate) {
        if (it == state.targets.end()) {
          entry.decision = BuildDecision::kNoState;
          entry.reason = "no prior state";
        } else if (it->second.status == "failed") {
          entry.decision = BuildDecision::kFailedPrev;
          entry.reason = "previous build failed; retrying";
        } else {
          entry.decision = BuildDecision::kBuild;
          entry.reason = stale ? std::to_string(stale) + " source(s) changed"
                               : "output missing or changed";
        }
      }
    }
    dep_ok[t.name] = entry.decision == BuildDecision::kUpToDate ||
                       entry.decision == BuildDecision::kBuild ||
                       entry.decision == BuildDecision::kBuildForced ||
                       entry.decision == BuildDecision::kFailedPrev ||
                       entry.decision == BuildDecision::kNoState;
    plan.push_back(entry);
  }
  return plan;
}

}  // namespace mw