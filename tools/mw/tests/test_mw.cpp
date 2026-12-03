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
}

}  // namespace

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
  std::cout << (g_failures ? "FAILED" : "PASSED") << ": " << (g_checks - g_failures)
            << "/" << g_checks << " checks passed\n";
  return g_failures ? 1 : 0;
}