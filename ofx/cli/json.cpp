#include "json.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace mrcli {
namespace {

struct Parser {
  const std::string& t;
  size_t i = 0;
  std::string error;

  bool fail(const std::string& what) {
    if (error.empty()) error = what + " at byte " + std::to_string(i);
    return false;
  }
  void space() {
    while (i < t.size() && std::strchr(" \t\r\n", t[i]) && t[i]) ++i;
  }
  bool word(const char* w) {
    const size_t n = std::strlen(w);
    if (t.compare(i, n, w) != 0) return fail("unexpected text");
    i += n;
    return true;
  }
  bool str(std::string* out) {
    ++i;  // the opening quote
    while (i < t.size() && t[i] != '"') {
      if ((unsigned char)t[i] < 0x20) return fail("control character in a string");
      if (t[i] != '\\') {
        *out += t[i++];
        continue;
      }
      if (++i >= t.size()) break;
      const char c = t[i++];
      const char* const from = "\"\\/bfnrt";
      const char* const to = "\"\\/\b\f\n\r\t";
      if (c == 'u') {  // \uXXXX as UTF-8; surrogate pairs are not joined (no parameter name needs them)
        unsigned u = 0;
        if (i + 4 > t.size() || std::sscanf(t.substr(i, 4).c_str(), "%4x", &u) != 1) return fail("bad \\u escape");
        i += 4;
        if (u < 0x80) {
          *out += char(u);
        } else if (u < 0x800) {
          *out += char(0xC0 | u >> 6);
          *out += char(0x80 | (u & 63));
        } else {
          *out += char(0xE0 | u >> 12);
          *out += char(0x80 | (u >> 6 & 63));
          *out += char(0x80 | (u & 63));
        }
      } else if (const char* p = c ? std::strchr(from, c) : nullptr) {
        *out += to[p - from];
      } else {
        return fail("bad escape");
      }
    }
    if (i >= t.size()) return fail("unterminated string");
    ++i;
    return true;
  }
  bool value(Json* out, int depth) {
    space();
    if (depth > 32) return fail("nested too deeply");
    if (i >= t.size()) return fail("unexpected end");
    const char c = t[i];
    if (c == '"') {
      out->type = Json::String;
      return str(&out->string);
    }
    if (c == '{' || c == '[') {
      const bool object = c == '{';
      const char close = object ? '}' : ']';
      out->type = object ? Json::Object : Json::Array;
      ++i;
      space();
      if (i < t.size() && t[i] == close) return ++i, true;
      for (;;) {
        Json item;
        std::string key;
        if (object) {
          space();
          if (i >= t.size() || t[i] != '"') return fail("expected a name in quotes");
          if (!str(&key)) return false;
          space();
          if (i >= t.size() || t[i] != ':') return fail("expected ':'");
          ++i;
        }
        if (!value(&item, depth + 1)) return false;
        if (object)
          out->members.emplace_back(key, item);
        else
          out->items.push_back(item);
        space();
        if (i < t.size() && t[i] == ',') {
          ++i;
          continue;
        }
        if (i < t.size() && t[i] == close) return ++i, true;
        return fail(std::string("expected ',' or '") + close + "'");
      }
    }
    if (c == 't') return out->type = Json::Bool, out->boolean = true, word("true");
    if (c == 'f') return out->type = Json::Bool, word("false");
    if (c == 'n') return word("null");
    if (c != '-' && !std::isdigit((unsigned char)c)) return fail("unexpected character");
    const char* begin = t.c_str() + i;
    char* end = nullptr;
    out->type = Json::Number;
    out->number = std::strtod(begin, &end);
    i += size_t(end - begin);
    return std::isfinite(out->number) || fail("number out of range");
  }
};

}  // namespace

const Json* Json::find(const std::string& key) const {
  for (const auto& m : members)
    if (m.first == key) return &m.second;
  return nullptr;
}

bool parseJson(const std::string& text, Json* out, std::string* error) {
  Parser p{text, 0, ""};
  bool ok = p.value(out, 0);
  p.space();
  if (ok && p.i != text.size()) ok = p.fail("text after the end");
  *error = p.error;
  return ok;
}

std::string quoted(const std::string& s) {
  std::string out = "\"";
  for (char c : s) {
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if ((unsigned char)c < 0x20) {
      char b[8];
      std::snprintf(b, sizeof b, "\\u%04x", c);
      out += b;
    } else {
      out += c;
    }
  }
  return out + "\"";
}

std::string number(double v) {
  if (!std::isfinite(v)) return "null";
  std::string shortest;
  for (int digits = 1; digits <= 17; ++digits) {
    char b[40];
    std::snprintf(b, sizeof b, "%.*g", digits, v);
    if (std::strtod(b, nullptr) != v) continue;
    if (!std::strchr(b, 'e')) return b;  // 10, not 1e+01
    if (shortest.empty()) shortest = b;
  }
  return shortest;
}

}  // namespace mrcli
