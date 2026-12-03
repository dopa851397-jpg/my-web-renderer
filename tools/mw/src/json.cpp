// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace mw {
namespace {

struct Parser {
  const std::string& s;
  size_t i = 0;
  std::string* err;

  Parser(const std::string& text, std::string* e) : s(text), err(e) {}

  void Fail(const std::string& msg) {
    if (err && err->empty()) {
      std::ostringstream os;
      os << "json parse error at offset " << i << ": " << msg;
      *err = os.str();
    }
  }

  void SkipWs() {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' ||
                            s[i] == '\r'))
      ++i;
  }

  bool Consume(char c) {
    SkipWs();
    if (i < s.size() && s[i] == c) {
      ++i;
      return true;
    }
    return false;
  }

  bool Literal(const char* lit) {
    size_t n = std::char_traits<char>::length(lit);
    if (s.compare(i, n, lit) == 0) {
      i += n;
      return true;
    }
    return false;
  }

  bool ParseString(std::string* out) {
    if (!Consume('"')) return false;
    out->clear();
    while (i < s.size()) {
      char c = s[i++];
      if (c == '"') return true;
      if (c == '\\') {
        if (i >= s.size()) break;
        char e = s[i++];
        switch (e) {
          case '"': out->push_back('"'); break;
          case '\\': out->push_back('\\'); break;
          case '/': out->push_back('/'); break;
          case 'b': out->push_back('\b'); break;
          case 'f': out->push_back('\f'); break;
          case 'n': out->push_back('\n'); break;
          case 'r': out->push_back('\r'); break;
          case 't': out->push_back('\t'); break;
          case 'u': {
            if (i + 4 > s.size()) { Fail("bad \\u escape"); return false; }
            std::string hex = s.substr(i, 4);
            i += 4;
            unsigned long cp = std::strtoul(hex.c_str(), nullptr, 16);
            // Encode as UTF-8 (BMP only; surrogates passed through as-is —
            // MW manifests are ASCII/UTF-8 without surrogate pairs).
            if (cp < 0x80) {
              out->push_back(static_cast<char>(cp));
            } else if (cp < 0x800) {
              out->push_back(static_cast<char>(0xC0 | (cp >> 6)));
              out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            } else {
              out->push_back(static_cast<char>(0xE0 | (cp >> 12)));
              out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
              out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            }
            break;
          }
          default: Fail("bad escape"); return false;
        }
      } else {
        out->push_back(c);
      }
    }
    Fail("unterminated string");
    return false;
  }

  bool ParseNumber(Json* out) {
    size_t start = i;
    if (i < s.size() && (s[i] == '-' || s[i] == '+')) ++i;
    while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) ++i;
    if (i < s.size() && s[i] == '.') {
      ++i;
      while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) ++i;
    }
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
      ++i;
      if (i < s.size() && (s[i] == '-' || s[i] == '+')) ++i;
      while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) ++i;
    }
    if (start == i) { Fail("invalid number"); return false; }
    std::string raw = s.substr(start, i - start);
    *out = Json::Number(std::strtod(raw.c_str(), nullptr), raw);
    return true;
  }

  bool ParseArray(Json* out) {
    if (!Consume('[')) return false;
    std::vector<Json> items;
    SkipWs();
    if (Consume(']')) { *out = Json::Array(items); return true; }
    while (true) {
      Json item;
      if (!ParseValue(&item)) return false;
      items.push_back(item);
      SkipWs();
      if (Consume(',')) continue;
      if (Consume(']')) break;
      Fail("expected ',' or ']'");
      return false;
    }
    *out = Json::Array(items);
    return true;
  }

  bool ParseObject(Json* out) {
    if (!Consume('{')) return false;
    std::map<std::string, Json> members;
    SkipWs();
    if (Consume('}')) { *out = Json::Object(members); return true; }
    while (true) {
      SkipWs();
      std::string key;
      if (!ParseString(&key)) { Fail("expected object key"); return false; }
      if (!Consume(':')) { Fail("expected ':'"); return false; }
      Json value;
      if (!ParseValue(&value)) return false;
      members[key] = value;
      SkipWs();
      if (Consume(',')) continue;
      if (Consume('}')) break;
      Fail("expected ',' or '}'");
      return false;
    }
    *out = Json::Object(members);
    return true;
  }

  bool ParseValue(Json* out) {
    SkipWs();
    if (i >= s.size()) { Fail("unexpected end"); return false; }
    char c = s[i];
    if (c == '{') return ParseObject(out);
    if (c == '[') return ParseArray(out);
    if (c == '"') {
      std::string str;
      if (!ParseString(&str)) return false;
      *out = Json::String(str);
      return true;
    }
    if (c == 't' && Literal("true")) { *out = Json::Bool(true); return true; }
    if (c == 'f' && Literal("false")) { *out = Json::Bool(false); return true; }
    if (c == 'n' && Literal("null")) { *out = Json(); return true; }
    if (c == '-' || c == '+' || std::isdigit(static_cast<unsigned char>(c)))
      return ParseNumber(out);
    Fail("unexpected character");
    return false;
  }
};

void EscapeString(const std::string& in, std::string* out) {
  out->push_back('"');
  for (char c : in) {
    switch (c) {
      case '"': out->append("\\\""); break;
      case '\\': out->append("\\\\"); break;
      case '\b': out->append("\\b"); break;
      case '\f': out->append("\\f"); break;
      case '\n': out->append("\\n"); break;
      case '\r': out->append("\\r"); break;
      case '\t': out->append("\\t"); break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", c);
          out->append(buf);
        } else {
          out->push_back(c);
        }
    }
  }
  out->push_back('"');
}

void Indent(std::string* out, int indent, int depth) {
  if (indent < 0) return;
  out->push_back('\n');
  out->append(static_cast<size_t>(indent * depth), ' ');
}

}  // namespace

Json::Json() : type_(Type::kNull) {}
Json Json::Bool(bool v) { Json j(Type::kBool); j.bool_ = v; return j; }
Json Json::Number(double v, std::string raw) {
  Json j(Type::kNumber);
  j.num_ = v;
  j.raw_ = std::move(raw);
  return j;
}
Json Json::String(std::string v) {
  Json j(Type::kString);
  j.str_ = std::move(v);
  return j;
}
Json Json::Array(std::vector<Json> v) {
  Json j(Type::kArray);
  j.arr_ = std::move(v);
  return j;
}
Json Json::Object(std::map<std::string, Json> v) {
  Json j(Type::kObject);
  j.obj_ = std::move(v);
  return j;
}

bool Json::bool_value() const { return bool_; }
double Json::number_value() const { return num_; }

bool Json::has(const std::string& key) const {
  return type_ == Type::kObject && obj_.count(key) != 0;
}
const Json& Json::at(const std::string& key) const {
  static const Json kNullJson;
  auto it = obj_.find(key);
  return it == obj_.end() ? kNullJson : it->second;
}
std::string Json::get_string(const std::string& key,
                             const std::string& def) const {
  const Json& v = at(key);
  return v.is_string() ? v.string_value() : def;
}
bool Json::get_bool(const std::string& key, bool def) const {
  const Json& v = at(key);
  return v.is_bool() ? v.bool_value() : def;
}
std::vector<Json> Json::get_array(const std::string& key) const {
  const Json& v = at(key);
  return v.is_array() ? v.array_value() : std::vector<Json>{};
}

Json Json::Parse(const std::string& text, std::string* err) {
  Parser p(text, err);
  Json out;
  if (!p.ParseValue(&out)) return Json();
  p.SkipWs();
  if (p.i != text.size()) {
    p.Fail("trailing characters");
    return Json();
  }
  return out;
}

void Json::DumpTo(std::string* out, int indent, int depth) const {
  switch (type_) {
    case Type::kNull: out->append("null"); break;
    case Type::kBool: out->append(bool_ ? "true" : "false"); break;
    case Type::kNumber: out->append(raw_.empty() ? std::to_string(num_) : raw_); break;
    case Type::kString: EscapeString(str_, out); break;
    case Type::kArray: {
      if (arr_.empty()) { out->append("[]"); break; }
      out->push_back('[');
      bool first = true;
      for (const Json& v : arr_) {
        if (!first) out->push_back(',');
        first = false;
        Indent(out, indent, depth + 1);
        v.DumpTo(out, indent, depth + 1);
      }
      Indent(out, indent, depth);
      out->push_back(']');
      break;
    }
    case Type::kObject: {
      if (obj_.empty()) { out->append("{}"); break; }
      out->push_back('{');
      bool first = true;
      for (const auto& [k, v] : obj_) {
        if (!first) out->push_back(',');
        first = false;
        Indent(out, indent, depth + 1);
        EscapeString(k, out);
        out->push_back(':');
        if (indent >= 0) out->push_back(' ');
        v.DumpTo(out, indent, depth + 1);
      }
      Indent(out, indent, depth);
      out->push_back('}');
      break;
    }
  }
}

std::string Json::Dump(int indent) const {
  std::string out;
  DumpTo(&out, indent, 0);
  return out;
}

std::string CanonicalJson(const Json& v) { return v.Dump(-1); }

}  // namespace mw