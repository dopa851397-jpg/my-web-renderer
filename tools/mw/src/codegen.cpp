// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "codegen.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

#include "filehash.h"
#include "platform_process.h"
#include "sha256.h"

namespace fs = std::filesystem;

namespace mw {
namespace {

long long NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

std::string UtfNow() {
  long long t = static_cast<long long>(std::time(nullptr));
  // Simple UTC ISO-8601 without external deps.
  long long days = t / 86400;
  long long secs = t % 86400;
  // Civil-from-days (Howard Hinnant algorithm).
  days += 719468;
  long long era = (days >= 0 ? days : days - 146096) / 146097;
  unsigned doe = static_cast<unsigned>(days - era * 146097);
  unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  long long y = static_cast<long long>(yoe) + era * 400;
  unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  unsigned mp = (5 * doy + 2) / 153;
  unsigned d = doy - (153 * mp + 2) / 5 + 1;
  unsigned m = mp + (mp < 10 ? 3 : -9);
  y += (m <= 2);
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%04llu-%02u-%02uT%02llu:%02llu:%02lluZ",
                static_cast<unsigned long long>(y), m, d, secs / 3600,
                (secs / 60) % 60, secs % 60);
  return buf;
}

[[maybe_unused]] std::vector<std::string> SplitLines(const std::string& text) {
  std::vector<std::string> lines;
  std::istringstream is(text);
  std::string line;
  while (std::getline(is, line))
    if (!line.empty()) lines.push_back(line);
  return lines;
}

std::string RelGeneric(const fs::path& p, const fs::path& base) {
  std::error_code ec;
  std::string r = fs::relative(p, base, ec).generic_string();
  return ec ? p.generic_string() : r;
}

}  // namespace

const char* DecisionName(GenDecision d) {
  switch (d) {
    case GenDecision::kUpToDate: return "up-to-date";
    case GenDecision::kRun: return "run";
    case GenDecision::kRunForced: return "run (forced)";
    case GenDecision::kCacheHit: return "cache-hit";
    case GenDecision::kFailedPrev: return "failed-previous";
    case GenDecision::kNoState: return "no-state";
    case GenDecision::kInputMissing: return "input-missing";
    case GenDecision::kDepFailed: return "dep-failed";
    case GenDecision::kCatalog: return "catalog (not wired)";
  }
  return "unknown";
}

// ---------------------------------------------------------------- cache ----

bool CodegenStateStore::HasCacheHit(const std::string& inputs_hash,
                                    std::string* outputs_hash) const {
  auto it = cache.find(inputs_hash);
  if (it == cache.end()) return false;
  auto set = output_sets.find(it->second);
  if (set == output_sets.end() || set->second.empty()) return false;
  if (outputs_hash) *outputs_hash = it->second;
  return true;
}

void CodegenStateStore::RecordCache(
    const std::string& inputs_hash,
    const std::map<std::string, std::string>& outputs) {
  std::ostringstream oh;
  for (const auto& [p, h] : outputs) oh << p << ":" << h << "\n";
  std::string outputs_hash = Sha256Hex(oh.str());
  cache[inputs_hash] = outputs_hash;
  output_sets[outputs_hash] = outputs;
}

void CodegenStateStore::PruneCache(size_t max_entries,
                                   const std::vector<std::string>& protect) {
  while (cache.size() > max_entries) {
    std::vector<std::string> keys;
    keys.reserve(cache.size());
    for (const auto& [k, _] : cache) keys.push_back(k);
    std::sort(keys.begin(), keys.end());  // deterministic victim choice
    std::string victim;
    bool found = false;
    for (const auto& k : keys) {
      if (std::find(protect.begin(), protect.end(), k) != protect.end())
        continue;
      victim = k;
      found = true;
      break;
    }
    if (!found) break;  // everything left is protected
    std::string oh = cache[victim];
    cache.erase(victim);
    output_sets.erase(oh);
  }
}

// ---------------------------------------------------------------- registry --

CodegenGenerator CodegenGenerator::FromJson(const Json& j, std::string* err) {
  CodegenGenerator g;
  if (!j.is_object()) {
    *err = "generator entry is not an object";
    return g;
  }
  g.name = j.get_string("name");
  if (g.name.empty()) {
    *err = "generator missing \"name\"";
    return g;
  }
  g.script = j.get_string("script");
  if (g.script.empty()) {
    *err = "generator \"" + g.name + "\" missing \"script\"";
    return g;
  }
  for (const Json& a : j.get_array("args"))
    if (a.is_string()) g.args.push_back(a.string_value());
  for (const Json& d : j.get_array("deps"))
    if (d.is_string()) g.deps.push_back(d.string_value());
  g.interpreter = j.get_string("interpreter", "python3");
  g.enabled = j.get_bool("enabled", true);
  g.timeout_sec = static_cast<int>(
      j.has("timeout_sec") && j.at("timeout_sec").is_number()
          ? j.at("timeout_sec").number_value()
          : 3600);
  g.notes = j.get_string("notes");
  const Json& in = j.at("inputs");
  for (const Json& f : in.get_array("files"))
    if (f.is_string()) g.inputs.files.push_back(f.string_value());
  g.inputs.resolve_list = in.get_string("resolve_list");
  for (const Json& f : in.get_array("list_extra_files"))
    if (f.is_string()) g.inputs.list_extra_files.push_back(f.string_value());
  for (const Json& d : in.get_array("tool_dirs"))
    if (d.is_string()) g.inputs.tool_dirs.push_back(d.string_value());
  for (const Json& d : in.get_array("stage_copy"))
    if (d.is_string()) g.inputs.stage_copy.push_back(d.string_value());
  const Json& out = j.at("outputs");
  g.outputs.base = out.get_string("base");
  if (g.outputs.base.empty()) {
    *err = "generator \"" + g.name + "\" outputs missing \"base\"";
    return g;
  }
  for (const Json& f : out.get_array("files"))
    if (f.is_string()) g.outputs.files.push_back(f.string_value());
  for (const Json& d : out.get_array("scan"))
    if (d.is_string()) g.outputs.scan.push_back(d.string_value());
  for (const Json& d : out.get_array("scan_exclude"))
    if (d.is_string()) g.outputs.scan_exclude.push_back(d.string_value());
  // MW-6d output contract (optional; audit policy, not generator semantics).
  if (j.has("contract") && j.at("contract").is_object()) {
    const Json& c = j.at("contract");
    g.contract.enabled = true;
    if (c.has("min_files") && c.at("min_files").is_number())
      g.contract.min_files =
          static_cast<size_t>(c.at("min_files").number_value());
    if (c.has("min_bytes") && c.at("min_bytes").is_number())
      g.contract.min_bytes =
          static_cast<size_t>(c.at("min_bytes").number_value());
    for (const Json& s : c.get_array("contains"))
      if (s.is_string()) g.contract.contains.push_back(s.string_value());
    g.contract.magic_hex = c.get_string("magic_hex");
    for (const Json& s : c.get_array("expect"))
      if (s.is_string()) g.contract.expect.push_back(s.string_value());
    g.contract.notes = c.get_string("notes");
    if (g.contract.min_files == 0) g.contract.min_files = 1;
  }
  for (const Json& p : j.get_array("pythonpath"))
    if (p.is_string()) g.pythonpath.push_back(p.string_value());
  return g;
}

Json CodegenGenerator::ToIdentityJson() const {
  // NOTE: GenContract is deliberately NOT part of the semantic identity —
  // it is audit policy enforced after the fact, so changing a contract must
  // never invalidate inputs_hash or force a generator rerun. (Registry
  // bytes are still covered by `mw fingerprint` via source_bytes.)
  auto strv = [](const std::vector<std::string>& v) {
    std::vector<Json> a;
    for (const auto& s : v) a.push_back(Json::String(s));
    return Json::Array(a);
  };
  std::map<std::string, Json> in;
  in["files"] = strv(inputs.files);
  in["resolve_list"] = Json::String(inputs.resolve_list);
  in["list_extra_files"] = strv(inputs.list_extra_files);
  in["tool_dirs"] = strv(inputs.tool_dirs);
  in["stage_copy"] = strv(inputs.stage_copy);
  std::map<std::string, Json> out;
  out["base"] = Json::String(outputs.base);
  out["files"] = strv(outputs.files);
  out["scan"] = strv(outputs.scan);
  out["scan_exclude"] = strv(outputs.scan_exclude);
  std::map<std::string, Json> root;
  root["name"] = Json::String(name);
  root["script"] = Json::String(script);
  root["interpreter"] = Json::String(interpreter);
  root["args"] = strv(args);
  root["deps"] = strv(deps);
  root["timeout_sec"] =
      Json::Number(static_cast<double>(timeout_sec), std::to_string(timeout_sec));
  root["inputs"] = Json::Object(in);
  root["outputs"] = Json::Object(out);
  root["pythonpath"] = strv(pythonpath);
  return Json::Object(root);
}

bool CodegenRegistry::LoadFile(const std::string& path, CodegenRegistry* out,
                               std::string* err) {
  std::string text;
  if (!ReadFileBytes(path, &text)) {
    *err = "cannot read codegen registry: " + path;
    return false;
  }
  out->source_path = path;
  out->source_bytes = text;
  std::string parse_err;
  Json j = Json::Parse(text, &parse_err);
  if (!parse_err.empty()) {
    *err = path + ": " + parse_err;
    return false;
  }
  if (!j.is_object() || !j.has("generators")) {
    *err = path + ": registry must have a \"generators\" array";
    return false;
  }
  for (const Json& entry : j.get_array("generators")) {
    CodegenGenerator g = CodegenGenerator::FromJson(entry, err);
    if (!err->empty()) return false;
    if (out->index.count(g.name)) {
      *err = path + ": duplicate generator \"" + g.name + "\"";
      return false;
    }
    out->index[g.name] = out->generators.size();
    out->generators.push_back(g);
  }
  // Validate deps reference known, wired generators.
  for (const auto& g : out->generators) {
    for (const auto& d : g.deps) {
      if (!out->index.count(d)) {
        *err = path + ": generator \"" + g.name + "\" depends on unknown \"" +
               d + "\"";
        return false;
      }
      if (g.enabled && !out->generators[out->index[d]].enabled) {
        *err = path + ": generator \"" + g.name + "\" depends on catalog-only \"" +
               d + "\" (not wired)";
        return false;
      }
      // Deps must appear earlier in execution order.
      if (out->index[d] > out->index[g.name]) {
        *err = path + ": generator \"" + g.name + "\" depends on \"" + d +
               "\" which is ordered later";
        return false;
      }
    }
  }
  return true;
}

// ------------------------------------------------------------------- state --

Json CodegenStateStore::ToJson() const {
  std::vector<Json> gens;
  for (const auto& [name, st] : generators) {
    std::map<std::string, Json> outputs;
    for (const auto& [p, h] : st.outputs) outputs[p] = Json::String(h);
    std::map<std::string, Json> m;
    m["status"] = Json::String(st.status);
    m["inputs_hash"] = Json::String(st.inputs_hash);
    m["outputs_hash"] = Json::String(st.outputs_hash);
    m["outputs"] = Json::Object(outputs);
    m["duration_ms"] = Json::Number(static_cast<double>(st.duration_ms),
                                    std::to_string(st.duration_ms));
    m["last_run_utc"] = Json::String(st.last_run_utc);
    m["command"] = Json::String(st.command);
    m["log_path"] = Json::String(st.log_path);
    m["error"] = Json::String(st.error);
    std::map<std::string, Json> entry;
    entry["name"] = Json::String(name);
    entry["state"] = Json::Object(m);
    gens.push_back(Json::Object(entry));
  }
  // Build cache: inputs_hash -> {outputs_hash, outputs{rel:sha}}.
  std::map<std::string, Json> cache_json;
  for (const auto& [ih, oh] : cache) {
    std::map<std::string, Json> m;
    m["outputs_hash"] = Json::String(oh);
    std::map<std::string, Json> outs;
    auto set = output_sets.find(oh);
    if (set != output_sets.end())
      for (const auto& [p, h] : set->second) outs[p] = Json::String(h);
    m["outputs"] = Json::Object(outs);
    cache_json[ih] = Json::Object(m);
  }
  std::map<std::string, Json> root;
  root["schema"] = Json::String("mw-codegen-state-v1");
  root["generators"] = Json::Array(gens);
  root["cache"] = Json::Object(cache_json);
  return Json::Object(root);
}

bool CodegenStateStore::FromJson(const Json& j, CodegenStateStore* out,
                                 std::string* err) {
  if (!j.is_object() || !j.has("generators")) {
    *err = "state file has no \"generators\"";
    return false;
  }
  for (const Json& entry : j.get_array("generators")) {
    GeneratorState st;
    st.status = entry.at("state").get_string("status", "never");
    st.inputs_hash = entry.at("state").get_string("inputs_hash");
    st.outputs_hash = entry.at("state").get_string("outputs_hash");
    st.duration_ms = static_cast<long long>(
        entry.at("state").has("duration_ms")
            ? entry.at("state").at("duration_ms").number_value()
            : 0);
    st.last_run_utc = entry.at("state").get_string("last_run_utc");
    st.command = entry.at("state").get_string("command");
    st.log_path = entry.at("state").get_string("log_path");
    st.error = entry.at("state").get_string("error");
    const Json& outs = entry.at("state").at("outputs");
    if (outs.is_object())
      for (const auto& [k, v] : outs.object_value())
        if (v.is_string()) st.outputs[k] = v.string_value();
    out->generators[entry.get_string("name")] = st;
  }
  // Build cache.
  const Json& cache_j = j.at("cache");
  if (cache_j.is_object())
    for (const auto& [ih, v] : cache_j.object_value()) {
      if (!v.is_object() || !v.has("outputs_hash")) continue;
      std::string oh = v.at("outputs_hash").string_value();
      if (oh.empty()) continue;
      std::map<std::string, std::string> outs;
      const Json& outs_j = v.at("outputs");
      if (outs_j.is_object())
        for (const auto& [p, h] : outs_j.object_value())
          if (h.is_string()) outs[p] = h.string_value();
      out->cache[ih] = oh;
      if (!outs.empty()) out->output_sets[oh] = outs;
    }
  return true;
}

bool CodegenStateStore::Load(const std::string& path) {
  std::string text;
  if (!ReadFileBytes(path, &text)) return false;
  this->path = path;
  std::string err;
  Json j = Json::Parse(text, &err);
  if (!err.empty()) return false;
  generators.clear();
  return FromJson(j, this, &err);
}

bool CodegenStateStore::Save(const std::string& path) const {
  return WriteFileAtomic(path, ToJson().Dump(1) + "\n");
}

// ------------------------------------------------------------------ engine --

CodegenEngine::CodegenEngine(const CodegenRegistry& registry,
                             CodegenOptions options, Cas* cas)
    : registry_(registry), options_(std::move(options)), cas_(cas) {}

FileStamp CodegenEngine::ToolDirHash(const std::string& rel) const {
  auto it = tool_dir_memo_.find(rel);
  if (it != tool_dir_memo_.end()) return it->second;
  FileStamp s = HashDir((fs::path(options_.repo_root) / rel).string());
  tool_dir_memo_[rel] = s;
  return s;
}

std::string CodegenEngine::ComputeInputsHash(
    const CodegenGenerator& g, std::vector<FileStamp>* stamps_out,
    std::vector<std::string>* missing_out, size_t* file_count_out,
    uint64_t* bytes_out) const {
  std::vector<std::string> paths;
  std::vector<FileStamp> stamps;
  auto add = [&](const std::string& rel) {
    FileStamp s = HashFile((fs::path(options_.repo_root) / rel).string());
    if (!s.exists && missing_out) missing_out->push_back(rel);
    paths.push_back(rel);
    stamps.push_back(s);
    if (file_count_out) ++*file_count_out;
    if (bytes_out) *bytes_out += s.size;
  };
  for (const auto& f : g.inputs.files) add(f);

  std::string list_hash;
  if (!g.inputs.resolve_list.empty()) {
    FileStamp ls =
        HashFile((fs::path(options_.repo_root) / g.inputs.resolve_list).string());
    if (!ls.exists && missing_out) missing_out->push_back(g.inputs.resolve_list);
    paths.push_back(g.inputs.resolve_list + "#list");
    stamps.push_back(ls);
    std::vector<std::string> resolved, missing;
    list_hash = HashIdlList(
        (fs::path(options_.repo_root) / g.inputs.resolve_list).string(),
        options_.repo_root, &resolved, &missing);
    for (const auto& m : missing)
      if (missing_out) missing_out->push_back(m);
    if (file_count_out) *file_count_out += resolved.size();
    paths.push_back(g.inputs.resolve_list + "#resolved");
    stamps.push_back(FileStamp{list_hash, ls.size, true});
    if (bytes_out) *bytes_out += ls.size;
    for (const auto& extra : g.inputs.list_extra_files) add(extra);
  }

  // stage_copy entries are inputs: stamp what will be copied into staging.
  for (const auto& entry : g.inputs.stage_copy) {
    std::string src = entry;
    size_t sep = entry.find("::");
    if (sep != std::string::npos) src = entry.substr(0, sep);
    fs::path p = fs::path(options_.repo_root) / src;
    std::error_code sec;
    if (fs::is_directory(p, sec)) {
      FileStamp ds = HashDir(p.string());
      paths.push_back(src + "#copydir");
      stamps.push_back(ds);
      if (file_count_out) {
        std::vector<std::string> rels;
        ListFilesRecursive(p.string(), &rels);
        *file_count_out += rels.size();
      }
    } else {
      add(src + "#copy");
    }
  }

  if (stamps_out) *stamps_out = stamps;

  std::ostringstream payload;
  payload << "codegen-inputs-v1\n";
  payload << g.ToIdentityJson().Dump(-1) << "\n";
  payload << "fileset:" << HashFileSet(paths, stamps) << "\n";
  if (!list_hash.empty()) payload << "list:" << list_hash << "\n";
  for (const auto& d : g.inputs.tool_dirs) {
    FileStamp ds = ToolDirHash(d);
    payload << "tool:" << d << ":" << ds.sha256 << "\n";
  }
  return Sha256Hex(payload.str());
}

GenPlanEntry CodegenEngine::PlanGenerator(const CodegenGenerator& g,
                                          const CodegenStateStore& state) const {
  GenPlanEntry e;
  e.name = g.name;
  size_t count = 0;
  uint64_t bytes = 0;
  std::vector<std::string> missing;
  std::string ih = ComputeInputsHash(g, nullptr, &missing, &count, &bytes);
  e.input_file_count = count;
  e.input_bytes = bytes;
  e.inputs_hash = ih;
  e.missing_inputs = missing;

  auto it = state.generators.find(g.name);
  if (it == state.generators.end() || it->second.status == "never") {
    e.decision = GenDecision::kNoState;
    e.reason = "no prior state";
    return e;
  }
  if (it->second.status == "failed") {
    e.decision = GenDecision::kFailedPrev;
    e.reason = "previous run failed: " + it->second.error;
    return e;
  }
  if (!missing.empty()) {
    e.decision = GenDecision::kInputMissing;
    std::string list;
    for (size_t i = 0; i < missing.size() && i < 5; ++i)
      list += (list.empty() ? "" : ", ") + missing[i];
    if (missing.size() > 5) list += ", ...";
    e.reason = "missing input file(s): " + list;
    return e;
  }
  if (!options_.force && it->second.inputs_hash == ih) {
    // Verify recorded outputs still match.
    std::vector<std::string> bad;
    for (const auto& [p, h] : it->second.outputs) {
      FileStamp s = HashFile((fs::path(options_.repo_root) / p).string());
      if (!s.exists || s.sha256 != h) bad.push_back(p);
    }
    if (bad.empty()) {
      e.decision = GenDecision::kUpToDate;
      e.reason = "inputs unchanged and outputs verified";
      return e;
    }
    e.decision = GenDecision::kRun;
    std::string list;
    for (size_t i = 0; i < bad.size() && i < 5; ++i)
      list += (list.empty() ? "" : ", ") + bad[i];
    e.reason = "recorded output missing/modified: " + list;
    return e;
  }
  if (!options_.force) {
    std::string oh;
    if (state.HasCacheHit(ih, &oh)) {
      e.decision = GenDecision::kCacheHit;
      e.reason = "inputs match a previous successful build (cache)";
      return e;
    }
  }
  e.decision = options_.force ? GenDecision::kRunForced : GenDecision::kRun;
  e.reason = options_.force ? "forced" : "inputs changed";
  return e;
}

std::vector<GenPlanEntry> CodegenEngine::PlanAll(
    const CodegenStateStore& state, const std::string& only) const {
  std::vector<GenPlanEntry> plan;
  std::map<std::string, bool> dep_ok;
  for (const auto& g : registry_.generators) {
    if (!only.empty() && g.name != only) continue;
    if (!g.enabled) {
      GenPlanEntry e;
      e.name = g.name;
      e.decision = GenDecision::kCatalog;
      e.reason = "registered for audit; not wired for execution (enabled=false)";
      plan.push_back(e);
      continue;
    }
    GenPlanEntry e = PlanGenerator(g, state);
    bool deps_good = true;
    for (const auto& d : g.deps) {
      auto dit = dep_ok.find(d);
      bool ok = dit != dep_ok.end() ? dit->second : true;  // unknown => assume
      if (!ok) deps_good = false;
    }
    if (!deps_good && e.decision == GenDecision::kRun) {
      e.decision = GenDecision::kDepFailed;
      e.reason = "a dependency did not build successfully";
    }
    dep_ok[g.name] =
        e.decision == GenDecision::kUpToDate || e.decision == GenDecision::kRun ||
        e.decision == GenDecision::kRunForced;
    plan.push_back(e);
  }
  return plan;
}

std::string CodegenEngine::Substitute(const std::string& in,
                                      const std::string& stage) const {
  auto rep = [](std::string s, const std::string& from, const std::string& to) {
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
      s.replace(pos, from.size(), to);
      pos += to.size();
    }
    return s;
  };
  std::string s = in;
  s = rep(s, "@repo@", options_.repo_root);
  s = rep(s, "@gen@", options_.gen_dir);
  s = rep(s, "@stage@", stage);
  s = rep(s, "@mw@", options_.mw_root);
  return s;
}

std::vector<std::pair<std::string, std::string>>
CodegenEngine::EnumerateStagingOutputs(const CodegenGenerator& g,
                                       const std::string& stage) const {
  std::vector<std::pair<std::string, std::string>> out;  // (rel, staging path)
  fs::path base = fs::path(stage) / g.outputs.base;
  std::error_code ec;
  for (const auto& f : g.outputs.files) {
    fs::path p = base / f;
    if (!fs::exists(p, ec)) continue;  // validated by caller
    out.emplace_back(RelGeneric(p, base), p.string());
  }
  for (const auto& d : g.outputs.scan) {
    std::vector<std::string> rels;
    ListFilesRecursive((base / d).string(), &rels);
    for (const auto& r : rels) {
      bool excluded = false;
      for (const auto& suf : g.outputs.scan_exclude)
        if (r.size() >= suf.size() &&
            r.compare(r.size() - suf.size(), suf.size(), suf) == 0)
          excluded = true;
      if (excluded) continue;
      out.emplace_back(RelGeneric(base / d / r, base), (base / d / r).string());
    }
  }
  std::sort(out.begin(), out.end());
  return out;
}

bool CodegenEngine::RunGenerator(const CodegenGenerator& g,
                                 GeneratorState* state,
                                 GeneratorRunResult* result,
                                 std::string* materialized_list_path,
                                 const std::string& inputs_hash,
                                 const CodegenStateStore* cache_store) {
  fs::path mw_root(options_.mw_root);
  fs::path stage = mw_root / "staging" / g.name;
  fs::path log_path = mw_root / "logs" / (g.name + ".log");
  std::error_code ec;
  fs::create_directories(mw_root / "logs", ec);
  fs::create_directories(mw_root / "state", ec);

  fs::path gen_base = fs::path(options_.gen_dir) / g.outputs.base;

  // State keys are repo-relative so Verify/Clean/stale-detection can resolve
  // them uniformly; falls back to absolute when gen_dir is outside repo_root.
  auto state_key = [&](const std::string& rel) -> std::string {
    std::error_code Kec;
    std::string r =
        fs::relative(gen_base / rel, options_.repo_root, Kec).generic_string();
    return Kec || r.rfind("..", 0) == 0 ? (gen_base / rel).string() : r;
  };

  // ---- Cache-hit fast path: restore previous outputs from the CAS ----
  if (!options_.force && cache_store && !inputs_hash.empty()) {
    std::string oh;
    if (cache_store->HasCacheHit(inputs_hash, &oh)) {
      auto set = cache_store->output_sets.find(oh);
      if (set != cache_store->output_sets.end() && !set->second.empty()) {
        bool all_present = true;
        for (const auto& [p, h] : set->second)
          if (!cas_->Has(h)) { all_present = false; break; }
        if (all_present) {
          for (const auto& [p, h] : set->second) {
            // State keys are repo-relative (see state_key below).
            std::string dest = (fs::path(options_.repo_root) / p).string();
            int m = cas_->Materialize(h, dest);
            if (m < 0) {
              result->error = "cache restore failed for " + dest;
              state->status = "failed";
              state->error = result->error;
              return false;
            }
            if (m == 0) ++result->materialize.written;
            else ++result->materialize.identical;
            ++result->materialize.outputs_total;
          }
          result->ran = false;
          result->from_cache = true;
          result->ok = true;
          state->status = "built";
          state->inputs_hash = inputs_hash;
          state->outputs_hash = oh;
          state->outputs = set->second;
          state->last_run_utc = UtfNow();
          state->command = "mw codegen: restored from cache (no script run)";
          state->error.clear();
          return true;
        }
        // Blobs evicted => fall through to a real run.
      }
    }
  }

  fs::remove_all(stage, ec);
  fs::create_directories(stage, ec);

  // Pre-create parent dirs of declared output files: some upstream scripts
  // (e.g. validate_web_idl.py) write directly into their --output path and
  // do not create intermediate directories themselves.
  for (const auto& f : g.outputs.files) {
    std::error_code dec;
    fs::path target = stage / g.outputs.base / fs::path(f);
    if (!target.parent_path().empty())
      fs::create_directories(target.parent_path(), dec);
  }

  // Materialize the input list into staging (@LIST@ token). When
  // list_extra_files are declared (e.g. generated testing IDLs) they are
  // appended, mirroring upstream GN's extra action inputs.
  std::string list_arg;
  if (!g.inputs.resolve_list.empty()) {
    std::ostringstream merged;
    std::string text;
    if (!ReadFileBytes(
            (fs::path(options_.repo_root) / g.inputs.resolve_list).string(),
            &text)) {
      result->error = "cannot read list " + g.inputs.resolve_list;
      state->status = "failed";
      state->error = result->error;
      return false;
    }
    merged << text;
    for (const auto& extra : g.inputs.list_extra_files) merged << extra << "\n";
    fs::path list_out = stage / (g.name + "_list.txt");
    if (!WriteFileAtomic(list_out.string(), merged.str())) {
      result->error = "cannot write merged list " + list_out.string();
      state->status = "failed";
      state->error = result->error;
      return false;
    }
    list_arg = list_out.string();
  }

  // stage_copy: mirror declared input paths into staging (upstream GN's
  // shared target_gen_dir semantics, e.g. mojom parser modules).
  for (const auto& entry : g.inputs.stage_copy) {
    std::string src = entry, dest = entry;
    size_t sep = entry.find("::");
    if (sep != std::string::npos) {
      src = entry.substr(0, sep);
      dest = entry.substr(sep + 2);
    }
    fs::path s = fs::path(options_.repo_root) / src;
    fs::path d = stage / dest;
    std::error_code cc;
    if (fs::is_directory(s, cc)) {
      std::vector<std::string> rels;
      if (!ListFilesRecursive(s.string(), &rels)) {
        result->error = "stage_copy: cannot list " + src;
        state->status = "failed";
        state->error = result->error;
        return false;
      }
      for (const auto& r : rels) {
        fs::path sp = s / r, dp = d / r;
        std::error_code pc;
        fs::create_directories(dp.parent_path(), pc);
        fs::copy_file(sp, dp, fs::copy_options::overwrite_existing, pc);
        if (pc) {
          result->error = "stage_copy failed: " + sp.string();
          state->status = "failed";
          state->error = result->error;
          return false;
        }
      }
    } else {
      std::error_code pc;
      fs::create_directories(d.parent_path(), pc);
      fs::copy_file(s, d, fs::copy_options::overwrite_existing, pc);
      if (pc) {
        result->error = "stage_copy failed: " + s.string();
        state->status = "failed";
        state->error = result->error;
        return false;
      }
    }
  }

  // Build argv.
  std::vector<std::string> argv;
  argv.push_back(g.interpreter);
  argv.push_back((fs::path(options_.repo_root) / g.script).string());
  for (const auto& a : g.args) {
    std::string s = Substitute(a, stage.string());
    if (s == "@LIST@") s = list_arg;
    argv.push_back(s);
  }

  // Environment.
  std::map<std::string, std::string> env;
  if (!g.pythonpath.empty()) {
    std::ostringstream pp;
    for (size_t i = 0; i < g.pythonpath.size(); ++i) {
      if (i) pp << ':';
      pp << (fs::path(options_.repo_root) / g.pythonpath[i]).string();
    }
    if (const char* existing = std::getenv("PYTHONPATH"))
      pp << ':' << existing;
    env["PYTHONPATH"] = pp.str();
  }
  env["PYTHONHASHSEED"] = "0";  // deterministic pickles/sets across runs
  env["PYTHONIOENCODING"] = "utf-8";

  ProcessOptions popts;
  popts.cwd = options_.repo_root;
  popts.timeout_sec = g.timeout_sec;
  popts.env = env;

  std::string command_line;
  for (const auto& a : argv) command_line += (command_line.empty() ? "" : " ") + a;
  state->command = command_line;
  state->log_path = (mw_root / "logs" / (g.name + ".log")).string();

  ProcessResult pr = RunProcess(argv, popts);

  // Log.
  {
    std::ofstream lg(log_path.string(), std::ios::app);
    lg << "==== " << UtfNow() << " " << g.name << " ====\n"
       << "$ " << command_line << "\n"
       << pr.output;
    if (pr.timed_out) lg << "\n[TIMEOUT after " << g.timeout_sec << "s]\n";
    if (!pr.error.empty()) lg << "\n[ERROR] " << pr.error << "\n";
    lg << "\n";
  }

  result->ran = true;
  if (!pr.started) {
    result->error = pr.error;
    state->status = "failed";
    state->error = pr.error;
    return false;
  }
  if (pr.timed_out || !pr.ok()) {
    std::string tail = pr.output.size() > 2000
                           ? pr.output.substr(pr.output.size() - 2000)
                           : pr.output;
    result->error = pr.timed_out ? "timeout" : ("exit " +
                                                std::to_string(pr.exit_code) +
                                                "\n" + tail);
    state->status = "failed";
    state->error = result->error;
    return false;
  }

  // Enumerate + CAS + materialize.
  auto outputs = EnumerateStagingOutputs(g, stage.string());
  if (outputs.empty()) {
    result->error = "generator produced no declared outputs";
    state->status = "failed";
    state->error = result->error;
    return false;
  }
  // MW-6d: enforce the output contract BEFORE anything reaches CAS or
  // state — exit code 0 alone is never sufficient. A violating run is a
  // failure: nothing is recorded, nothing is materialized.
  {
    auto violations = CheckContract(g, outputs);
    if (!violations.empty()) {
      std::string msg = "output contract violated (" +
                        std::to_string(violations.size()) + " clause(s)):";
      size_t shown = 0;
      for (const auto& v : violations) {
        if (shown++ == 12) {
          msg += "\n  - ... and " +
                 std::to_string(violations.size() - shown + 1) + " more";
          break;
        }
        msg += "\n  - " + (v.rel.empty() ? std::string("(generator)") : v.rel) +
               ": " + v.detail;
      }
      result->error = msg;
      state->status = "failed";
      state->error = msg;
      // Append to the generator log for post-mortem.
      std::error_code lec;
      if (fs::exists(log_path, lec)) {
        std::string log;
        if (ReadFileBytes(log_path.string(), &log))
          WriteFileAtomic(log_path.string(), log + "\n[CONTRACT] " + msg +
                                                      "\n");
      }
      return false;
    }
  }
  std::map<std::string, std::string> new_outputs;
  for (const auto& [rel, staging_path] : outputs) {
    std::string hash = cas_->PutFile(staging_path);
    if (hash.empty()) {
      result->error = "CAS put failed for " + rel;
      state->status = "failed";
      state->error = result->error;
      return false;
    }
    std::string dest = (gen_base / rel).string();
    int m = cas_->Materialize(hash, dest);
    if (m < 0) {
      result->error = "materialize failed for " + dest;
      state->status = "failed";
      state->error = result->error;
      return false;
    }
    if (m == 0) ++result->materialize.written;
    else ++result->materialize.identical;
    ++result->materialize.outputs_total;
    new_outputs[state_key(rel)] = hash;
  }
  // Stale cleanup: previously recorded outputs no longer produced.
  for (const auto& [old_path, _] : state->outputs) {
    if (new_outputs.count(old_path)) continue;
    fs::path p = fs::path(options_.repo_root) / old_path;
    std::error_code rec;
    if (fs::exists(p, rec)) {
      std::error_code ecs;
      auto size = fs::file_size(p, ecs);
      fs::remove(p, ec);
      if (!rec) {
        ++result->materialize.removed_stale;
        result->materialize.stale_removed.push_back(old_path);
        if (!ecs) result->materialize.removed_bytes += size;
      }
    }
  }

  state->status = "built";
  state->outputs = new_outputs;
  std::ostringstream oh;
  for (const auto& [p, h] : new_outputs) oh << p << ":" << h << "\n";
  state->outputs_hash = Sha256Hex(oh.str());
  state->last_run_utc = UtfNow();
  state->error.clear();
  if (materialized_list_path) *materialized_list_path = list_arg;

  // Staging is disposable once materialized (contents live in CAS).
  fs::remove_all(stage, ec);
  return true;
}

CodegenRunReport CodegenEngine::Run(const CodegenStateStore& prior,
                                    const std::string& only,
                                    bool write_state) {
  CodegenRunReport report;
  CodegenStateStore state = prior;
  if (state.path.empty()) {
    state.path = (fs::path(options_.mw_root) / "state" / "codegen.json").string();
    report.state_path = state.path;
  } else {
    report.state_path = state.path;
  }
  {
    std::error_code ec;
    fs::create_directories(fs::path(options_.mw_root) / "state", ec);
  }

  // Working order: registry order, filtered by |only|. Catalog-only
  // generators are never selected for execution.
  std::vector<const CodegenGenerator*> selected;
  for (const auto& g : registry_.generators)
    if (g.enabled && (only.empty() || g.name == only)) selected.push_back(&g);

  std::map<std::string, bool> dep_ok;
  bool aborted = false;
  for (const CodegenGenerator* gp : selected) {
    const CodegenGenerator& g = *gp;
    GenPlanEntry entry = PlanGenerator(g, state);
    report.plan.push_back(entry);
    GeneratorRunResult rr;
    rr.name = g.name;

    // Dependency gate: if a dep failed earlier in this run, this generator
    // must not run AND must not be reported up-to-date (ninja-style: a
    // failure taints the downstream chain even when its own inputs look
    // unchanged on disk). Deps not part of this run (--task) are assumed
    // satisfied on disk.
    bool dep_failed = false;
    for (const auto& d : g.deps) {
      auto it = dep_ok.find(d);
      if (it != dep_ok.end() && !it->second) dep_failed = true;
    }

    if (dep_failed) {
      entry.decision = GenDecision::kDepFailed;
      entry.reason = "dependency did not build in this run";
      rr.error = entry.reason;
      report.results.push_back(rr);
      dep_ok[g.name] = false;
      aborted = true;
      continue;
    }

    if (!options_.force && entry.decision == GenDecision::kUpToDate) {
      rr.ok = true;
      rr.ran = false;
      report.results.push_back(rr);
      dep_ok[g.name] = true;
      continue;
    }
    if (entry.decision == GenDecision::kInputMissing) {
      rr.ok = false;
      rr.error = entry.reason;
      report.results.push_back(rr);
      dep_ok[g.name] = false;
      aborted = true;
      continue;
    }

    GeneratorState st = state.generators.count(g.name)
                          ? state.generators[g.name]
                          : GeneratorState();
    long long t0 = NowMs();
    std::string merged_list;
    bool ok = RunGenerator(g, &st, &rr, &merged_list, entry.inputs_hash,
                           &state);
    st.duration_ms = NowMs() - t0;
    rr.duration_ms = st.duration_ms;
    st.inputs_hash = entry.inputs_hash;
    state.generators[g.name] = st;
    if (ok && !rr.from_cache && write_state)
      state.RecordCache(entry.inputs_hash, st.outputs);
    rr.ok = ok;
    report.results.push_back(rr);
    dep_ok[g.name] = ok;
    if (write_state) state.Save(state.path);
    if (!ok) {
      aborted = true;
      continue;
    }
  }
  if (write_state) {
    std::vector<std::string> protect;
    for (const auto& [name, st] : state.generators)
      if (st.status == "built") protect.push_back(st.inputs_hash);
    state.PruneCache(32, protect);  // keep cache bounded and deterministic
    state.Save(state.path);
  }
  report.ok = !aborted;
  report.outputs_hash = StateOutputsHash(state);
  return report;
}

// ---------------------------------------------------------------- contract --
// MW-6d: output-contract checking. Shared by RunGenerator (staged files,
// before CAS/state) and Verify (materialized files, after the fact).
std::vector<CodegenEngine::ContractViolation> CodegenEngine::CheckContract(
    const CodegenGenerator& g,
    const std::vector<std::pair<std::string, std::string>>& files) const {
  std::vector<ContractViolation> violations;
  const GenContract& c = g.contract;
  if (!c.enabled) return violations;

  if (files.size() < c.min_files) {
    violations.push_back({"", "produced " + std::to_string(files.size()) +
                                  " output(s); contract requires >= " +
                                  std::to_string(c.min_files)});
  }
  std::set<std::string> have;
  for (const auto& [rel, path] : files) have.insert(rel);
  for (const auto& e : c.expect) {
    if (have.count(e)) continue;
    // Suffix match: run-time keys are generator-relative, Verify keys are
    // repo-relative (gen/... prefix) — accept either namespace.
    std::string suffix = "/" + e;
    bool found = false;
    for (const auto& h : have)
      if (h.size() >= suffix.size() &&
          h.compare(h.size() - suffix.size(), suffix.size(), suffix) == 0) {
        found = true;
        break;
      }
    if (!found)
      violations.push_back({e, "declared expected output was not produced"});
  }

  // Decode the magic clause once (invalid hex is itself a contract error).
  std::string magic;
  bool magic_bad = false;
  if (!c.magic_hex.empty()) {
    if (c.magic_hex.size() % 2 != 0) {
      magic_bad = true;
    } else {
      for (size_t i = 0; i + 1 < c.magic_hex.size(); i += 2) {
        int hi = -1, lo = -1;
        char a = c.magic_hex[i], b = c.magic_hex[i + 1];
        auto hv = [](char ch) -> int {
          if (ch >= '0' && ch <= '9') return ch - '0';
          if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
          if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
          return -1;
        };
        hi = hv(a);
        lo = hv(b);
        if (hi < 0 || lo < 0) {
          magic_bad = true;
          break;
        }
        magic.push_back(static_cast<char>(hi * 16 + lo));
      }
    }
  }
  if (magic_bad)
    violations.push_back({"", "contract magic_hex is not valid hex: \"" +
                                  c.magic_hex + "\""});

  for (const auto& [rel, path] : files) {
    std::string bytes;
    if (!ReadFileBytes(path, &bytes)) {
      violations.push_back({rel, "output file is unreadable"});
      continue;
    }
    if (bytes.size() < c.min_bytes) {
      violations.push_back({rel, std::to_string(bytes.size()) +
                                     " bytes < contract min_bytes " +
                                     std::to_string(c.min_bytes)});
    }
    if (!magic_bad && !magic.empty() &&
        bytes.compare(0, magic.size(), magic) != 0) {
      violations.push_back({rel, "leading bytes != contract magic_hex " +
                                     c.magic_hex});
    }
    for (const auto& m : c.contains) {
      if (bytes.find(m) == std::string::npos)
        violations.push_back({rel, "missing marker \"" + m + "\""});
    }
  }
  return violations;
}

std::vector<CodegenEngine::VerifyIssue> CodegenEngine::Verify(
    const CodegenStateStore& state, const std::string& only) const {
  std::vector<VerifyIssue> issues;
  for (const auto& [name, st] : state.generators) {
    if (!only.empty() && name != only) continue;
    auto git = registry_.index.find(name);
    if (git == registry_.index.end()) continue;
    const CodegenGenerator& g = registry_.generators[git->second];
    std::vector<std::pair<std::string, std::string>> contract_files;
    for (const auto& [p, h] : st.outputs) {
      FileStamp s = HashFile((fs::path(options_.repo_root) / p).string());
      if (!s.exists) {
        issues.push_back({name, p, "missing", ""});
        continue;
      }
      if (s.sha256 != h) {
        issues.push_back({name, p, "drift",
                          "on-disk sha256 differs from recorded output"});
        continue;
      }
      // Generator-relative key for contract reporting: state keys are
      // repo-relative; strip the gen dir prefix when present.
      contract_files.push_back({p, (fs::path(options_.repo_root) / p).string()});
    }
    if (g.contract.enabled) {
      auto violations = CheckContract(g, contract_files);
      for (const auto& v : violations)
        issues.push_back({name, v.rel, "contract", v.detail});
    }
  }
  return issues;
}

CodegenEngine::CleanStats CodegenEngine::Clean(const CodegenStateStore& state,
                                               bool outputs, bool state_file,
                                               bool cas, bool staging,
                                               bool logs) {
  CleanStats stats;
  std::error_code ec;
  if (outputs) {
    for (const auto& [name, st] : state.generators) {
      for (const auto& [p, _] : st.outputs) {
        fs::path fp = fs::path(options_.repo_root) / p;
        if (fs::exists(fp, ec)) {
          auto size = fs::file_size(fp, ec);
          fs::remove(fp, ec);
          if (!ec) {
            ++stats.outputs_removed;
            stats.bytes_freed += size;
          }
        }
      }
    }
  }
  if (state_file) {
    if (fs::exists(state.path, ec)) fs::remove(state.path, ec);
    stats.state_removed = true;
  }
  if (cas) {
    stats.cas_bytes_freed = cas_->Purge();
    stats.cas_purged = true;
  }
  if (staging) {
    fs::remove_all(fs::path(options_.mw_root) / "staging", ec);
    stats.staging_removed = true;
  }
  if (logs) {
    fs::remove_all(fs::path(options_.mw_root) / "logs", ec);
    stats.logs_removed = true;
  }
  return stats;
}

std::string CodegenEngine::StateOutputsHash(const CodegenStateStore& state) {
  std::ostringstream os;
  os << "mw-codegen-outputs-v1\n";
  for (const auto& [name, st] : state.generators)
    os << name << ":" << st.status << ":" << st.inputs_hash << ":"
       << st.outputs_hash << "\n";
  return Sha256Hex(os.str());
}

}  // namespace mw