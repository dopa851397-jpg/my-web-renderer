// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "fingerprint.h"

#include "sha256.h"

namespace mw {

Fingerprint ComputeFingerprint(const ProjectManifest& pm,
                               const Registry& registry, const Plan& plan,
                               const std::string& manifest_bytes,
                               const std::string& registry_bytes,
                               const std::string& codegen_outputs_hash) {
  const std::string manifest_hash = Sha256Hex(manifest_bytes);
  const std::string registry_hash = Sha256Hex(registry_bytes);
  const std::string plan_canonical = CanonicalJson(plan.ToJson());

  const bool has_codegen = !codegen_outputs_hash.empty();
  const std::string schema = has_codegen ? "mw-fingerprint-v2"
                                         : "mw-fingerprint-v1";

  // Payload is assembled from canonical parts only => deterministic.
  std::string payload;
  payload += schema + "\n";
  payload += "project=" + pm.name + "@" + pm.version + "\n";
  payload += "mode=" + pm.mode + "\n";
  payload += "manifest_sha256=" + manifest_hash + "\n";
  payload += "registry_sha256=" + registry_hash + "\n";
  payload += "registry_modules=" + std::to_string(registry.modules.size()) + "\n";
  payload += "plan=" + plan_canonical + "\n";
  if (has_codegen)
    payload += "codegen_outputs_sha256=" + codegen_outputs_hash + "\n";

  Fingerprint fp;
  fp.hash = Sha256Hex(payload);

  std::vector<Json> included;
  for (const auto& e : plan.included) {
    std::map<std::string, Json> m;
    m["id"] = Json::String(e.id);
    m["reason"] = Json::String(e.reason);
    included.push_back(Json::Object(m));
  }
  std::vector<Json> excluded;
  for (const auto& e : plan.excluded) {
    std::map<std::string, Json> m;
    m["id"] = Json::String(e.id);
    m["reason"] = Json::String(e.reason);
    excluded.push_back(Json::Object(m));
  }
  std::map<std::string, Json> providers;
  for (const auto& [f, id] : plan.feature_provider)
    providers[f] = Json::String(id);
  std::vector<Json> order;
  for (const auto& id : plan.order) order.push_back(Json::String(id));

  std::map<std::string, Json> project;
  project["name"] = Json::String(pm.name);
  project["version"] = Json::String(pm.version);
  project["mode"] = Json::String(pm.mode);

  std::map<std::string, Json> inputs;
  inputs["manifest_sha256"] = Json::String(manifest_hash);
  inputs["registry_sha256"] = Json::String(registry_hash);
  inputs["registry_path"] = Json::String(registry.source_path);
  if (has_codegen)
    inputs["codegen_outputs_sha256"] = Json::String(codegen_outputs_hash);

  std::map<std::string, Json> stats;
  stats["included_modules"] = Json::Number(static_cast<double>(plan.included.size()),
                                           std::to_string(plan.included.size()));
  stats["excluded_modules"] = Json::Number(static_cast<double>(plan.excluded.size()),
                                           std::to_string(plan.excluded.size()));

  std::map<std::string, Json> root;
  root["fingerprint_schema"] = Json::String(schema);
  root["fingerprint_sha256"] = Json::String(fp.hash);
  root["project"] = Json::Object(project);
  root["inputs"] = Json::Object(inputs);
  root["stats"] = Json::Object(stats);
  root["included"] = Json::Array(included);
  root["excluded"] = Json::Array(excluded);
  root["feature_provider"] = Json::Object(providers);
  root["order"] = Json::Array(order);
  root["ok"] = Json::Bool(plan.ok());
  fp.json = Json::Object(root);
  return fp;
}

}  // namespace mw