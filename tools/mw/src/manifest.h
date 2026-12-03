// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// MW manifest model: project manifests (mw.json) and the module registry.

#ifndef MW_SRC_MANIFEST_H_
#define MW_SRC_MANIFEST_H_

#include <map>
#include <string>
#include <vector>

#include "json.h"

namespace mw {

struct ModuleDef {
  std::string id;
  std::string path;                  // repo-relative source root (informational)
  std::vector<std::string> provides; // feature ids this module provides
  std::vector<std::string> deps;     // required module ids
  bool optional = false;             // may be excluded by Precision Build
  std::string notes;

  // Parses one registry entry. err is set on invalid input.
  static ModuleDef FromJson(const Json& j, std::string* err);
};

struct ProjectManifest {
  std::string name;
  std::string version = "0";
  // automatic | custom | advanced  (Precision Build modes)
  std::string mode = "automatic";
  std::vector<std::string> features;  // requested feature ids
  std::vector<std::string> modules;   // explicit module ids (custom/advanced)
  std::vector<std::string> exclude;   // explicitly excluded module ids
  std::string app_root = ".";         // app source root (informational)

  static ProjectManifest FromJson(const Json& j, std::string* err);
  // Loads and parses a manifest file. Returns false and sets *err on failure.
  static bool LoadFile(const std::string& path, ProjectManifest* out,
                       std::string* err);
};

struct Registry {
  std::map<std::string, ModuleDef> modules;  // keyed by id
  std::string source_path;                   // informational

  static bool LoadFile(const std::string& path, Registry* out,
                       std::string* err);
};

// Helpers ---------------------------------------------------------------
std::vector<std::string> JsonArrayToStrings(const std::vector<Json>& arr);

}  // namespace mw

#endif  // MW_SRC_MANIFEST_H_