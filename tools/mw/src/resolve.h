// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// MW Precision Build resolver: selects modules for an app, resolves the
// dependency closure, enforces exclusion safety rules, and produces a
// deterministic build order (topological).

#ifndef MW_SRC_RESOLVE_H_
#define MW_SRC_RESOLVE_H_

#include <map>
#include <string>
#include <vector>

#include "json.h"
#include "manifest.h"

namespace mw {

struct PlanEntry {
  std::string id;
  std::string reason;  // why included/excluded (required by the spec)
};

struct Plan {
  std::vector<PlanEntry> included;  // sorted by id
  std::vector<PlanEntry> excluded;  // sorted by id
  std::vector<std::string> order;   // deterministic topological build order
  std::map<std::string, std::string> feature_provider;  // feature -> module id
  std::vector<std::string> errors;

  bool ok() const { return errors.empty(); }
  Json ToJson() const;  // canonical, deterministic structure
};

// Resolves the project against the registry. Never mutates inputs.
Plan ResolveProject(const ProjectManifest& pm, const Registry& registry);

}  // namespace mw

#endif  // MW_SRC_RESOLVE_H_