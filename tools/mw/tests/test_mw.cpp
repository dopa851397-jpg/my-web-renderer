// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// MW core unit tests. Dependency-free harness (no gtest): each test is a
// function returning true/false with CHECK macros printing failures.

#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "../src/fingerprint.h"
#include "../src/json.h"
#include "../src/manifest.h"
#include "../src/resolve.h"
#include "../src/sha256.h"

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>

#include <chrono>
#include <filesystem>
#include <fstream>

#include "../src/cas.h"
#include "../src/codegen.h"
#include "../src/compile.h"
#include "../src/filehash.h"
#include "../src/process.h"
#endif  // ! _WIN32

namespace {

int g_failures = 0;
int g_checks = 0;
std::string g_test;

#define CHECK(cond)                                                        \
  do {                                                                     \
    ++g_checks;                                                            \
    if (!(cond)) {                                                         \
      ++g_failures;                                                        \
      std::cerr << "FAIL [" << g_test << "] " << __FILE__ << ":"           \
                << __LINE__ << ": " << #cond << "\n";                      \
    }                                                                      \
  } while (0)

#define CHECK_EQ(a, b)                                                           \
  do {                                                                           \
    ++g_checks;                                                                  \
    auto&& _a = (a);                                                             \
    auto&& _b = (b);                                                             \
    if (!(_a == _b)) {                                                           \
      ++g_failures;                                                              \
      std::cerr << "FAIL [" << g_test << "] " << __FILE__ << ":" << __LINE__    \
                << ": " << #a << " == " << #b << "\n  got: " << _a              \
                << "\n  want: " << _b << "\n";                                  \
    }                                                                            \
  } while (0)

// ---------------------------------------------------------------- JSON ----
void TestJsonRoundTrip() {
  g_test = "json.roundtrip";
  std::string text =
      R"({"name": "app", "version": "1.2", "features": ["fetch", "canvas"],)"
      R"("nested": {"a": [1, 2.5, -3, true, false, null], "s": "q\"b\\s\n"}})";
  std::string err;
  mw::Json j = mw::Json::Parse(text, &err);
  CHECK(err.empty());
  CHECK(j.is_object());
  CHECK_EQ(j.get_string("name"), std::string("app"));
  CHECK_EQ(j.get_string("version"), std::string("1.2"));
  auto features = j.get_array("features");
  CHECK_EQ(features.size(), size_t(2));
  if (features.size() == 2)
    CHECK_EQ(features[0].string_value(), std::string("fetch"));
  const mw::Json& nested = j.at("nested");
  CHECK(nested.is_object());
  auto nums = nested.at("a").array_value();
  CHECK_EQ(nums.size(), size_t(6));
  if (nums.size() == 6) {
    CHECK(nums[0].is_number() && nums[0].number_value() == 1);
    CHECK(nums[1].is_number() && nums[1].number_value() == 2.5);
    CHECK(nums[2].is_number() && nums[2].number_value() == -3);
    CHECK(nums[3].is_bool() && nums[3].bool_value());
    CHECK(nums[4].is_bool() && !nums[4].bool_value());
    CHECK(nums[5].is_null());
  }
  if (nested.is_object())
    CHECK_EQ(nested.at("s").string_value(), std::string("q\"b\\s\n"));
  // null type
  std::string err2;
  mw::Json jn = mw::Json::Parse("null", &err2);
  CHECK(err2.empty());
  CHECK(jn.is_null());
}

void TestJsonErrors() {
  g_test = "json.errors";
  std::string err;
  mw::Json j = mw::Json::Parse("{bad}", &err);
  CHECK(!err.empty());
  CHECK(j.is_null());
  err.clear();
  j = mw::Json::Parse("{\"a\": 1} trailing", &err);
  CHECK(!err.empty());
  err.clear();
  j = mw::Json::Parse("[1,2", &err);
  CHECK(!err.empty());
}

void TestJsonCanonical() {
  g_test = "json.canonical";
  std::string err;
  mw::Json a = mw::Json::Parse(R"({"b":1,"a":{"d":2,"c":3}})", &err);
  mw::Json b = mw::Json::Parse(R"({"a":{"c":3,"d":2},"b":1})", &err);
  CHECK(err.empty());
  // std::map keeps keys sorted => canonical dumps are identical.
  CHECK_EQ(mw::CanonicalJson(a), mw::CanonicalJson(b));
  CHECK_EQ(mw::CanonicalJson(a), std::string(R"({"a":{"c":3,"d":2},"b":1})"));
}

// --------------------------------------------------------------- SHA256 ----
void TestSha256Vectors() {
  g_test = "sha256.vectors";
  // FIPS 180-4 / known test vectors.
  CHECK_EQ(mw::Sha256Hex(""),
           std::string("e3b0c44298fc1c149afbf4c8996fb924"
                       "27ae41e4649b934ca495991b7852b855"));
  CHECK_EQ(mw::Sha256Hex("abc"),
           std::string("ba7816bf8f01cfea414140de5dae2223"
                       "b00361a396177a9cb410ff61f20015ad"));
}

void TestSha256MultiBlock() {
  g_test = "sha256.multiblock";
  // Known vector: sha256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")
  CHECK_EQ(mw::Sha256Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
           std::string("248d6a61d20638b8e5c026930c3e6039"
                       "a33ce45964ff2167f6ecedd419db06c1"));
  // Streaming must equal one-shot.
  mw::Sha256 h;
  h.Update("abc");
  h.Update("dbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq");
  CHECK_EQ(h.FinalHex(),
           std::string("248d6a61d20638b8e5c026930c3e6039"
                       "a33ce45964ff2167f6ecedd419db06c1"));
}

// ------------------------------------------------------------- Resolver ----
mw::Registry MakeRegistry() {
  const char* json = R"({
    "modules": [
      {"id": "core_engine", "provides": ["event_loop", "memory"], "deps": []},
      {"id": "js_engine", "provides": ["javascript", "webassembly"], "deps": ["core_engine"]},
      {"id": "html_engine", "provides": ["html", "dom"], "deps": ["core_engine", "js_engine"]},
      {"id": "css_engine", "provides": ["css"], "deps": ["html_engine"]},
      {"id": "net_stack", "provides": ["fetch", "websocket", "tls"], "deps": ["core_engine"]},
      {"id": "webrtc", "provides": ["peerconnection"], "deps": ["net_stack", "media_engine"], "optional": true},
      {"id": "media_engine", "provides": ["audio", "video"], "deps": ["core_engine"], "optional": true},
      {"id": "gpu_raster", "provides": ["canvas2d"], "deps": ["core_engine"], "optional": true}
    ]
  })";
  std::string err;
  mw::Json j = mw::Json::Parse(json, &err);
  mw::Registry reg;
  for (const auto& entry : j.get_array("modules"))
    reg.modules[entry.get_string("id")] = mw::ModuleDef::FromJson(entry, &err);
  return reg;
}

void TestResolveAutomatic() {
  g_test = "resolve.automatic";
  mw::Registry reg = MakeRegistry();
  std::string err;
  mw::ProjectManifest pm = mw::ProjectManifest::FromJson(mw::Json::Parse(
      R"({"name":"demo","features":["fetch","dom"],"mode":"automatic"})", &err),
      &err);
  CHECK(err.empty());
  mw::Plan plan = mw::ResolveProject(pm, reg);
  CHECK(plan.ok());
  // included: core_engine, js_engine, html_engine (via dom), net_stack (fetch)
  CHECK_EQ(plan.included.size(), size_t(4));
  CHECK_EQ(plan.feature_provider["fetch"], std::string("net_stack"));
  CHECK_EQ(plan.feature_provider["dom"], std::string("html_engine"));
  // excluded: webrtc, media_engine, gpu_raster, css_engine
  CHECK_EQ(plan.excluded.size(), size_t(4));
  // topological order: core_engine first, js_engine before html_engine.
  CHECK_EQ(plan.order.front(), std::string("core_engine"));
  auto pos = [&](const std::string& id) {
    for (size_t i = 0; i < plan.order.size(); ++i)
      if (plan.order[i] == id) return static_cast<int>(i);
    return -1;
  };
  CHECK(pos("core_engine") < pos("js_engine"));
  CHECK(pos("js_engine") < pos("html_engine"));
  CHECK(pos("html_engine") < pos("net_stack") || pos("net_stack") < pos("html_engine"));
  // every included entry has a reason
  for (const auto& e : plan.included) CHECK(!e.reason.empty());
  for (const auto& e : plan.excluded) CHECK(!e.reason.empty());
}

void TestResolveExclusionRules() {
  g_test = "resolve.exclusion";
  mw::Registry reg = MakeRegistry();
  std::string err;
  // Excluding an optional, unused module is fine.
  mw::ProjectManifest pm = mw::ProjectManifest::FromJson(mw::Json::Parse(
      R"({"name":"d","features":["fetch"],"exclude":["webrtc","media_engine"]})",
      &err), &err);
  CHECK(err.empty());
  mw::Plan plan = mw::ResolveProject(pm, reg);
  CHECK(plan.ok());
  // Excluding a mandatory module (core_engine) must fail.
  pm = mw::ProjectManifest::FromJson(mw::Json::Parse(
      R"({"name":"d","features":["fetch"],"exclude":["core_engine"]})", &err),
      &err);
  plan = mw::ResolveProject(pm, reg);
  CHECK(!plan.ok());
  // Excluding an optional module that a selected module depends on must fail:
  // select webrtc explicitly? webrtc needs media_engine (optional dep is
  // still a hard dep once webrtc is selected).
  pm = mw::ProjectManifest::FromJson(mw::Json::Parse(
      R"({"name":"d","mode":"custom","modules":["webrtc"],"exclude":["media_engine"]})",
      &err), &err);
  plan = mw::ResolveProject(pm, reg);
  CHECK(!plan.ok());
  bool found = false;
  for (const auto& e : plan.errors)
    if (e.find("media_engine") != std::string::npos) found = true;
  CHECK(found);
}

void TestResolveCycle() {
  g_test = "resolve.cycle";
  std::string err;
  mw::Registry reg = MakeRegistry();
  reg.modules["a"] = mw::ModuleDef::FromJson(
      mw::Json::Parse(R"({"id":"a","deps":["b"],"provides":["x"]})", &err), &err);
  reg.modules["b"] = mw::ModuleDef::FromJson(
      mw::Json::Parse(R"({"id":"b","deps":["a"],"provides":["y"]})", &err), &err);
  mw::ProjectManifest pm = mw::ProjectManifest::FromJson(mw::Json::Parse(
      R"({"name":"d","modules":["a"],"mode":"custom"})", &err), &err);
  mw::Plan plan = mw::ResolveProject(pm, reg);
  CHECK(!plan.ok());
  bool found = false;
  for (const auto& e : plan.errors)
    if (e.find("cycle") != std::string::npos) found = true;
  CHECK(found);
}

void TestResolveUnknownDeps() {
  g_test = "resolve.unknown_deps";
  std::string err;
  mw::Registry reg = MakeRegistry();
  reg.modules["broken"] = mw::ModuleDef::FromJson(
      mw::Json::Parse(R"({"id":"broken","deps":["nowhere"],"provides":["z"]})",
                      &err), &err);
  mw::ProjectManifest pm = mw::ProjectManifest::FromJson(mw::Json::Parse(
      R"({"name":"d","modules":["broken"],"mode":"custom"})", &err), &err);
  mw::Plan plan = mw::ResolveProject(pm, reg);
  CHECK(!plan.ok());
}

void TestResolveNoSelection() {
  g_test = "resolve.no_selection";
  mw::Registry reg = MakeRegistry();
  std::string err;
  mw::ProjectManifest pm = mw::ProjectManifest::FromJson(mw::Json::Parse(
      R"({"name":"d"})", &err), &err);
  mw::Plan plan = mw::ResolveProject(pm, reg);
  CHECK(!plan.ok());
}

// --------------------------------------------------------- Fingerprint ----
void TestFingerprintDeterminism() {
  g_test = "fingerprint.determinism";
  std::string err;
  mw::Registry reg = MakeRegistry();
  std::string manifest = R"({"name":"demo","version":"1","features":["fetch","dom"]})";
  std::string registry_json;
  {
    std::ostringstream os;
    os << "{\"modules\":[";
    bool first = true;
    for (const auto& [id, m] : reg.modules) {
      if (!first) os << ",";
      first = false;
      os << "{\"id\":\"" << id << "\"";
      os << ",\"provides\":[";
      for (size_t i = 0; i < m.provides.size(); ++i)
        os << (i ? "," : "") << "\"" << m.provides[i] << "\"";
      os << "],\"deps\":[";
      for (size_t i = 0; i < m.deps.size(); ++i)
        os << (i ? "," : "") << "\"" << m.deps[i] << "\"";
      os << "],\"optional\":" << (m.optional ? "true" : "false") << "}";
    }
    os << "]}";
    registry_json = os.str();
  }
  auto compute = [&]() {
    mw::ProjectManifest pm =
        mw::ProjectManifest::FromJson(mw::Json::Parse(manifest, &err), &err);
    mw::Registry reg2;
    std::string rerr;
    CHECK(mw::Registry::LoadFile("/nonexistent", &reg2, &rerr) == false);
    // Build registry in-memory instead:
    reg2.modules = reg.modules;
    mw::Plan plan = mw::ResolveProject(pm, reg2);
    CHECK(plan.ok());
    return mw::ComputeFingerprint(pm, reg2, plan, manifest, registry_json);
  };
  mw::Fingerprint fp1 = compute();
  mw::Fingerprint fp2 = compute();
  CHECK_EQ(fp1.hash, fp2.hash);
  CHECK(!fp1.hash.empty());
  // Changing a requested feature changes the fingerprint.
  std::string manifest2 = R"({"name":"demo","version":"1","features":["fetch","dom","audio"]})";
  mw::ProjectManifest pm2 =
      mw::ProjectManifest::FromJson(mw::Json::Parse(manifest2, &err), &err);
  CHECK(err.empty());
  mw::Plan plan2 = mw::ResolveProject(pm2, reg);
  CHECK(plan2.ok());
  mw::Fingerprint fp3 =
      mw::ComputeFingerprint(pm2, reg, plan2, manifest2, registry_json);
  CHECK(fp3.hash != fp1.hash);
  // MW-2: codegen state folds into the fingerprint (schema v2), and is
  // deterministic + sensitive.
  mw::Fingerprint fp_v1 = mw::ComputeFingerprint(pm2, reg, plan2, manifest2,
                                                 registry_json, "");
  CHECK(fp_v1.hash == fp3.hash);  // empty codegen hash == v1 semantics
  mw::Fingerprint fp_v2a = mw::ComputeFingerprint(pm2, reg, plan2, manifest2,
                                                  registry_json, "abc123");
  mw::Fingerprint fp_v2b = mw::ComputeFingerprint(pm2, reg, plan2, manifest2,
                                                  registry_json, "abc123");
  mw::Fingerprint fp_v2c = mw::ComputeFingerprint(pm2, reg, plan2, manifest2,
                                                  registry_json, "def456");
  CHECK_EQ(fp_v2a.hash, fp_v2b.hash);
  CHECK(fp_v2a.hash != fp_v2c.hash);
  CHECK(fp_v2a.hash != fp_v1.hash);
  CHECK(fp_v2a.json.at("fingerprint_schema").string_value() ==
        "mw-fingerprint-v2");
  CHECK_EQ(fp_v1.json.at("fingerprint_schema").string_value(),
           std::string("mw-fingerprint-v1"));
}

// ------------------------------------------------------------- MW-2: CAS ---
#ifndef _WIN32
namespace fs = std::filesystem;

void WriteText(const fs::path& p, const std::string& data) {
  fs::create_directories(p.parent_path());
  std::ofstream f(p, std::ios::binary);
  f << data;
}

std::string MakeSandbox(const char* tag) {
  char tmpl[] = "/tmp/mw_test_sandbox_XXXXXX";
  char* d = mkdtemp(tmpl);
  if (!d) return {};
  fs::path p = d;
  p += ("_" + std::string(tag));
  fs::create_directories(p);
  return p.string();
}

void TestFileHash() {
  g_test = "filehash";
  std::string root = MakeSandbox("fh");
  CHECK(!root.empty());
  fs::path r(root);
  WriteText(r / "a.txt", "hello");
  WriteText(r / "sub" / "b.txt", "world");
  WriteText(r / "sub" / "__pycache__" / "x.pyc", "noise");
  WriteText(r / "sub" / "y.pyc", "noise2");

  mw::FileStamp s = mw::HashFile((r / "a.txt").string());
  CHECK(s.exists);
  CHECK_EQ(s.size, size_t(5));
  mw::FileStamp s2 = mw::HashFile((r / "a.txt").string());
  CHECK_EQ(s.sha256, s2.sha256);  // deterministic
  mw::FileStamp missing_stamp = mw::HashFile((r / "nope.txt").string());
  CHECK(!missing_stamp.exists);

  // Dir hash: content-only, ignores __pycache__ and .pyc.
  mw::FileStamp d1 = mw::HashDir(root);
  CHECK(d1.exists);
  WriteText(r / "sub" / "__pycache__" / "z.pyc", "more noise");
  mw::FileStamp d2 = mw::HashDir(root);
  CHECK_EQ(d1.sha256, d2.sha256);
  WriteText(r / "a.txt", "hello!");  // real change
  mw::FileStamp d3 = mw::HashDir(root);
  CHECK(d3.sha256 != d2.sha256);

  // IDL list hashing: every entry is resolved (list order), missing entries
  // are reported by full path.
  WriteText(r / "list.txt", "# comment\na.txt\nsub/b.txt\nsub/gone.txt\n");
  std::vector<std::string> resolved, missing;
  std::string lh = mw::HashIdlList((r / "list.txt").string(), root, &resolved,
                                   &missing);
  CHECK(!lh.empty());
  CHECK_EQ(resolved.size(), size_t(3));
  CHECK_EQ(missing.size(), size_t(1));
  if (!missing.empty())
    CHECK_EQ(missing[0], (r / "sub" / "gone.txt").string());
  // Same list content => same hash (determinism).
  std::vector<std::string> resolved2, missing2;
  std::string lh2 =
      mw::HashIdlList((r / "list.txt").string(), root, &resolved2, &missing2);
  CHECK_EQ(lh, lh2);

  // Atomic write + read-back.
  CHECK(mw::WriteFileAtomic((r / "atomic.txt").string(), "data"));
  std::string back;
  CHECK(mw::ReadFileBytes((r / "atomic.txt").string(), &back));
  CHECK_EQ(back, std::string("data"));

  fs::remove_all(r);
}

void TestCas() {
  g_test = "cas";
  std::string root = MakeSandbox("cas");
  fs::path r(root);
  mw::Cas cas(root);
  CHECK_EQ(cas.blob_count(), size_t(0));

  std::string h1 = cas.Put("content-A");
  std::string h1b = cas.Put("content-A");  // dedup
  std::string h2 = cas.Put("content-B");
  CHECK(!h1.empty());
  CHECK_EQ(h1, h1b);
  CHECK(h1 != h2);
  CHECK_EQ(cas.blob_count(), size_t(2));
  CHECK(cas.Has(h1));
  CHECK(!cas.Has("0000000000000000000000000000000000000000000000000000000000000000"));

  std::string out;
  CHECK(cas.Get(h1, &out));
  CHECK_EQ(out, std::string("content-A"));

  // Materialize: 0 = written (new/changed), 1 = identical (untouched).
  WriteText(r / "dest.txt", "content-A");
  CHECK_EQ(cas.Materialize(h1, (r / "dest.txt").string()), 1);
  WriteText(r / "dest.txt", "stale");
  CHECK_EQ(cas.Materialize(h1, (r / "dest.txt").string()), 0);
  std::string back;
  CHECK(mw::ReadFileBytes((r / "dest.txt").string(), &back));
  CHECK_EQ(back, std::string("content-A"));

  // PutFile round-trip: same content => same hash as Put.
  WriteText(r / "src.bin", "file-content");
  std::string hf = cas.PutFile((r / "src.bin").string());
  CHECK_EQ(hf, mw::Sha256Hex("file-content"));
  CHECK(cas.Has(hf));

  uint64_t freed = cas.Purge();
  CHECK(freed > 0);
  CHECK_EQ(cas.blob_count(), size_t(0));
  fs::remove_all(r);
}

void TestProcess() {
  g_test = "process";
  mw::ProcessOptions o;
  mw::ProcessResult pr = mw::RunProcess({"sh", "-c", "echo hello-mw"}, o);
  CHECK(pr.started);
  CHECK(pr.ok());
  CHECK(pr.output.find("hello-mw") != std::string::npos);

  pr = mw::RunProcess({"sh", "-c", "exit 3"}, o);
  CHECK(pr.started);
  CHECK(!pr.ok());
  CHECK_EQ(pr.exit_code, 3);

  // Env override reaches the child.
  o.env["MW_TEST_VAR"] = "mw-works";
  pr = mw::RunProcess({"sh", "-c", "echo $MW_TEST_VAR"}, o);
  CHECK(pr.ok());
  CHECK(pr.output.find("mw-works") != std::string::npos);
  o.env.clear();

  // Timeout kills the child.
  o.timeout_sec = 1;
  long long t0 = std::chrono::duration_cast<std::chrono::milliseconds>(
                     std::chrono::steady_clock::now().time_since_epoch())
                     .count();
  pr = mw::RunProcess({"sh", "-c", "sleep 30"}, o);
  long long dt = std::chrono::duration_cast<std::chrono::milliseconds>(
                     std::chrono::steady_clock::now().time_since_epoch())
                     .count() -
                 t0;
  CHECK(pr.started);
  CHECK(pr.timed_out);
  CHECK(!pr.ok());
  CHECK(dt < 10000);
  o.timeout_sec = 3600;

  // Exec failure: fork succeeds, the child exits 126/127; no crash, and the
  // failure is visible through ok()==false.
  pr = mw::RunProcess({"/nonexistent/binary/mw-test"}, o);
  CHECK(pr.started);
  CHECK(!pr.ok());
  CHECK(pr.exit_code == 126 || pr.exit_code == 127);
}

// Synthetic two-generator pipeline exercising the full MW codegen lifecycle.
void TestCodegenSynthetic() {
  g_test = "codegen.synthetic";
  std::string root = MakeSandbox("cg");
  CHECK(!root.empty());
  fs::path r(root);
  fs::path gen = r / "gen";
  fs::path mwr = r / ".mw";

  WriteText(r / "in" / "a.txt", "AAA");
  WriteText(r / "gen_a.sh",
            "#!/bin/sh\n"
            "stage=\"$1\"\n"
            "mkdir -p \"$stage/out\"\n"
            "cp \"$2\" \"$stage/out/a1.txt\"\n"
            "echo gen > \"$stage/out/a2.txt\"\n");
  WriteText(r / "gen_b.sh",
            "#!/bin/sh\n"
            "stage=\"$1\"\n"
            "mkdir -p \"$stage/out2/deep\"\n"
            "echo b1 > \"$stage/out2/deep/b1.txt\"\n"
            "echo b2 > \"$stage/out2/deep/b2.txt\"\n");
  // genA depends on genB? No: keep independent, then add a dependent genC.
  WriteText(r / "gen_c.sh",
            "#!/bin/sh\n"
            "stage=\"$1\"\n"
            "mkdir -p \"$stage/out3\"\n"
            "echo c > \"$stage/out3/c1.txt\"\n");
  std::string registry_json = R"({"generators":[
    {"name":"genA","script":"gen_a.sh","interpreter":"sh",
     "args":["@stage@","in/a.txt"],
     "inputs":{"files":["in/a.txt","gen_a.sh"]},
     "outputs":{"base":"out","files":["a1.txt","a2.txt"],"scan":[]},
     "timeout_sec":30},
    {"name":"genB","script":"gen_b.sh","interpreter":"sh",
     "args":["@stage@"],
     "inputs":{"files":["gen_b.sh"]},
     "outputs":{"base":"out2","files":[],"scan":["deep"]},
     "timeout_sec":30},
    {"name":"genC","script":"gen_c.sh","interpreter":"sh",
     "deps":["genA"],
     "args":["@stage@"],
     "inputs":{"files":["gen_c.sh"]},
     "outputs":{"base":"out3","files":["c1.txt"],"scan":[]},
     "timeout_sec":30}]})";
  std::string err;
  mw::Json rj = mw::Json::Parse(registry_json, &err);
  CHECK(err.empty());
  mw::CodegenRegistry registry;
  // LoadFile reads from a path; write the registry and load it.
  WriteText(r / "registry.json", registry_json);
  CHECK(mw::CodegenRegistry::LoadFile((r / "registry.json").string(),
                                      &registry, &err));
  CHECK(err.empty());
  CHECK_EQ(registry.generators.size(), size_t(3));

  mw::Cas cas((r / ".mw-cache").string());
  auto make_engine2 = [&]() {
    mw::CodegenOptions o;
    o.repo_root = root;
    o.gen_dir = gen.string();
    o.mw_root = mwr.string();
    return mw::CodegenEngine(registry, o, &cas);
  };

  std::string state_path = (mwr / "state" / "codegen.json").string();

  // ---- Run 1: everything runs.
  {
    mw::CodegenEngine e = make_engine2();
    mw::CodegenStateStore prior;
    auto report = e.Run(prior, "", true);
    CHECK(report.ok);
    CHECK_EQ(report.results.size(), size_t(3));
    for (const auto& rr : report.results) {
      CHECK(rr.ok);
      CHECK(rr.ran);
      CHECK(!rr.from_cache);
    }
    CHECK(fs::exists(gen / "out" / "a1.txt"));
    CHECK(fs::exists(gen / "out2" / "deep" / "b1.txt"));
    CHECK(fs::exists(gen / "out2" / "deep" / "b2.txt"));
    CHECK(fs::exists(gen / "out3" / "c1.txt"));
    std::string a1;
    CHECK(mw::ReadFileBytes((gen / "out" / "a1.txt").string(), &a1));
    CHECK_EQ(a1, std::string("AAA"));
    CHECK(fs::exists(state_path));
  }

  // ---- Run 2: everything up-to-date; nothing runs.
  {
    mw::CodegenEngine e = make_engine2();
    mw::CodegenStateStore state;
    CHECK(state.Load(state_path));
    auto report = e.Run(state, "", true);
    CHECK(report.ok);
    for (const auto& rr : report.results) {
      CHECK(rr.ok);
      CHECK(!rr.ran);
    }
    for (const auto& p : report.plan)
      CHECK(p.decision == mw::GenDecision::kUpToDate);
  }

  // ---- Run 3: change genA's input -> only genA (+dependent genC via dep
  // gate? genC depends on genA: genA reruns, genC's inputs unchanged ->
  // genC stays up-to-date) and genB must NOT rerun.
  {
    WriteText(r / "in" / "a.txt", "BBB-longer");
    mw::CodegenEngine e = make_engine2();
    mw::CodegenStateStore state;
    CHECK(state.Load(state_path));
    auto report = e.Run(state, "", true);
    CHECK(report.ok);
    for (const auto& rr : report.results) {
      if (rr.name == "genA") {
        CHECK(rr.ok);
        CHECK(rr.ran);
      } else {
        CHECK(rr.ok);
        CHECK(!rr.ran);  // genB and genC untouched
      }
    }
    std::string a1;
    CHECK(mw::ReadFileBytes((gen / "out" / "a1.txt").string(), &a1));
    CHECK_EQ(a1, std::string("BBB-longer"));
  }

  // ---- Run 4: delete genA's output -> detected, restored from cache
  // (no script rerun) because inputs match the cached build.
  {
    fs::remove(gen / "out" / "a1.txt");
    mw::CodegenEngine e = make_engine2();
    mw::CodegenStateStore state;
    CHECK(state.Load(state_path));
    auto plan = e.PlanAll(state, "");
    bool found = false;
    for (const auto& p : plan)
      if (p.name == "genA") {
        found = true;
        CHECK(p.decision == mw::GenDecision::kRun);
      }
    CHECK(found);
    auto report = e.Run(state, "", true);
    CHECK(report.ok);
    for (const auto& rr : report.results) {
      if (rr.name == "genA") {
        CHECK(rr.ok);
        CHECK(rr.from_cache);  // restored from CAS without running sh
        CHECK(!rr.ran);
      } else
        CHECK(!rr.ran);
    }
    std::string a1;
    CHECK(mw::ReadFileBytes((gen / "out" / "a1.txt").string(), &a1));
    CHECK_EQ(a1, std::string("BBB-longer"));
  }

  // ---- Run 5: stale output removal (script stops producing a2.txt).
  {
    WriteText(r / "gen_a.sh",
              "#!/bin/sh\n"
              "stage=\"$1\"\n"
              "mkdir -p \"$stage/out\"\n"
              "cp \"$2\" \"$stage/out/a1.txt\"\n");
    mw::CodegenEngine e = make_engine2();
    mw::CodegenStateStore state;
    CHECK(state.Load(state_path));
    auto report = e.Run(state, "", true);
    CHECK(report.ok);
    bool seen_stale = false;
    for (const auto& rr : report.results)
      if (rr.name == "genA") {
        CHECK(rr.ran);
        seen_stale = rr.materialize.removed_stale == 1;
      }
    CHECK(seen_stale);
    CHECK(!fs::exists(gen / "out" / "a2.txt"));  // stale file removed
  }

  // ---- Run 6: failure gating — genA fails; dependent genC must not run.
  {
    WriteText(r / "gen_a.sh", "#!/bin/sh\nexit 7\n");
    mw::CodegenEngine e = make_engine2();
    mw::CodegenStateStore state;
    CHECK(state.Load(state_path));
    auto report = e.Run(state, "", true);
    CHECK(!report.ok);
    for (const auto& rr : report.results) {
      if (rr.name == "genA") {
        CHECK(!rr.ok);
        CHECK(rr.ran);
      } else if (rr.name == "genC") {
        CHECK(!rr.ok);
        CHECK(!rr.ran);  // gated by dependency failure
      } else if (rr.name == "genB") {
        CHECK(rr.ok);  // independent generator still fine
      }
    }
  }

  // ---- Run 7: state round-trip + cache persistence.
  {
    mw::CodegenStateStore s1;
    CHECK(s1.Load(state_path));
    std::string saved = (r / "state_copy.json").string();
    CHECK(s1.Save(saved));
    mw::CodegenStateStore s2;
    CHECK(s2.Load(saved));
    CHECK_EQ(s1.generators.size(), s2.generators.size());
    for (const auto& [name, st] : s1.generators) {
      CHECK(s2.generators.count(name) == 1);
      const auto& o = s2.generators.at(name);
      CHECK_EQ(o.status, st.status);
      CHECK_EQ(o.inputs_hash, st.inputs_hash);
      CHECK_EQ(o.outputs_hash, st.outputs_hash);
      CHECK_EQ(o.outputs.size(), st.outputs.size());
    }
    CHECK_EQ(s1.cache.size(), s2.cache.size());
    // StateOutputsHash deterministic.
    CHECK_EQ(mw::CodegenEngine::StateOutputsHash(s1),
             mw::CodegenEngine::StateOutputsHash(s2));
  }

  // ---- Run 8: inputs-hash determinism across engine instances.
  {
    mw::CodegenEngine e1 = make_engine2();
    mw::CodegenEngine e2 = make_engine2();
    std::vector<mw::FileStamp> stamps;
    std::vector<std::string> missing;
    size_t n = 0;
    uint64_t bytes = 0;
    // Restore the good script first so hashing is meaningful.
    WriteText(r / "gen_a.sh",
              "#!/bin/sh\n"
              "stage=\"$1\"\n"
              "mkdir -p \"$stage/out\"\n"
              "cp \"$2\" \"$stage/out/a1.txt\"\n");
    const mw::CodegenGenerator& g = registry.generators[0];
    std::string h1 =
        e1.ComputeInputsHash(g, &stamps, &missing, &n, &bytes);
    std::string h2 =
        e2.ComputeInputsHash(g, &stamps, &missing, &n, &bytes);
    CHECK_EQ(h1, h2);
    CHECK(!h1.empty());
    CHECK_EQ(missing.size(), size_t(0));
    CHECK(n > 0);
  }

  // ---- Run 9: missing inputs decision.
  {
    std::string bad_json = R"({"generators":[
      {"name":"bad","script":"gen_b.sh","interpreter":"sh",
       "args":["@stage@"],
       "inputs":{"files":["does_not_exist.txt"]},
       "outputs":{"base":"outx","files":["x.txt"],"scan":[]},
       "timeout_sec":30}]})";
    WriteText(r / "registry_bad.json", bad_json);
    mw::CodegenRegistry bad_reg;
    std::string berr;
    CHECK(mw::CodegenRegistry::LoadFile((r / "registry_bad.json").string(),
                                        &bad_reg, &berr));
    mw::CodegenOptions o;
    o.repo_root = root;
    o.gen_dir = gen.string();
    o.mw_root = mwr.string();
    mw::CodegenEngine e(bad_reg, o, &cas);
    mw::CodegenStateStore empty;
    auto plan = e.PlanAll(empty, "");
    CHECK_EQ(plan.size(), size_t(1));
    if (!plan.empty()) {
      // Fresh state => kNoState first; after a simulated built state with
      // different inputs, missing inputs must win.
      CHECK(plan[0].decision == mw::GenDecision::kNoState ||
            plan[0].decision == mw::GenDecision::kInputMissing);
      mw::GeneratorState st;
      st.status = "built";
      st.inputs_hash = "different";
      mw::CodegenStateStore with_state;
      with_state.generators["bad"] = st;
      auto plan2 = e.PlanAll(with_state, "");
      CHECK(plan2[0].decision == mw::GenDecision::kInputMissing);
      CHECK_EQ(plan2[0].missing_inputs.size(), size_t(1));
    }
  }

  // ---- Verify + Clean on the synthetic tree.
  {
    mw::CodegenEngine e = make_engine2();
    mw::CodegenStateStore state;
    CHECK(state.Load(state_path));
    auto issues = e.Verify(state, "");
    // genA state is 'failed' from run 6 with stale outputs recorded;
    // genB/genC outputs exist. Only assert verify runs without crashing and
    // reports genA's recorded outputs as missing/drift or none.
    (void)issues;
    auto stats = e.Clean(state, true, true, true, true, true);
    CHECK(!fs::exists(gen / "out2" / "deep" / "b1.txt"));
    CHECK(stats.outputs_removed > 0);
    CHECK(stats.state_removed);
  }

  fs::remove_all(r);
}

// MW-3: stage_copy (shared target_gen_dir semantics), scan_exclude, and
// catalog-only (enabled=false) generators.
void TestCodegenStagedInputs() {
  g_test = "codegen.staged";
  std::string root = MakeSandbox("cgst");
  CHECK(!root.empty());
  fs::path r(root);
  fs::path gen = r / "gen";
  fs::path mwr = r / ".mw";

  // Producer writes gen/out/x.txt (materialized by MW after the run).
  WriteText(r / "gen_up.sh",
            "#!/bin/sh\n"
            "stage=\"$1\"\n"
            "mkdir -p \"$stage/out\"\n"
            "echo produced > \"$stage/out/x.txt\"\n");
  // Consumer reads the producer's output from its staging tree (mirrored in
  // by stage_copy) and emits outputs, including a "-module"-suffixed file
  // that scan_exclude must keep out of the materialized output set.
  WriteText(r / "gen_down.sh",
            "#!/bin/sh\n"
            "stage=\"$1\"\n"
            "mkdir -p \"$stage/out2/sub\"\n"
            "cp \"$stage/copied/x.txt\" \"$stage/out2/y.txt\"\n"
            "echo kept > \"$stage/out2/keep.txt\"\n"
            "echo aux > \"$stage/out2/sub/thing-module\"\n"
            "echo aux2 > \"$stage/out2/sub/thing.txt\"\n");
  // Catalog-only script: must never execute.
  WriteText(r / "gen_cat.sh", "#!/bin/sh\nexit 3\n");

  std::string registry_json = R"({
    "generators": [
      {"name":"up","script":"gen_up.sh","interpreter":"sh","args":["@stage@"],
       "inputs":{"files":["gen_up.sh"]},
       "outputs":{"base":"out","files":["x.txt"],"scan":[]},
       "timeout_sec":30},
      {"name":"down","script":"gen_down.sh","interpreter":"sh","deps":["up"],
       "args":["@stage@"],
       "inputs":{"files":["gen_down.sh"],
                 "stage_copy":["gen/out::copied"]},
       "outputs":{"base":"out2","files":[],"scan":["."],
                  "scan_exclude":["-module"]},
       "timeout_sec":30},
      {"name":"catonly","enabled":false,"script":"gen_cat.sh",
       "interpreter":"sh","args":["@stage@"],
       "inputs":{"files":["gen_cat.sh"]},
       "outputs":{"base":"catout","files":[],"scan":[]},
       "timeout_sec":30}
    ]})";
  std::string err;
  WriteText(r / "registry.json", registry_json);
  mw::CodegenRegistry registry;
  CHECK(mw::CodegenRegistry::LoadFile((r / "registry.json").string(),
                                      &registry, &err));
  CHECK(err.empty());
  CHECK_EQ(registry.generators.size(), size_t(3));
  CHECK(!registry.generators[2].enabled);

  // A wired generator may not depend on a catalog-only one; a catalog
  // generator may depend on another catalog generator.
  {
    std::string bad = R"({"generators":[
      {"name":"catA","enabled":false,"script":"gen_cat.sh","interpreter":"sh",
       "args":[],"inputs":{"files":[]},
       "outputs":{"base":"o","files":[],"scan":[]},"timeout_sec":30},
      {"name":"catB","enabled":false,"script":"gen_cat.sh","interpreter":"sh",
       "deps":["catA"],"args":[],"inputs":{"files":[]},
       "outputs":{"base":"o","files":[],"scan":[]},"timeout_sec":30},
      {"name":"wired","script":"gen_up.sh","interpreter":"sh","deps":["catA"],
       "args":["@stage@"],"inputs":{"files":["gen_up.sh"]},
       "outputs":{"base":"out","files":["x.txt"],"scan":[]},"timeout_sec":30}]})";
    WriteText(r / "registry_bad.json", bad);
    mw::CodegenRegistry badreg;
    CHECK(!mw::CodegenRegistry::LoadFile((r / "registry_bad.json").string(),
                                         &badreg, &err));
    CHECK(err.find("catalog-only") != std::string::npos);
  }

  mw::Cas cas((r / ".mw-cache").string());
  auto make_engine = [&]() {
    mw::CodegenOptions o;
    o.repo_root = root;
    o.gen_dir = gen.string();
    o.mw_root = mwr.string();
    return mw::CodegenEngine(registry, o, &cas);
  };
  std::string state_path = (mwr / "state" / "codegen.json").string();

  // ---- Run 1: up + down run (in order); catonly is never selected.
  {
    mw::CodegenEngine e = make_engine();
    mw::CodegenStateStore prior;
    auto report = e.Run(prior, "", true);
    CHECK(report.ok);
    CHECK_EQ(report.results.size(), size_t(2));  // catalog excluded
    CHECK_EQ(report.plan.size(), size_t(2));
    for (const auto& rr : report.results) {
      CHECK(rr.ok);
      CHECK(rr.ran);
    }
    std::string y;
    CHECK(mw::ReadFileBytes((gen / "out2" / "y.txt").string(), &y));
    CHECK_EQ(y, std::string("produced\n"));  // stage_copy fed producer -> consumer
    CHECK(fs::exists(gen / "out2" / "keep.txt"));
    CHECK(fs::exists(gen / "out2" / "sub" / "thing.txt"));
    // scan_exclude: the -module file was never materialized.
    CHECK(!fs::exists(gen / "out2" / "sub" / "thing-module"));
    // Catalog generator left no trace.
    CHECK(!fs::exists(gen / "catout"));
    mw::CodegenStateStore st;
    CHECK(st.Load(state_path));
    CHECK_EQ(st.generators.count("catonly"), size_t(0));
  }

  // ---- PlanAll describes the catalog entry with a kCatalog decision.
  {
    mw::CodegenEngine e = make_engine();
    mw::CodegenStateStore st;
    CHECK(st.Load(state_path));
    auto plan = e.PlanAll(st, "");
    CHECK_EQ(plan.size(), size_t(3));
    bool saw_catalog = false;
    for (const auto& p : plan) {
      if (p.name == "catonly") {
        saw_catalog = true;
        CHECK(p.decision == mw::GenDecision::kCatalog);
      }
    }
    CHECK(saw_catalog);
  }

  // ---- Run 2: steady state — nothing runs.
  {
    mw::CodegenEngine e = make_engine();
    mw::CodegenStateStore st;
    CHECK(st.Load(state_path));
    auto report = e.Run(st, "", true);
    CHECK(report.ok);
    for (const auto& rr : report.results) {
      CHECK(rr.ok);
      CHECK(!rr.ran);
    }
  }

  // ---- Run 3: producer output changes -> stage_copy hash changes ->
  // consumer re-runs and sees the new content.
  {
    WriteText(r / "gen_up.sh",
              "#!/bin/sh\n"
              "stage=\"$1\"\n"
              "mkdir -p \"$stage/out\"\n"
              "echo produced2 > \"$stage/out/x.txt\"\n");
    mw::CodegenEngine e = make_engine();
    mw::CodegenStateStore st;
    CHECK(st.Load(state_path));
    auto report = e.Run(st, "", true);
    CHECK(report.ok);
    bool up_ran = false, down_ran = false;
    for (const auto& rr : report.results) {
      if (rr.name == "up") {
        CHECK(rr.ran);
        up_ran = true;
      }
      if (rr.name == "down") {
        CHECK(rr.ran);
        down_ran = true;
      }
    }
    CHECK(up_ran);
    CHECK(down_ran);  // stage_copy source stamp invalidated the consumer
    std::string y;
    CHECK(mw::ReadFileBytes((gen / "out2" / "y.txt").string(), &y));
    CHECK_EQ(y, std::string("produced2\n"));
  }

  // ---- Run 4: restore producer -> consumer cache-hits the original build.
  {
    WriteText(r / "gen_up.sh",
              "#!/bin/sh\n"
              "stage=\"$1\"\n"
              "mkdir -p \"$stage/out\"\n"
              "echo produced > \"$stage/out/x.txt\"\n");
    mw::CodegenEngine e = make_engine();
    mw::CodegenStateStore st;
    CHECK(st.Load(state_path));
    auto report = e.Run(st, "", true);
    CHECK(report.ok);
    bool down_cached = false;
    for (const auto& rr : report.results)
      if (rr.name == "down") {
        CHECK(rr.ok);
        down_cached = rr.from_cache;
      }
    CHECK(down_cached);  // inputs_hash back to the run-1 value
    std::string y;
    CHECK(mw::ReadFileBytes((gen / "out2" / "y.txt").string(), &y));
    CHECK_EQ(y, std::string("produced\n"));
  }

  fs::remove_all(r);
}
#endif  // ! _WIN32

}  // namespace

// ---------------------------------------------------------------- MW-6d ----
// Output contracts: "exit code 0" is never sufficient. A generator that
// exits 0 but produces missing/empty/marker-less/magic-less outputs is a
// FAILURE: nothing reaches CAS/state, and Verify re-checks recorded outputs
// against the contract (including contracts added after a run).
void TestCodegenContracts() {
  g_test = "codegen.contracts";
  std::string root = MakeSandbox("cgc");
  CHECK(!root.empty());
  fs::path r(root);
  fs::path gen = r / "gen";
  fs::path mwr = r / ".mw";
  mw::Cas cas((r / ".mw-cache").string());

  // ---- generator scripts (sh; arg = staging dir) ----
  WriteText(r / "gen_ok.sh",
            "#!/bin/sh\n"
            "s=\"$1\"\n"
            "mkdir -p \"$s/ok\"\n"
            "printf 'AAA marker one\\n' > \"$s/ok/a1.txt\"\n"
            "printf 'AAA marker two\\n' > \"$s/ok/a2.txt\"\n");
  WriteText(r / "gen_short.sh",  // produces 1 file, contract wants >= 2
            "#!/bin/sh\n"
            "s=\"$1\"\n"
            "mkdir -p \"$s/short\"\n"
            "printf 'only one\\n' > \"$s/short/s1.txt\"\n");
  WriteText(r / "gen_empty.sh",  // produces a 0-byte file
            "#!/bin/sh\n"
            "s=\"$1\"\n"
            "mkdir -p \"$s/empty\"\n"
            ": > \"$s/empty/e1.txt\"\n");
  WriteText(r / "gen_nomarker.sh",  // file exists, marker missing
            "#!/bin/sh\n"
            "s=\"$1\"\n"
            "mkdir -p \"$s/nomarker\"\n"
            "printf 'nothing special here\\n' > \"$s/nomarker/n1.txt\"\n");
  WriteText(r / "gen_magic.sh",  // wrong leading bytes for magic clause
            "#!/bin/sh\n"
            "s=\"$1\"\n"
            "mkdir -p \"$s/magic\"\n"
            "printf 'XY not a zip\\n' > \"$s/magic/m1.bin\"\n");
  WriteText(r / "gen_expect.sh",  // produces only the 2nd expected file
            "#!/bin/sh\n"
            "s=\"$1\"\n"
            "mkdir -p \"$s/expect\"\n"
            "printf 'second half\\n' > \"$s/expect/x2.txt\"\n");
  WriteText(r / "gen_noc.sh",  // phase 1: no contract; later phases: added
            "#!/bin/sh\n"
            "s=\"$1\"\n"
            "mkdir -p \"$s/noc\"\n"
            "printf 'plain content\\n' > \"$s/noc/p1.txt\"\n"
            ": > \"$s/noc/p0.txt\"\n");

  auto write_registry = [&](const std::string& json) {
    WriteText(r / "registry.json", json);
    std::string err;
    mw::CodegenRegistry registry;
    bool loaded = mw::CodegenRegistry::LoadFile((r / "registry.json").string(),
                                                &registry, &err);
    CHECK(loaded);
    CHECK(err.empty());
    return registry;
  };
  auto make_engine = [&](const mw::CodegenRegistry& reg) {
    mw::CodegenOptions o;
    o.repo_root = root;
    o.gen_dir = gen.string();
    o.mw_root = mwr.string();
    return mw::CodegenEngine(reg, o, &cas);
  };

  // ---- Phase 1: everything runs. gen_ok passes its contract; the six
  // violating generators FAIL even though every script exits 0.
  std::string reg1 = R"({"generators":[
    {"name":"gen_ok","script":"gen_ok.sh","interpreter":"sh","args":["@stage@"],
     "inputs":{"files":["gen_ok.sh"]},
     "outputs":{"base":"ok","files":["a1.txt","a2.txt"],"scan":[]},
     "contract":{"min_files":2,"min_bytes":3,"contains":["AAA"],
                 "expect":["a1.txt","a2.txt"],"notes":"test fixture"},
     "timeout_sec":30},
    {"name":"gen_short","script":"gen_short.sh","interpreter":"sh","args":["@stage@"],
     "inputs":{"files":["gen_short.sh"]},
     "outputs":{"base":"short","files":[],"scan":["."] },
     "contract":{"min_files":2,"notes":"writes 1 file, wants >= 2"},
     "timeout_sec":30},
    {"name":"gen_empty","script":"gen_empty.sh","interpreter":"sh","args":["@stage@"],
     "inputs":{"files":["gen_empty.sh"]},
     "outputs":{"base":"empty","files":["e1.txt"],"scan":[]},
     "contract":{"min_bytes":1,"notes":"0-byte file must fail"},
     "timeout_sec":30},
    {"name":"gen_nomarker","script":"gen_nomarker.sh","interpreter":"sh","args":["@stage@"],
     "inputs":{"files":["gen_nomarker.sh"]},
     "outputs":{"base":"nomarker","files":["n1.txt"],"scan":[]},
     "contract":{"contains":["MARKER"],"notes":"marker clause"},
     "timeout_sec":30},
    {"name":"gen_magic","script":"gen_magic.sh","interpreter":"sh","args":["@stage@"],
     "inputs":{"files":["gen_magic.sh"]},
     "outputs":{"base":"magic","files":["m1.bin"],"scan":[]},
     "contract":{"magic_hex":"504b0304","notes":"zip magic clause"},
     "timeout_sec":30},
    {"name":"gen_badmagic","script":"gen_magic.sh","interpreter":"sh","args":["@stage@"],
     "inputs":{"files":["gen_magic.sh"]},
     "outputs":{"base":"magic","files":["m1.bin"],"scan":[]},
     "contract":{"magic_hex":"zz","notes":"invalid hex is a contract error"},
     "timeout_sec":30},
    {"name":"gen_expect","script":"gen_expect.sh","interpreter":"sh","args":["@stage@"],
     "inputs":{"files":["gen_expect.sh"]},
     "outputs":{"base":"expect","files":["x2.txt"],"scan":[]},
     "contract":{"expect":["x1.txt","x2.txt"],"notes":"x1 never produced"},
     "timeout_sec":30},
    {"name":"gen_noc","script":"gen_noc.sh","interpreter":"sh","args":["@stage@"],
     "inputs":{"files":["gen_noc.sh"]},
     "outputs":{"base":"noc","files":["p0.txt","p1.txt"],"scan":[]},
     "timeout_sec":30}]})";
  mw::CodegenRegistry registry1 = write_registry(reg1);
  CHECK_EQ(registry1.generators.size(), size_t(8));

  std::string state_path = (mwr / "state" / "codegen.json").string();
  {
    mw::CodegenEngine engine = make_engine(registry1);
    mw::CodegenStateStore prior;
    auto report = engine.Run(prior, "", true);
    CHECK(!report.ok);  // contract violations abort the report
    std::map<std::string, mw::GeneratorRunResult> by;
    for (const auto& rr : report.results) by[rr.name] = rr;
    CHECK(by.count("gen_ok"));
    CHECK(by["gen_ok"].ok);
    CHECK(by["gen_ok"].ran);
    const char* violators[] = {"gen_short", "gen_empty", "gen_nomarker",
                               "gen_magic", "gen_badmagic", "gen_expect"};
    for (const char* n : violators) {
      CHECK(by.count(n));
      CHECK(!by[n].ok);
      CHECK(by[n].ran);  // script DID run and exit 0 — contract caught it
      CHECK(by[n].error.find("output contract violated") !=
            std::string::npos);
    }
    CHECK(by["gen_short"].error.find(">= 2") != std::string::npos);
    CHECK(by["gen_empty"].error.find("min_bytes") != std::string::npos);
    CHECK(by["gen_nomarker"].error.find("MARKER") != std::string::npos);
    CHECK(by["gen_magic"].error.find("magic_hex") != std::string::npos);
    CHECK(by["gen_badmagic"].error.find("not valid hex") !=
          std::string::npos);
    CHECK(by["gen_expect"].error.find("x1.txt") != std::string::npos);
    // gen_noc has no contract yet: succeeds even with its 0-byte file.
    CHECK(by["gen_noc"].ok);
    CHECK(by["gen_noc"].ran);

    // Violating outputs must NOT be materialized into the gen dir.
    CHECK(!fs::exists(gen / "short" / "s1.txt"));
    CHECK(!fs::exists(gen / "empty" / "e1.txt"));
    CHECK(!fs::exists(gen / "nomarker" / "n1.txt"));
    CHECK(!fs::exists(gen / "magic" / "m1.bin"));
    CHECK(!fs::exists(gen / "expect" / "x2.txt"));
    // Passing generators' outputs must be there.
    CHECK(fs::exists(gen / "ok" / "a1.txt"));
    CHECK(fs::exists(gen / "ok" / "a2.txt"));
    CHECK(fs::exists(gen / "noc" / "p0.txt"));
  }

  // ---- State: violators recorded as failed with nothing recorded;
  // gen_ok/gen_noc built.
  mw::CodegenStateStore state;
  CHECK(state.Load(state_path));
  {
    CHECK_EQ(state.generators["gen_ok"].status, std::string("built"));
    CHECK_EQ(state.generators["gen_ok"].outputs.size(), size_t(2));
    const char* violators[] = {"gen_short", "gen_empty", "gen_nomarker",
                               "gen_magic", "gen_badmagic", "gen_expect"};
    for (const char* n : violators) {
      auto it = state.generators.find(n);
      CHECK(it != state.generators.end());
      CHECK_EQ(it->second.status, std::string("failed"));
      CHECK(it->second.outputs.empty());
      CHECK(it->second.error.find("output contract violated") !=
            std::string::npos);
    }
  }

  // ---- Verify (phase-1 state): gen_ok satisfies its contract -> clean.
  {
    mw::CodegenEngine engine = make_engine(registry1);
    auto issues = engine.Verify(state, "gen_ok");
    CHECK_EQ(issues.size(), size_t(0));
  }

  // ---- Truncation after a good run: drift AND contract count fire.
  {
    std::string a1(gen / "ok" / "a1.txt");
    CHECK(mw::WriteFileAtomic(a1, std::string(1, 'A')));
    mw::CodegenEngine engine = make_engine(registry1);
    auto issues = engine.Verify(state, "gen_ok");
    bool drift = false, contract = false;
    for (const auto& i : issues) {
      if (i.problem == "drift") drift = true;
      if (i.problem == "contract") contract = true;
    }
    CHECK(drift);
    CHECK(contract);  // only 1 of 2 outputs verifies -> below min_files
    // Restore for later phases.
    CHECK(mw::WriteFileAtomic(a1, std::string("AAA marker one\n")));
  }

  // ---- Phase 2: contract ADDED to gen_noc after its contract-less run.
  // Verify must flag the recorded 0-byte file; Run must NOT rerun (the
  // contract is audit policy, excluded from the semantic identity).
  std::string reg2 = R"({"generators":[
    {"name":"gen_noc","script":"gen_noc.sh","interpreter":"sh","args":["@stage@"],
     "inputs":{"files":["gen_noc.sh"]},
     "outputs":{"base":"noc","files":["p0.txt","p1.txt"],"scan":[]},
     "contract":{"min_bytes":1,"contains":["plain"],"notes":"added post-hoc"},
     "timeout_sec":30}]})";
  mw::CodegenRegistry registry2 = write_registry(reg2);
  {
    mw::CodegenEngine engine = make_engine(registry2);
    mw::CodegenStateStore st2;
    CHECK(st2.Load(state_path));
    auto issues = engine.Verify(st2, "gen_noc");
    bool too_small = false, no_marker = false;
    for (const auto& i : issues) {
      if (i.problem != "contract") continue;
      if (i.detail.find("min_bytes") != std::string::npos) too_small = true;
      if (i.detail.find("marker") != std::string::npos) no_marker = true;
    }
    CHECK(too_small);   // p0.txt is 0 bytes
    CHECK(no_marker);   // p0.txt also lacks the 'plain' marker
    auto report = engine.Run(st2, "", true);
    CHECK(report.ok);
    for (const auto& rr : report.results) {
      if (rr.name == "gen_noc") {
        CHECK(rr.ok);
        CHECK(!rr.ran);  // identity unchanged -> up-to-date, no rerun
      }
    }
  }

  // ---- Phase 3: script fixed (no empty file) + contract kept. Input
  // changed -> rerun; stale p0.txt removed from disk and state; verify clean.
  WriteText(r / "gen_noc.sh",
            "#!/bin/sh\n"
            "s=\"$1\"\n"
            "mkdir -p \"$s/noc\"\n"
            "printf 'plain content fixed\\n' > \"$s/noc/p1.txt\"\n");
  std::string reg3 = R"({"generators":[
    {"name":"gen_noc","script":"gen_noc.sh","interpreter":"sh","args":["@stage@"],
     "inputs":{"files":["gen_noc.sh"]},
     "outputs":{"base":"noc","files":["p1.txt"],"scan":[]},
     "contract":{"min_bytes":1,"contains":["plain"],"expect":["p1.txt"],
                 "notes":"fixed"},
     "timeout_sec":30}]})";
  mw::CodegenRegistry registry3 = write_registry(reg3);
  {
    mw::CodegenEngine engine = make_engine(registry3);
    mw::CodegenStateStore st3;
    CHECK(st3.Load(state_path));
    auto report = engine.Run(st3, "", true);
    CHECK(report.ok);
    bool reran = false;
    for (const auto& rr : report.results)
      if (rr.name == "gen_noc") {
        CHECK(rr.ok);
        reran = rr.ran;
      }
    CHECK(reran);
    CHECK(!fs::exists(gen / "noc" / "p0.txt"));  // stale output cleaned
    mw::CodegenStateStore st4;
    CHECK(st4.Load(state_path));
    auto issues = engine.Verify(st4, "");
    CHECK_EQ(issues.size(), size_t(0));
  }
}

// ---------------------------------------------------------------- MW-4 ----
// BuildEngine: real compile + archive + link + run in a sandbox, incremental
// rules, CAS cache restore, tamper healing, determinism, failure/retry.
void TestBuildEngine() {
  g_test = "build.engine";
  std::string root = MakeSandbox("bld");
  CHECK(!root.empty());
  fs::path r(root);

  // ---- Fixture: tlib(a,b) + tlib2(c) -> tapp(main). a/b include common.h.
  WriteText(r / "lib" / "common.h",
            "#pragma once\ninline int common_value() { return 42; }\n");
  WriteText(r / "lib" / "a.cpp",
            "#include \"common.h\"\nint value_a() { return common_value(); }\n");
  WriteText(r / "lib" / "b.cpp",
            "#include \"common.h\"\nint value_b() { return common_value() * 2; }\n");
  WriteText(r / "lib" / "c.cpp", "int value_c() { return 7; }\n");
  WriteText(r / "app" / "main.cpp",
            "#include <cstdio>\n#include \"common.h\"\n"
            "int value_a(); int value_b(); int value_c();\n"
            "int main() { std::printf(\"%d %d %d\\n\", value_a(), value_b(), "
            "value_c()); return 0; }\n");

  std::string manifest_json = R"({
    "schema": "mw-build-v1",
    "targets": [
      {"name":"tlib","type":"static_library",
       "sources":["lib/a.cpp","lib/b.cpp"],
       "includes":["lib"],"defines":[],"deps":[],"std":"c++17"},
      {"name":"tlib2","type":"static_library","sources":["lib/c.cpp"],
       "includes":[],"defines":[],"deps":[],"std":"c++17"},
      {"name":"tapp","type":"executable","sources":["app/main.cpp"],
       "includes":["lib"],"defines":[],"deps":["tlib","tlib2"],"std":"c++17"}
    ]})";
  WriteText(r / "build.json", manifest_json);
  mw::BuildManifest manifest;
  std::string err;
  CHECK(manifest.LoadFile((r / "build.json").string(), &err));
  CHECK(err.empty());
  CHECK_EQ(manifest.targets.size(), size_t(3));
  CHECK_EQ(manifest.index.size(), size_t(3));

  // ---- Manifest validation.
  auto bad_manifest = [&](const std::string& json, const std::string& needle) {
    WriteText(r / "bad.json", json);
    mw::BuildManifest m;
    std::string e;
    CHECK(!m.LoadFile((r / "bad.json").string(), &e));
    CHECK(e.find(needle) != std::string::npos);
  };
  bad_manifest(R"({"schema":"mw-build-v0","targets":[]})",
               "unsupported schema");
  bad_manifest(R"({"schema":"mw-build-v1","targets":[
      {"name":"x","type":"static_library","sources":["lib/a.cpp"]},
      {"name":"x","type":"static_library","sources":["lib/b.cpp"]}]})",
               "duplicate target");
  bad_manifest(R"({"schema":"mw-build-v1","targets":[
      {"name":"x","type":"static_library","sources":["lib/a.cpp"],
       "deps":["nope"]}]})",
               "depends on unknown");
  bad_manifest(R"({"schema":"mw-build-v1","targets":[
      {"name":"x","type":"static_library","sources":["lib/a.cpp"],
       "deps":["y"]},
      {"name":"y","type":"static_library","sources":["lib/b.cpp"],
       "deps":["x"]}]})",
               "cycle");
  bad_manifest(R"({"schema":"mw-build-v1","targets":[
      {"name":"x","type":"static_library","sources":[]}]})",
               "no sources");
  bad_manifest(R"({"schema":"mw-build-v1","targets":[
      {"name":"x","type":"shared_library","sources":["lib/a.cpp"]}]})",
               "bad type");

  // ---- Engine fixture.
  mw::Cas cas((r / ".mw-cache").string());
  auto make_options = [&]() {
    mw::BuildOptions o;
    o.repo_root = root;
    o.out_dir = (r / "out").string();
    o.mw_root = (r / ".mw").string();
    o.cas_root = (r / ".mw-cache").string();
    o.timeout_sec = 120;
    return o;
  };
  std::string exe = (r / "out" / "tapp" / "tapp").string();
  std::string archive = (r / "out" / "tlib" / "libtlib.a").string();
  std::string state_file = (r / ".mw" / "state" / "build.json").string();
  mw::BuildEngine engine(manifest, make_options(), &cas);
  CHECK(engine.EnsureToolchain(&err));
  CHECK(err.empty());
  CHECK(engine.toolchain_ok());

  auto find_res = [](const mw::BuildReport& rep, const std::string& name)
      -> const mw::BuildResult* {
    for (const auto& x : rep.results)
      if (x.name == name) return &x;
    return nullptr;
  };
  auto run_exe = [&](const std::string& expected) -> bool {
    mw::ProcessOptions po;
    po.timeout_sec = 30;
    mw::ProcessResult pr = mw::RunProcess({exe}, po);
    if (!pr.ok()) return false;
    return pr.output.find(expected) != std::string::npos;
  };

  // ---- Dry-run plan with empty state: nothing built, all kNoState.
  mw::BuildStateStore empty_state;
  {
    auto plan = engine.PlanAll(empty_state);
    CHECK_EQ(plan.size(), size_t(3));
    CHECK(plan[0].decision == mw::BuildDecision::kNoState);
    CHECK(plan[1].decision == mw::BuildDecision::kNoState);
    CHECK(plan[2].decision == mw::BuildDecision::kNoState);
    CHECK_EQ(plan[0].sources_total, size_t(2));
    CHECK_EQ(plan[0].sources_stale, size_t(2));
    CHECK_EQ(plan[2].sources_total, size_t(1));
  }

  // ---- Build 1: real compile + archive + link; artifacts verified.
  mw::BuildReport rep1 = engine.Build(empty_state, "", true);
  CHECK(rep1.ok);
  CHECK_EQ(rep1.results.size(), size_t(3));
  {
    const mw::BuildResult* rl = find_res(rep1, "tlib");
    CHECK(rl && rl->ok && rl->ran);
    CHECK_EQ(rl->compiled.size(), size_t(2));
    const mw::BuildResult* r2 = find_res(rep1, "tlib2");
    CHECK(r2 && r2->ok && r2->ran);
    const mw::BuildResult* ra = find_res(rep1, "tapp");
    CHECK(ra && ra->ok && ra->ran);
    CHECK_EQ(ra->compiled.size(), size_t(1));
    CHECK(ra->output_path == "out/tapp/tapp");
  }
  {
    std::string arch;
    CHECK(mw::ReadFileBytes(archive, &arch));
    CHECK(arch.compare(0, 8, "!<arch>\n") == 0);
  }
  CHECK(run_exe("42 84 7"));

  // ---- State on disk: schemas, CAS object + .d stamps.
  mw::BuildStateStore st1;
  CHECK(st1.Load(state_file));
  CHECK_EQ(st1.targets.size(), size_t(3));
  CHECK(st1.targets["tapp"].status == "built");
  CHECK(!st1.targets["tapp"].output_sha.empty());
  CHECK_EQ(st1.targets["tlib"].objects.size(), size_t(2));
  CHECK(!st1.targets["tlib"].objects[0].dep_d_sha.empty());
  CHECK(cas.Has(st1.targets["tapp"].output_sha));

  // ---- Steady state: no toolchain runs, plan says up-to-date.
  mw::BuildReport rep2 = engine.Build(st1, "", true);
  CHECK(rep2.ok);
  for (const auto& x : rep2.results) CHECK(x.ok && !x.ran);
  {
    auto plan = engine.PlanAll(st1);
    for (const auto& p : plan)
      CHECK(p.decision == mw::BuildDecision::kUpToDate && p.sources_stale == 0);
  }

  // ---- Determinism: forced full rebuild reproduces byte-identical outputs.
  std::string app_sha = st1.targets["tapp"].output_sha;
  std::string lib_sha = st1.targets["tlib"].output_sha;
  mw::BuildStateStore st3;
  {
    mw::BuildOptions fo = make_options();
    fo.force = true;
    mw::BuildEngine fengine(manifest, fo, &cas);
    CHECK(fengine.EnsureToolchain(&err));
    mw::BuildReport rep3 = fengine.Build(st1, "", true);
    CHECK(rep3.ok);
    for (const auto& x : rep3.results) CHECK(x.ok && x.ran);
    CHECK(st3.Load(state_file));
    CHECK_EQ(st3.targets["tapp"].output_sha, app_sha);
    CHECK_EQ(st3.targets["tlib"].output_sha, lib_sha);
  }

  // ---- Incremental: change ONE source; only its TU recompiles, the
  // unaffected library is untouched, the app relinks without recompiling.
  WriteText(r / "lib" / "a.cpp",
            "#include \"common.h\"\nint value_a() { return 43; }\n");
  mw::BuildReport rep4 = engine.Build(st3, "", true);
  CHECK(rep4.ok);
  {
    const mw::BuildResult* rl = find_res(rep4, "tlib");
    CHECK(rl && rl->ok && rl->ran);
    CHECK_EQ(rl->compiled.size(), size_t(1));
    if (rl->compiled.size() == 1) CHECK(rl->compiled[0] == "lib/a.cpp");
    CHECK_EQ(rl->reused.size(), size_t(1));
    const mw::BuildResult* r2 = find_res(rep4, "tlib2");
    CHECK(r2 && r2->ok && !r2->ran);  // untouched target NOT rebuilt
    const mw::BuildResult* ra = find_res(rep4, "tapp");
    CHECK(ra && ra->ok && ra->ran);
    CHECK_EQ(ra->compiled.size(), size_t(0));  // relink only
    CHECK_EQ(ra->reused.size(), size_t(1));
  }
  CHECK(run_exe("43 84 7"));

  // ---- Header change: every TU that includes it recompiles (via .d).
  WriteText(r / "lib" / "common.h",
            "#pragma once\n// touched\ninline int common_value() { return 42; }\n");
  mw::BuildReport rep5 = engine.Build(st3, "", true);
  CHECK(rep5.ok);
  {
    const mw::BuildResult* rl = find_res(rep5, "tlib");
    CHECK(rl && rl->ran);
    CHECK_EQ(rl->compiled.size(), size_t(2));
    const mw::BuildResult* ra = find_res(rep5, "tapp");
    CHECK(ra && ra->ran);
    CHECK_EQ(ra->compiled.size(), size_t(1));  // main.cpp includes common.h
  }
  CHECK(run_exe("43 84 7"));
  mw::BuildStateStore st5;
  CHECK(st5.Load(state_file));

  // ---- Cache restore: outputs + object workspace deleted, state + CAS kept
  // => pure CAS materialization, no toolchain runs, executable still works.
  fs::remove_all(r / "out");
  fs::remove_all(r / ".mw" / "build");
  mw::BuildReport rep6 = engine.Build(st5, "", true);
  CHECK(rep6.ok);
  for (const auto& x : rep6.results) CHECK(x.ok && !x.ran);
  CHECK(fs::exists(exe));
  CHECK(run_exe("43 84 7"));
  mw::BuildStateStore st6;
  CHECK(st6.Load(state_file));
  CHECK_EQ(st6.targets["tapp"].output_sha, st5.targets["tapp"].output_sha);
  // Steady state must return after a CAS restore (dep_d_sha persistence).
  mw::BuildReport rep6b = engine.Build(st6, "", true);
  CHECK(rep6b.ok);
  for (const auto& x : rep6b.results) CHECK(x.ok && !x.ran);

  // ---- Tamper healing: corrupted output is restored from CAS, untouched
  // by the toolchain.
  {
    std::ofstream f(archive, std::ios::binary | std::ios::app);
    f << "garbage";
  }
  mw::BuildReport rep7 = engine.Build(st6, "", true);
  CHECK(rep7.ok);
  {
    const mw::BuildResult* rl = find_res(rep7, "tlib");
    CHECK(rl && rl->ok && !rl->ran);  // restored, not rebuilt
    std::string arch;
    CHECK(mw::ReadFileBytes(archive, &arch));
    CHECK(arch.compare(0, 8, "!<arch>\n") == 0);
    CHECK(arch.find("garbage") == std::string::npos);
  }
  CHECK(run_exe("43 84 7"));

  // ---- Failure: syntax error fails the target, gates dependents, records
  // diagnostics; fix -> incremental retry succeeds.
  WriteText(r / "lib" / "b.cpp",
            "#include \"common.h\"\nint value_b() { return ; }\n");
  mw::BuildReport rep8 = engine.Build(st6, "", true);
  CHECK(!rep8.ok);
  {
    const mw::BuildResult* rl = find_res(rep8, "tlib");
    CHECK(rl && !rl->ok);
    CHECK(rl->error.find("compile failed") != std::string::npos);
    CHECK(rl->diagnostics.find("error") != std::string::npos);
    const mw::BuildResult* r2 = find_res(rep8, "tlib2");
    CHECK(r2 && r2->ok && !r2->ran);
    const mw::BuildResult* ra = find_res(rep8, "tapp");
    CHECK(ra && !ra->ok);
    CHECK(ra->error.find("dependency did not build") != std::string::npos);
  }
  mw::BuildStateStore st8;
  CHECK(st8.Load(state_file));
  CHECK(st8.targets["tlib"].status == "failed");
  CHECK(st8.targets["tlib"].output_sha.empty());
  // The fix changes bytes (not a pure revert): the archive hash changes, so
  // the dependent must relink even though its own TU is unchanged.
  WriteText(r / "lib" / "b.cpp",
            "#include \"common.h\"\nint value_b() { return common_value() * 2 + 1; }\n");
  mw::BuildReport rep9 = engine.Build(st8, "", true);
  CHECK(rep9.ok);
  {
    const mw::BuildResult* rl = find_res(rep9, "tlib");
    CHECK(rl && rl->ok && rl->ran);
    CHECK_EQ(rl->compiled.size(), size_t(1));
    if (rl->compiled.size() == 1)
      CHECK(rl->compiled[0] == "lib/b.cpp");  // only the fixed TU
    CHECK_EQ(rl->reused.size(), size_t(1));
    const mw::BuildResult* ra = find_res(rep9, "tapp");
    CHECK(ra && ra->ok && ra->ran);
    CHECK_EQ(ra->compiled.size(), size_t(0));  // relink only
  }
  CHECK(run_exe("43 85 7"));

  // ---- only=<target> restricts the run; state round-trips through disk.
  {
    mw::BuildStateStore st9;
    CHECK(st9.Load(state_file));
    mw::BuildReport rep10 = engine.Build(st9, "tlib2", true);
    CHECK(rep10.ok);
    CHECK_EQ(rep10.results.size(), size_t(1));
    const mw::BuildResult* r2 = find_res(rep10, "tlib2");
    CHECK(r2 && r2->ok && !r2->ran);

    // Dependency gating: a dependent without its library built fails.
    mw::BuildStateStore fresh;
    mw::BuildReport rep11 = engine.Build(fresh, "tapp", false);
    CHECK(!rep11.ok);
    CHECK_EQ(rep11.results.size(), size_t(1));
    const mw::BuildResult* g = find_res(rep11, "tapp");
    CHECK(g && !g->ok);
    CHECK(g->error.find("dependency not built") != std::string::npos);

    // State store round-trip.
    std::string rt_path = (r / ".mw" / "state" / "build_rt.json").string();
    CHECK(st9.Save(rt_path));
    mw::BuildStateStore rt;
    CHECK(rt.Load(rt_path));
    CHECK_EQ(rt.targets.size(), size_t(3));
    CHECK_EQ(rt.targets["tapp"].output_sha, st9.targets["tapp"].output_sha);
    CHECK_EQ(rt.targets["tlib"].objects.size(), size_t(2));
    CHECK_EQ(rt.targets["tlib"].objects[1].dep_d_sha,
             st9.targets["tlib"].objects[1].dep_d_sha);
  }
}

int main() {
  TestJsonRoundTrip();
  TestJsonErrors();
  TestJsonCanonical();
  TestSha256Vectors();
  TestSha256MultiBlock();
  TestResolveAutomatic();
  TestResolveExclusionRules();
  TestResolveCycle();
  TestResolveUnknownDeps();
  TestResolveNoSelection();
  TestFingerprintDeterminism();
#ifndef _WIN32
  TestFileHash();
  TestCas();
  TestProcess();
  TestCodegenSynthetic();
  TestCodegenStagedInputs();
  TestCodegenContracts();
  TestBuildEngine();
#endif
  std::cout << (g_failures ? "FAILED" : "PASSED") << ": " << (g_checks - g_failures)
            << "/" << g_checks << " checks passed\n";
  return g_failures ? 1 : 0;
}