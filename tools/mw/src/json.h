// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// Minimal strict-JSON (RFC 8259) parser/serializer for MW manifests.
// No external dependencies. Objects keep keys sorted (std::map) which makes
// Dump() canonical for hashing.

#ifndef MW_SRC_JSON_H_
#define MW_SRC_JSON_H_

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace mw {

class Json {
 public:
  enum class Type { kNull, kBool, kNumber, kString, kArray, kObject };

  Json();  // null
  static Json Bool(bool v);
  static Json Number(double v, std::string raw);
  static Json String(std::string v);
  static Json Array(std::vector<Json> v);
  static Json Object(std::map<std::string, Json> v);

  Type type() const { return type_; }
  bool is_null() const { return type_ == Type::kNull; }
  bool is_bool() const { return type_ == Type::kBool; }
  bool is_number() const { return type_ == Type::kNumber; }
  bool is_string() const { return type_ == Type::kString; }
  bool is_array() const { return type_ == Type::kArray; }
  bool is_object() const { return type_ == Type::kObject; }

  bool bool_value() const;
  double number_value() const;
  const std::string& raw_number() const { return raw_; }
  const std::string& string_value() const { return str_; }
  const std::vector<Json>& array_value() const { return arr_; }
  const std::map<std::string, Json>& object_value() const { return obj_; }

  // Object accessors with defaults.
  bool has(const std::string& key) const;
  const Json& at(const std::string& key) const;  // precondition: has(key)
  std::string get_string(const std::string& key,
                         const std::string& def = "") const;
  bool get_bool(const std::string& key, bool def = false) const;
  std::vector<Json> get_array(const std::string& key) const;

  // Parses strict JSON. On failure returns a null Json and sets *err.
  static Json Parse(const std::string& text, std::string* err);

  // Serializes. indent < 0 => compact. Keys are emitted in sorted order
  // (canonical form for fingerprints).
  std::string Dump(int indent = -1) const;

 private:
  Json(Type t) : type_(t) {}
  void DumpTo(std::string* out, int indent, int depth) const;

  Type type_ = Type::kNull;
  bool bool_ = false;
  double num_ = 0.0;
  std::string raw_;
  std::string str_;
  std::vector<Json> arr_;
  std::map<std::string, Json> obj_;
};

// Canonical form: compact dump with sorted keys (deterministic hashing).
std::string CanonicalJson(const Json& v);

}  // namespace mw

#endif  // MW_SRC_JSON_H_