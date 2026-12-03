// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "resolve.h"

#include <algorithm>
#include <functional>
#include <queue>
#include <set>

namespace mw {
namespace {

void AddError(Plan* plan, std::string msg) { plan->errors.push_back(msg); }

// Deterministic Kahn topological sort over |included| using only included
// deps. Ties broken by module id for reproducibility.
bool TopoOrder(const std::set<std::string>& included,
               const Registry& registry, std::vector<std::string>* order,
               std::vector<std::string>* errors) {
  std::map<std::string, std::vector<std::string>> deps;   // id -> pending deps
  std::map<std::string, std::vector<std::string>> rdeps;  // id -> dependents
  std::map<std::string, int> pending;
  std::vector<std::string> sorted_ids(included.begin(), included.end());
  for (const auto& id : sorted_ids) {
    const ModuleDef& m = registry.modules.at(id);
    for (const auto& d : m.deps) {
      if (!included.count(d)) continue;  // dep excluded upstream is an error
      deps[id].push_back(d);
      rdeps[d].push_back(id);
      pending[id]++;
    }
  }
  std::priority_queue<std::string, std::vector<std::string>,
                      std::greater<std::string>> ready;
  for (const auto& id : sorted_ids)
    if (pending[id] == 0) ready.push(id);
  while (!ready.empty()) {
    std::string id = ready.top();
    ready.pop();
    order->push_back(id);
    for (const auto& dependent : rdeps[id]) {
      if (--pending[dependent] == 0) ready.push(dependent);
    }
  }
  if (order->size() != included.size()) {
    std::string stuck;
    for (const auto& id : sorted_ids)
      if (pending[id] > 0) stuck += (stuck.empty() ? "" : ", ") + id;
    errors->push_back("dependency cycle among modules: " + stuck);
    return false;
  }
  return true;
}

}  // namespace

Json Plan::ToJson() const {
  auto entries = [](const std::vector<PlanEntry>& v) {
    std::vector<Json> arr;
    for (const auto& e : v) {
      std::map<std::string, Json> m;
      m["id"] = Json::String(e.id);
      m["reason"] = Json::String(e.reason);
      arr.push_back(Json::Object(m));
    }
    return Json::Array(arr);
  };
  std::map<std::string, Json> features;
  for (const auto& [f, mod] : feature_provider)
    features[f] = Json::String(mod);
  std::vector<Json> order_arr;
  for (const auto& id : order) order_arr.push_back(Json::String(id));
  std::vector<Json> errors_arr;
  for (const auto& e : errors) errors_arr.push_back(Json::String(e));

  std::map<std::string, Json> root;
  root["included"] = entries(included);
  root["excluded"] = entries(excluded);
  root["feature_provider"] = Json::Object(features);
  root["order"] = Json::Array(order_arr);
  root["errors"] = Json::Array(errors_arr);
  root["ok"] = Json::Bool(ok());
  return Json::Object(root);
}

Plan ResolveProject(const ProjectManifest& pm, const Registry& registry) {
  Plan plan;

  // --- 1. Seeds ---------------------------------------------------------
  std::map<std::string, std::string> reason;  // id -> why included
  std::set<std::string> excluded_by_manifest(pm.exclude.begin(),
                                             pm.exclude.end());
  bool use_explicit = !pm.modules.empty() &&
                      (pm.mode == "custom" || pm.mode == "advanced");
  if (use_explicit) {
    for (const auto& id : pm.modules) reason[id] = "explicitly requested in manifest";
  }
  for (const auto& feat : pm.features) {
    for (const auto& [id, m] : registry.modules) {
      if (std::find(m.provides.begin(), m.provides.end(), feat) !=
          m.provides.end()) {
        auto r = reason.emplace(id, "provides requested feature \"" + feat + "\"");
        if (!r.second) r.first->second += " (also provides \"" + feat + "\")";
      }
    }
  }
  if (reason.empty()) {
    if (!pm.modules.empty() && pm.mode == "automatic")
      AddError(&plan, "mode=automatic ignores the explicit \"modules\" list; "
                      "use mode=custom (or request features instead)");
    else
      AddError(&plan, "no modules selected: manifest requests no features and "
                      "lists no modules (use mode=custom with \"modules\", or "
                      "request features)");
    return plan;
  }
  for (const auto& [id, _] : reason) {
    if (!registry.modules.count(id))
      AddError(&plan, "unknown module \"" + id + "\" in manifest selection");
  }
  if (!plan.errors.empty()) return plan;

  // --- 2. Transitive dependency closure ---------------------------------
  // BFS from seeds; deps are mandatory.
  std::queue<std::string> work;
  for (const auto& [id, _] : reason) work.push(id);
  while (!work.empty()) {
    std::string id = work.front();
    work.pop();
    const ModuleDef& m = registry.modules.at(id);
    for (const auto& d : m.deps) {
      if (!registry.modules.count(d)) {
        AddError(&plan, "module \"" + id + "\" depends on unknown module \"" +
                            d + "\"");
        continue;
      }
      if (!reason.count(d)) {
        reason[d] = "dependency of \"" + id + "\"";
        work.push(d);
      }
    }
  }
  if (!plan.errors.empty()) return plan;

  // --- 3. Exclusion safety ----------------------------------------------
  // A module may only be excluded if it is optional and nothing included
  // depends on it.
  for (const auto& id : pm.exclude) {
    if (!registry.modules.count(id)) {
      AddError(&plan, "exclude lists unknown module \"" + id + "\"");
      continue;
    }
    if (!reason.count(id)) continue;  // not selected anyway
    if (!registry.modules.at(id).optional) {
      AddError(&plan, "cannot exclude mandatory module \"" + id + "\"");
      continue;
    }
    std::vector<std::string> dependents;
    for (const auto& [other, _] : reason) {
      if (other == id) continue;
      const ModuleDef& m = registry.modules.at(other);
      if (std::find(m.deps.begin(), m.deps.end(), id) != m.deps.end())
        dependents.push_back(other);
    }
    if (!dependents.empty()) {
      std::sort(dependents.begin(), dependents.end());
      std::string list;
      for (const auto& d : dependents) list += (list.empty() ? "" : ", ") + d;
      AddError(&plan, "cannot exclude optional module \"" + id +
                          "\": required by " + list);
      continue;
    }
    reason.erase(id);
    excluded_by_manifest.erase(id);  // consumed
  }
  if (!plan.errors.empty()) return plan;

  // --- 4. Feature resolution ---------------------------------------------
  for (const auto& feat : pm.features) {
    bool found = false;
    for (const auto& [id, _] : reason) {
      const ModuleDef& m = registry.modules.at(id);
      if (std::find(m.provides.begin(), m.provides.end(), feat) !=
          m.provides.end()) {
        plan.feature_provider[feat] = id;
        found = true;
        break;
      }
    }
    if (!found)
      AddError(&plan, "requested feature \"" + feat +
                          "\" is not provided by any selected module");
  }
  if (!plan.errors.empty()) return plan;

  // --- 5. Output ----------------------------------------------------------
  for (const auto& [id, r] : reason) plan.included.push_back({id, r});
  std::sort(plan.included.begin(), plan.included.end(),
            [](const PlanEntry& a, const PlanEntry& b) { return a.id < b.id; });
  for (const auto& [id, m] : registry.modules) {
    if (reason.count(id)) continue;
    std::string why = excluded_by_manifest.count(id)
                          ? "excluded by manifest (optional, not required)"
                          : "not selected: app does not require its features";
    if (m.optional) why += " [optional]";
    plan.excluded.push_back({id, why});
  }
  std::sort(plan.excluded.begin(), plan.excluded.end(),
            [](const PlanEntry& a, const PlanEntry& b) { return a.id < b.id; });

  std::set<std::string> included_ids;
  for (const auto& e : plan.included) included_ids.insert(e.id);
  TopoOrder(included_ids, registry, &plan.order, &plan.errors);
  return plan;
}

}  // namespace mw