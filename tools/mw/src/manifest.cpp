// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "manifest.h"

#include <fstream>
#include <sstream>

namespace mw {

std::vector<std::string> JsonArrayToStrings(const std::vector<Json>& arr) {
  std::vector<std::string> out;
  out.reserve(arr.size());
  for (const Json& v : arr)
    if (v.is_string()) out.push_back(v.string_value());
  return out;
}

ModuleDef ModuleDef::FromJson(const Json& j, std::string* err) {
  ModuleDef m;
  if (!j.is_object()) {
    *err = "module entry is not an object";
    return m;
  }
  m.id = j.get_string("id");
  if (m.id.empty()) {
    *err = "module entry missing \"id\"";
    return m;
  }
  m.path = j.get_string("path");
  m.provides = JsonArrayToStrings(j.get_array("provides"));
  m.deps = JsonArrayToStrings(j.get_array("deps"));
  m.optional = j.get_bool("optional", false);
  m.notes = j.get_string("notes");
  return m;
}

ProjectManifest ProjectManifest::FromJson(const Json& j, std::string* err) {
  ProjectManifest pm;
  if (!j.is_object()) {
    *err = "manifest is not a JSON object";
    return pm;
  }
  pm.name = j.get_string("name");
  if (pm.name.empty()) {
    *err = "manifest missing \"name\"";
    return pm;
  }
  pm.version = j.get_string("version", "0");
  pm.mode = j.get_string("mode", "automatic");
  if (pm.mode != "automatic" && pm.mode != "custom" && pm.mode != "advanced") {
    *err = "invalid mode \"" + pm.mode + "\" (automatic|custom|advanced)";
    return pm;
  }
  pm.features = JsonArrayToStrings(j.get_array("features"));
  pm.modules = JsonArrayToStrings(j.get_array("modules"));
  pm.exclude = JsonArrayToStrings(j.get_array("exclude"));
  pm.app_root = j.get_string("app_root", ".");
  return pm;
}

bool ProjectManifest::LoadFile(const std::string& path, ProjectManifest* out,
                               std::string* err) {
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    *err = "cannot open manifest: " + path;
    return false;
  }
  std::stringstream ss;
  ss << f.rdbuf();
  std::string parse_err;
  Json j = Json::Parse(ss.str(), &parse_err);
  if (!parse_err.empty()) {
    *err = path + ": " + parse_err;
    return false;
  }
  *out = FromJson(j, err);
  return err->empty();
}

bool Registry::LoadFile(const std::string& path, Registry* out,
                        std::string* err) {
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    *err = "cannot open registry: " + path;
    return false;
  }
  std::stringstream ss;
  ss << f.rdbuf();
  std::string parse_err;
  Json j = Json::Parse(ss.str(), &parse_err);
  if (!parse_err.empty()) {
    *err = path + ": " + parse_err;
    return false;
  }
  if (!j.is_object() || !j.has("modules")) {
    *err = path + ": registry must be an object with a \"modules\" array";
    return false;
  }
  out->source_path = path;
  for (const Json& entry : j.get_array("modules")) {
    ModuleDef m = ModuleDef::FromJson(entry, err);
    if (!err->empty()) {
      *err = path + ": " + *err;
      return false;
    }
    if (out->modules.count(m.id)) {
      *err = path + ": duplicate module id \"" + m.id + "\"";
      return false;
    }
    out->modules[m.id] = m;
  }
  return true;
}

}  // namespace mw