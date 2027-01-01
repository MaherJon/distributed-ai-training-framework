#include "json.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace mahe {

namespace {
const Json& null_json() {
  static const Json kNull;
  return kNull;
}
}  // namespace

Json Json::boolean(bool v) {
  Json j;
  j.type = Type::Bool;
  j.b = v;
  return j;
}

Json Json::number(double v) {
  Json j;
  j.type = Type::Number;
  j.num = v;
  return j;
}

Json Json::integer(long long v) {
  return number(static_cast<double>(v));
}

Json Json::string(std::string v) {
  Json j;
  j.type = Type::String;
  j.str = std::move(v);
  return j;
}

Json Json::array() {
  Json j;
  j.type = Type::Array;
  return j;
}

Json Json::object() {
  Json j;
  j.type = Type::Object;
  return j;
}

bool Json::has(const std::string& key) const {
  if (type != Type::Object) return false;
  for (const auto& kv : obj)
    if (kv.first == key) return true;
  return false;
}

const Json& Json::get(const std::string& key) const {
  if (type != Type::Object) return null_json();
  for (const auto& kv : obj)
    if (kv.first == key) return kv.second;
  return null_json();
}

Json& Json::set(const std::string& key, Json value) {
  if (type != Type::Object) {
    type = Type::Object;
    obj.clear();
  }
  for (auto& kv : obj) {
    if (kv.first == key) {
      kv.second = std::move(value);
      return kv.second;
    }
  }
  obj.emplace_back(key, std::move(value));
  return obj.back().second;
}

void Json::push(Json value) {
  if (type != Type::Array) {
    type = Type::Array;
    arr.clear();
  }
  arr.push_back(std::move(value));
}

std::string Json::as_string(const std::string& def) const {
  if (type == Type::String) return str;
  if (type == Type::Number) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.15g", num);
    return buf;
  }
  if (type == Type::Bool) return b ? "true" : "false";
  return def;
}

double Json::as_double(double def) const {
  if (type == Type::Number) return num;
  if (type == Type::String) {
    char* end = nullptr;
    double v = std::strtod(str.c_str(), &end);
    if (end && end != str.c_str()) return v;
  }
  if (type == Type::Bool) return b ? 1.0 : 0.0;
  return def;
}

long long Json::as_int(long long def) const {
  if (type == Type::Number) return static_cast<long long>(num);
  if (type == Type::String) {
    char* end = nullptr;
    long long v = std::strtoll(str.c_str(), &end, 10);
    if (end && end != str.c_str()) return v;
  }
  if (type == Type::Bool) return b ? 1 : 0;
  return def;
}

bool Json::as_bool(bool def) const {
  if (type == Type::Bool) return b;
  if (type == Type::Number) return num != 0.0;
  if (type == Type::String) return !str.empty() && str != "false" && str != "0";
  return def;
}

// ---------------------------------------------------------------------------
// 序列化
// ---------------------------------------------------------------------------

static void dump_string(const std::string& s, std::string& out) {
  out.push_back('"');
  for (unsigned char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", c);
          out += buf;
        } else {
          out.push_back(static_cast<char>(c));
        }
    }
  }
  out.push_back('"');
}

static void dump_number(double v, std::string& out) {
  if (!std::isfinite(v)) {
    out += "null";
    return;
  }
  if (v == static_cast<double>(static_cast<long long>(v)) &&
      std::fabs(v) < 1e15) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(v));
    out += buf;
    return;
  }
  char buf[64];
  for (int prec = 15; prec <= 17; ++prec) {
    std::snprintf(buf, sizeof(buf), "%.*g", prec, v);
    if (std::strtod(buf, nullptr) == v) break;
  }
  out += buf;
}

static void dump_value(const Json& j, int indent, int depth, std::string& out) {
  auto nl = [&](int d) {
    if (indent >= 0) {
      out.push_back('\n');
      out.append(static_cast<size_t>(indent * d), ' ');
    }
  };
  switch (j.type) {
    case Json::Type::Null:
      out += "null";
      break;
    case Json::Type::Bool:
      out += j.b ? "true" : "false";
      break;
    case Json::Type::Number:
      dump_number(j.num, out);
      break;
    case Json::Type::String:
      dump_string(j.str, out);
      break;
    case Json::Type::Array: {
      if (j.arr.empty()) {
        out += "[]";
        break;
      }
      out.push_back('[');
      for (size_t i = 0; i < j.arr.size(); ++i) {
        if (i) out.push_back(',');
        nl(depth + 1);
        dump_value(j.arr[i], indent, depth + 1, out);
      }
      nl(depth);
      out.push_back(']');
      break;
    }
    case Json::Type::Object: {
      if (j.obj.empty()) {
        out += "{}";
        break;
      }
      out.push_back('{');
      for (size_t i = 0; i < j.obj.size(); ++i) {
        if (i) out.push_back(',');
        nl(depth + 1);
        dump_string(j.obj[i].first, out);
        out.push_back(':');
        if (indent >= 0) out.push_back(' ');
        dump_value(j.obj[i].second, indent, depth + 1, out);
      }
      nl(depth);
      out.push_back('}');
      break;
    }
  }
}

std::string Json::dump(int indent) const {
  std::string out;
  dump_value(*this, indent, 0, out);
  return out;
}

// ---------------------------------------------------------------------------
// 解析
// ---------------------------------------------------------------------------

namespace {

struct Parser {
  const std::string& s;
  size_t pos = 0;
  std::string err;

  explicit Parser(const std::string& text) : s(text) {}

  void skip_ws() {
    while (pos < s.size() &&
           (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' || s[pos] == '\n'))
      ++pos;
  }

  bool fail(const char* msg) {
    if (err.empty()) err = msg;
    return false;
  }

  bool parse_value(Json& out, int depth) {
    if (depth > 128) return fail("nesting too deep");
    skip_ws();
    if (pos >= s.size()) return fail("unexpected end");
    char c = s[pos];
    if (c == '{') return parse_object(out, depth);
    if (c == '[') return parse_array(out, depth);
    if (c == '"') {
      out.type = Json::Type::String;
      return parse_string(out.str);
    }
    if (c == 't') {
      if (s.compare(pos, 4, "true") == 0) {
        pos += 4;
        out = Json::boolean(true);
        return true;
      }
      return fail("bad literal");
    }
    if (c == 'f') {
      if (s.compare(pos, 5, "false") == 0) {
        pos += 5;
        out = Json::boolean(false);
        return true;
      }
      return fail("bad literal");
    }
    if (c == 'n') {
      if (s.compare(pos, 4, "null") == 0) {
        pos += 4;
        out = Json();
        return true;
      }
      return fail("bad literal");
    }
    return parse_number(out);
  }

  bool parse_number(Json& out) {
    size_t start = pos;
    if (pos < s.size() && (s[pos] == '-' || s[pos] == '+')) ++pos;
    while (pos < s.size() &&
           ((s[pos] >= '0' && s[pos] <= '9') || s[pos] == '.' || s[pos] == 'e' ||
            s[pos] == 'E' || s[pos] == '+' || s[pos] == '-'))
      ++pos;
    if (pos == start) return fail("bad number");
    std::string tok = s.substr(start, pos - start);
    char* end = nullptr;
    double v = std::strtod(tok.c_str(), &end);
    if (!end || *end != '\0') return fail("bad number");
    out = Json::number(v);
    return true;
  }

  static void append_utf8(std::string& out, unsigned cp) {
    if (cp < 0x80) {
      out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
      out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
      out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
      out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
  }

  bool parse_hex4(unsigned& out) {
    if (pos + 4 > s.size()) return fail("bad unicode escape");
    out = 0;
    for (int i = 0; i < 4; ++i) {
      char c = s[pos++];
      out <<= 4;
      if (c >= '0' && c <= '9')
        out |= static_cast<unsigned>(c - '0');
      else if (c >= 'a' && c <= 'f')
        out |= static_cast<unsigned>(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F')
        out |= static_cast<unsigned>(c - 'A' + 10);
      else
        return fail("bad unicode escape");
    }
    return true;
  }

  bool parse_string(std::string& out) {
    if (pos >= s.size() || s[pos] != '"') return fail("expected string");
    ++pos;
    out.clear();
    while (pos < s.size()) {
      char c = s[pos++];
      if (c == '"') return true;
      if (c == '\\') {
        if (pos >= s.size()) return fail("bad escape");
        char e = s[pos++];
        switch (e) {
          case '"': out.push_back('"'); break;
          case '\\': out.push_back('\\'); break;
          case '/': out.push_back('/'); break;
          case 'b': out.push_back('\b'); break;
          case 'f': out.push_back('\f'); break;
          case 'n': out.push_back('\n'); break;
          case 'r': out.push_back('\r'); break;
          case 't': out.push_back('\t'); break;
          case 'u': {
            unsigned cp = 0;
            if (!parse_hex4(cp)) return false;
            if (cp >= 0xD800 && cp <= 0xDBFF && pos + 2 <= s.size() &&
                s[pos] == '\\' && s[pos + 1] == 'u') {
              pos += 2;
              unsigned lo = 0;
              if (!parse_hex4(lo)) return false;
              if (lo >= 0xDC00 && lo <= 0xDFFF)
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            }
            append_utf8(out, cp);
            break;
          }
          default:
            return fail("bad escape");
        }
      } else {
        out.push_back(c);
      }
    }
    return fail("unterminated string");
  }

  bool parse_array(Json& out, int depth) {
    out = Json::array();
    ++pos;  // [
    skip_ws();
    if (pos < s.size() && s[pos] == ']') {
      ++pos;
      return true;
    }
    for (;;) {
      Json item;
      if (!parse_value(item, depth + 1)) return false;
      out.arr.push_back(std::move(item));
      skip_ws();
      if (pos >= s.size()) return fail("unterminated array");
      if (s[pos] == ',') {
        ++pos;
        continue;
      }
      if (s[pos] == ']') {
        ++pos;
        return true;
      }
      return fail("expected , or ]");
    }
  }

  bool parse_object(Json& out, int depth) {
    out = Json::object();
    ++pos;  // {
    skip_ws();
    if (pos < s.size() && s[pos] == '}') {
      ++pos;
      return true;
    }
    for (;;) {
      skip_ws();
      std::string key;
      if (!parse_string(key)) return false;
      skip_ws();
      if (pos >= s.size() || s[pos] != ':') return fail("expected :");
      ++pos;
      Json val;
      if (!parse_value(val, depth + 1)) return false;
      out.obj.emplace_back(std::move(key), std::move(val));
      skip_ws();
      if (pos >= s.size()) return fail("unterminated object");
      if (s[pos] == ',') {
        ++pos;
        continue;
      }
      if (s[pos] == '}') {
        ++pos;
        return true;
      }
      return fail("expected , or }");
    }
  }
};

}  // namespace

bool Json::parse(const std::string& text, Json& out, std::string* err) {
  Parser p(text);
  Json v;
  if (!p.parse_value(v, 0)) {
    if (err) *err = p.err;
    return false;
  }
  p.skip_ws();
  if (p.pos != text.size()) {
    if (err) *err = "trailing characters";
    return false;
  }
  out = std::move(v);
  return true;
}

}  // namespace mahe
