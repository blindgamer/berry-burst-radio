// Small JSON parser / writer.
#include "json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace wd {

static const Json kNull;

Json Json::array() {
  Json j;
  j.t_ = Type::Array;
  return j;
}
Json Json::object() {
  Json j;
  j.t_ = Type::Object;
  return j;
}

const Json& Json::operator[](const std::string& key) const {
  if (t_ != Type::Object) return kNull;
  for (auto& kv : obj_)
    if (kv.first == key) return kv.second;
  return kNull;
}

bool Json::has(const std::string& key) const {
  if (t_ != Type::Object) return false;
  for (auto& kv : obj_)
    if (kv.first == key) return true;
  return false;
}

Json& Json::set(const std::string& key, Json v) {
  if (t_ != Type::Object) {
    *this = object();
  }
  for (auto& kv : obj_)
    if (kv.first == key) {
      kv.second = std::move(v);
      return *this;
    }
  obj_.emplace_back(key, std::move(v));
  return *this;
}

size_t Json::size() const {
  if (t_ == Type::Array) return arr_.size();
  if (t_ == Type::Object) return obj_.size();
  return 0;
}

const Json& Json::at(size_t i) const {
  if (t_ != Type::Array || i >= arr_.size()) return kNull;
  return arr_[i];
}

Json& Json::push(Json v) {
  if (t_ != Type::Array) *this = array();
  arr_.push_back(std::move(v));
  return *this;
}

std::string Json::str(const std::string& def) const {
  switch (t_) {
    case Type::String: return s_;
    case Type::Number: {
      char buf[64];
      if (std::fabs(n_) < 1e15 && n_ == std::floor(n_))
        snprintf(buf, sizeof buf, "%lld", (long long)n_);
      else
        snprintf(buf, sizeof buf, "%.17g", n_);
      return buf;
    }
    case Type::Bool: return b_ ? "true" : "false";
    default: return def;
  }
}

double Json::num(double def) const {
  switch (t_) {
    case Type::Number: return n_;
    case Type::Bool: return b_ ? 1 : 0;
    case Type::String: {
      if (s_.empty()) return def;
      char* end = nullptr;
      double v = strtod(s_.c_str(), &end);
      return (end && end != s_.c_str()) ? v : def;
    }
    default: return def;
  }
}

int64_t Json::i64(int64_t def) const {
  double v = num(double(def));
  if (std::isnan(v)) return def;
  return (int64_t)v;
}

bool Json::boolean(bool def) const {
  switch (t_) {
    case Type::Bool: return b_;
    case Type::Number: return n_ != 0;
    case Type::String: return s_ == "true" || s_ == "1" || s_ == "yes";
    default: return def;
  }
}

// ---------------- parser ----------------
namespace {
struct Parser {
  const char* p;
  const char* end;
  std::string err;
  int depth = 0;

  void ws() {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p;
  }
  bool fail(const char* m) {
    if (err.empty()) err = m;
    return false;
  }
  static void appendUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
      out += (char)cp;
    } else if (cp < 0x800) {
      out += (char)(0xC0 | (cp >> 6));
      out += (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
      out += (char)(0xE0 | (cp >> 12));
      out += (char)(0x80 | ((cp >> 6) & 0x3F));
      out += (char)(0x80 | (cp & 0x3F));
    } else {
      out += (char)(0xF0 | (cp >> 18));
      out += (char)(0x80 | ((cp >> 12) & 0x3F));
      out += (char)(0x80 | ((cp >> 6) & 0x3F));
      out += (char)(0x80 | (cp & 0x3F));
    }
  }
  bool hex4(uint32_t& v) {
    if (end - p < 4) return fail("bad \\u escape");
    v = 0;
    for (int i = 0; i < 4; ++i) {
      char c = *p++;
      v <<= 4;
      if (c >= '0' && c <= '9') v |= uint32_t(c - '0');
      else if (c >= 'a' && c <= 'f') v |= uint32_t(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') v |= uint32_t(c - 'A' + 10);
      else return fail("bad \\u escape");
    }
    return true;
  }
  bool string(std::string& out) {
    // at opening quote
    ++p;
    out.clear();
    while (p < end) {
      char c = *p++;
      if (c == '"') return true;
      if (c == '\\') {
        if (p >= end) return fail("bad escape");
        char e = *p++;
        switch (e) {
          case '"': out += '"'; break;
          case '\\': out += '\\'; break;
          case '/': out += '/'; break;
          case 'b': out += '\b'; break;
          case 'f': out += '\f'; break;
          case 'n': out += '\n'; break;
          case 'r': out += '\r'; break;
          case 't': out += '\t'; break;
          case 'u': {
            uint32_t cp;
            if (!hex4(cp)) return false;
            if (cp >= 0xD800 && cp <= 0xDBFF) {
              if (end - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                p += 2;
                uint32_t lo;
                if (!hex4(lo)) return false;
                if (lo >= 0xDC00 && lo <= 0xDFFF)
                  cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                else
                  cp = 0xFFFD;
              } else {
                cp = 0xFFFD;
              }
            } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
              cp = 0xFFFD;
            }
            appendUtf8(out, cp);
            break;
          }
          default: return fail("bad escape");
        }
      } else {
        out += c;
      }
    }
    return fail("unterminated string");
  }
  bool value(Json& out) {
    ws();
    if (p >= end) return fail("unexpected end");
    if (++depth > 200) return fail("too deep");
    bool ok = valueInner(out);
    --depth;
    return ok;
  }
  bool valueInner(Json& out) {
    char c = *p;
    if (c == '{') {
      ++p;
      out = Json::object();
      ws();
      if (p < end && *p == '}') {
        ++p;
        return true;
      }
      for (;;) {
        ws();
        if (p >= end || *p != '"') return fail("expected key");
        std::string key;
        if (!string(key)) return false;
        ws();
        if (p >= end || *p != ':') return fail("expected ':'");
        ++p;
        Json v;
        if (!value(v)) return false;
        out.set(key, std::move(v));
        ws();
        if (p < end && *p == ',') {
          ++p;
          continue;
        }
        if (p < end && *p == '}') {
          ++p;
          return true;
        }
        return fail("expected ',' or '}'");
      }
    }
    if (c == '[') {
      ++p;
      out = Json::array();
      ws();
      if (p < end && *p == ']') {
        ++p;
        return true;
      }
      for (;;) {
        Json v;
        if (!value(v)) return false;
        out.push(std::move(v));
        ws();
        if (p < end && *p == ',') {
          ++p;
          continue;
        }
        if (p < end && *p == ']') {
          ++p;
          return true;
        }
        return fail("expected ',' or ']'");
      }
    }
    if (c == '"') {
      std::string s;
      if (!string(s)) return false;
      out = Json(s);
      return true;
    }
    if (c == 't' && end - p >= 4 && !strncmp(p, "true", 4)) {
      p += 4;
      out = Json(true);
      return true;
    }
    if (c == 'f' && end - p >= 5 && !strncmp(p, "false", 5)) {
      p += 5;
      out = Json(false);
      return true;
    }
    if (c == 'n' && end - p >= 4 && !strncmp(p, "null", 4)) {
      p += 4;
      out = Json();
      return true;
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
      const char* s = p;
      while (p < end && (strchr("+-.eE", *p) || (*p >= '0' && *p <= '9'))) ++p;
      std::string num(s, p);
      char* e = nullptr;
      double v = strtod(num.c_str(), &e);
      if (!e || e == num.c_str()) return fail("bad number");
      out = Json(v);
      return true;
    }
    return fail("unexpected character");
  }
};

void escapeTo(std::string& out, const std::string& s) {
  out += '"';
  for (unsigned char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      default:
        if (c < 0x20) {
          char buf[8];
          snprintf(buf, sizeof buf, "\\u%04x", c);
          out += buf;
        } else {
          out += (char)c;
        }
    }
  }
  out += '"';
}
}  // namespace

Json Json::parse(const std::string& text, std::string* err) {
  Parser ps{text.data(), text.data() + text.size(), std::string()};
  // skip a UTF-8 byte order mark
  if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF)
    ps.p += 3;
  Json out;
  if (!ps.value(out)) {
    if (err) *err = ps.err;
    return Json();
  }
  if (err) err->clear();
  return out;
}

void Json::dumpTo(std::string& out, bool pretty, int indent) const {
  auto nl = [&](int ind) {
    if (!pretty) return;
    out += '\n';
    out.append((size_t)ind * 2, ' ');
  };
  switch (t_) {
    case Type::Null: out += "null"; break;
    case Type::Bool: out += b_ ? "true" : "false"; break;
    case Type::Number: {
      if (std::isnan(n_) || std::isinf(n_)) {
        out += "0";
        break;
      }
      char buf[64];
      if (std::fabs(n_) < 1e15 && n_ == std::floor(n_))
        snprintf(buf, sizeof buf, "%lld", (long long)n_);
      else
        snprintf(buf, sizeof buf, "%.9g", n_);
      out += buf;
      break;
    }
    case Type::String: escapeTo(out, s_); break;
    case Type::Array:
      out += '[';
      for (size_t i = 0; i < arr_.size(); ++i) {
        if (i) out += ',';
        nl(indent + 1);
        arr_[i].dumpTo(out, pretty, indent + 1);
      }
      if (!arr_.empty()) nl(indent);
      out += ']';
      break;
    case Type::Object:
      out += '{';
      for (size_t i = 0; i < obj_.size(); ++i) {
        if (i) out += ',';
        nl(indent + 1);
        escapeTo(out, obj_[i].first);
        out += pretty ? ": " : ":";
        obj_[i].second.dumpTo(out, pretty, indent + 1);
      }
      if (!obj_.empty()) nl(indent);
      out += '}';
      break;
  }
}

std::string Json::dump(bool pretty) const {
  std::string out;
  dumpTo(out, pretty, 0);
  return out;
}

}  // namespace wd
