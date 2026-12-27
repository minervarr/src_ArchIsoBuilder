#include "archiso_creation/json.hh"

#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "archiso_creation/error.hh"
#include "archiso_creation/pycompat.hh"

namespace aic::json {

Value Value::boolean(bool b) { Value v; v.type_ = Type::Bool; v.bool_ = b; return v; }
Value Value::integer(long long n) {
  Value v; v.type_ = Type::Int; v.int_ = n; v.text_ = std::to_string(n); return v;
}
Value Value::integer_text(std::string digits) {
  Value v; v.type_ = Type::Int; v.text_ = std::move(digits);
  v.int_ = std::strtoll(v.text_.c_str(), nullptr, 10);
  return v;
}
Value Value::floating(double d) { Value v; v.type_ = Type::Float; v.float_ = d; return v; }
Value Value::string(std::string s) { Value v; v.type_ = Type::String; v.text_ = std::move(s); return v; }
Value Value::array() { Value v; v.type_ = Type::Array; return v; }
Value Value::array_of(const std::vector<std::string>& items) {
  Value v = array();
  for (const auto& s : items) v.push(string(s));
  return v;
}
Value Value::object() { Value v; v.type_ = Type::Object; return v; }

const Value* Value::find(const std::string& key) const {
  for (const auto& m : members_) if (m.first == key) return &m.second;
  return nullptr;
}
Value& Value::push(Value v) { items_.push_back(std::move(v)); return items_.back(); }
Value& Value::set(const std::string& key, Value v) {
  for (auto& m : members_) if (m.first == key) { m.second = std::move(v); return m.second; }
  members_.emplace_back(key, std::move(v));
  return members_.back().second;
}

// ---------------------------------------------------------------- writer

std::string float_repr(double d) {
  if (std::isnan(d)) return "nan";
  if (std::isinf(d)) return d < 0 ? "-inf" : "inf";
  char buf[64];
  auto res = std::to_chars(buf, buf + sizeof buf, d, std::chars_format::scientific);
  std::string s(buf, res.ptr);  // d.ddde+XX or de+XX
  bool neg = false;
  if (!s.empty() && s[0] == '-') { neg = true; s.erase(0, 1); }
  std::size_t epos = s.find('e');
  std::string mant = s.substr(0, epos);
  int exp10 = std::atoi(s.c_str() + epos + 1);
  std::string digits;
  for (char c : mant) if (c != '.') digits += c;
  std::string out;
  if (exp10 < -4 || exp10 >= 16) {
    out = digits.substr(0, 1);
    if (digits.size() > 1) out += "." + digits.substr(1);
    char e[16];
    std::snprintf(e, sizeof e, "e%c%02d", exp10 < 0 ? '-' : '+', std::abs(exp10));
    out += e;
  } else if (exp10 >= 0) {
    if (static_cast<int>(digits.size()) <= exp10 + 1) {
      out = digits + std::string(static_cast<std::size_t>(exp10 + 1) - digits.size(), '0') + ".0";
    } else {
      out = digits.substr(0, static_cast<std::size_t>(exp10) + 1) + "." + digits.substr(static_cast<std::size_t>(exp10) + 1);
    }
  } else {
    out = "0." + std::string(static_cast<std::size_t>(-exp10 - 1), '0') + digits;
  }
  return neg ? "-" + out : out;
}

namespace {

void escape_string(const std::string& s, std::string& out) {
  out += '"';
  for (std::size_t i = 0; i < s.size();) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) {
      switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        default:
          if (c < 0x20 || c == 0x7F) {  // ensure_ascii escapes everything outside ' '..'~'
            char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); out += b;
          } else out += static_cast<char>(c);
      }
      ++i;
      continue;
    }
    // Generalised UTF-8 (lone surrogates allowed): decode by hand.
    char32_t cp = 0;
    std::size_t len = 1;
    if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; len = 2; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; len = 3; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; len = 4; }
    for (std::size_t k = 1; k < len && i + k < s.size(); ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
    i += len;
    char b[16];
    if (cp >= 0x10000) {
      char32_t v = cp - 0x10000;
      std::snprintf(b, sizeof b, "\\u%04x\\u%04x", static_cast<unsigned>(0xD800 + (v >> 10)),
                    static_cast<unsigned>(0xDC00 + (v & 0x3FF)));
    } else {
      std::snprintf(b, sizeof b, "\\u%04x", static_cast<unsigned>(cp));
    }
    out += b;
  }
  out += '"';
}

void dump(const Value& v, int indent, int level, std::string& out) {
  switch (v.type()) {
    case Value::Type::Null: out += "null"; break;
    case Value::Type::Bool: out += v.as_bool() ? "true" : "false"; break;
    case Value::Type::Int: out += v.text(); break;
    case Value::Type::Float: {
      double d = v.as_float();
      if (std::isnan(d)) out += "NaN";
      else if (std::isinf(d)) out += d < 0 ? "-Infinity" : "Infinity";
      else out += float_repr(d);
      break;
    }
    case Value::Type::String: escape_string(v.text(), out); break;
    case Value::Type::Array: {
      if (v.items().empty()) { out += "[]"; break; }
      out += '[';
      bool first = true;
      for (const auto& item : v.items()) {
        if (!first) out += indent >= 0 ? "," : ", ";
        first = false;
        if (indent >= 0) { out += '\n'; out.append(static_cast<std::size_t>(indent * (level + 1)), ' '); }
        dump(item, indent, level + 1, out);
      }
      if (indent >= 0) { out += '\n'; out.append(static_cast<std::size_t>(indent * level), ' '); }
      out += ']';
      break;
    }
    case Value::Type::Object: {
      if (v.members().empty()) { out += "{}"; break; }
      out += '{';
      bool first = true;
      for (const auto& m : v.members()) {
        if (!first) out += indent >= 0 ? "," : ", ";
        first = false;
        if (indent >= 0) { out += '\n'; out.append(static_cast<std::size_t>(indent * (level + 1)), ' '); }
        escape_string(m.first, out);
        out += ": ";
        dump(m.second, indent, level + 1, out);
      }
      if (indent >= 0) { out += '\n'; out.append(static_cast<std::size_t>(indent * level), ' '); }
      out += '}';
      break;
    }
  }
}

}  // namespace

std::string dumps(const Value& value, int indent) {
  std::string out;
  dump(value, indent, 0, out);
  return out;
}

// ---------------------------------------------------------------- parser

namespace {

class Parser {
 public:
  explicit Parser(const std::string& s) : s_(s), n_(s.size()) {}

  Value run() {
    if (s_.compare(0, 3, "\xEF\xBB\xBF") == 0) fail("Unexpected UTF-8 BOM (decode using utf-8-sig)", 0);
    std::size_t i = ws(0);
    Value v = value(i);
    i = ws(i);
    if (i != n_) fail("Extra data", i);
    return v;
  }

 private:
  [[noreturn]] void fail(const std::string& msg, std::size_t pos) const {
    std::size_t cpos = py::cp_count(s_, pos);
    std::size_t line = 1, last_nl_cp = 0;
    bool seen = false;
    std::size_t cp_index = 0;
    for (std::size_t i = 0; i < pos && i < n_; ++i) {
      if ((static_cast<unsigned char>(s_[i]) & 0xC0) == 0x80) continue;
      if (s_[i] == '\n') { ++line; last_nl_cp = cp_index; seen = true; }
      ++cp_index;
    }
    std::size_t col = seen ? cpos - last_nl_cp : cpos + 1;
    throw Error("JSONDecodeError", msg + ": line " + std::to_string(line) + " column " + std::to_string(col) +
                                       " (char " + std::to_string(cpos) + ")");
  }
  [[noreturn]] void expecting_value(std::size_t pos) const { fail("Expecting value", pos); }

  std::size_t ws(std::size_t i) const {
    while (i < n_ && (s_[i] == ' ' || s_[i] == '\t' || s_[i] == '\n' || s_[i] == '\r')) ++i;
    return i;
  }

  bool lit(std::size_t i, const char* word) const { return s_.compare(i, std::char_traits<char>::length(word), word) == 0; }

  Value value(std::size_t& i) {
    if (i >= n_) expecting_value(i);
    char c = s_[i];
    if (c == '"') return Value::string(string(i));
    if (c == '{') return object(i);
    if (c == '[') return array(i);
    if (c == 'n' && lit(i, "null")) { i += 4; return Value::null(); }
    if (c == 't' && lit(i, "true")) { i += 4; return Value::boolean(true); }
    if (c == 'f' && lit(i, "false")) { i += 5; return Value::boolean(false); }
    if (c == 'N' && lit(i, "NaN")) { i += 3; return Value::floating(std::nan("")); }
    if (c == 'I' && lit(i, "Infinity")) { i += 8; return Value::floating(HUGE_VAL); }
    if (c == '-' && lit(i, "-Infinity")) { i += 9; return Value::floating(-HUGE_VAL); }
    if (c == '-' || (c >= '0' && c <= '9')) return number(i);
    expecting_value(i);
  }

  Value number(std::size_t& i) {
    std::size_t start = i, p = i;
    if (s_[p] == '-') { ++p; if (p >= n_ || !isdigit_(s_[p])) expecting_value(start); }
    if (s_[p] == '0') ++p;
    else if (p < n_ && s_[p] >= '1' && s_[p] <= '9') { while (p < n_ && isdigit_(s_[p])) ++p; }
    else expecting_value(start);
    bool is_float = false;
    if (p + 1 < n_ && s_[p] == '.' && isdigit_(s_[p + 1])) {
      p += 2;
      while (p < n_ && isdigit_(s_[p])) ++p;
      is_float = true;
    }
    if (p < n_ && (s_[p] == 'e' || s_[p] == 'E')) {
      std::size_t q = p + 1;
      if (q < n_ && (s_[q] == '+' || s_[q] == '-')) ++q;
      if (q < n_ && isdigit_(s_[q])) {
        while (q < n_ && isdigit_(s_[q])) ++q;
        p = q;
        is_float = true;
      }
    }
    std::string text = s_.substr(start, p - start);
    i = p;
    if (is_float) return Value::floating(std::strtod(text.c_str(), nullptr));
    if (text == "-0") text = "0";
    return Value::integer_text(text);
  }

  static bool isdigit_(char c) { return c >= '0' && c <= '9'; }

  int hex4(std::size_t at) const {
    int v = 0;
    for (std::size_t k = 0; k < 4; ++k) {
      char c = s_[at + k];
      int d;
      if (c >= '0' && c <= '9') d = c - '0';
      else if (c >= 'a' && c <= 'f') d = 10 + c - 'a';
      else if (c >= 'A' && c <= 'F') d = 10 + c - 'A';
      else return -1;
      v = v * 16 + d;
    }
    return v;
  }

  std::string string(std::size_t& i) {
    const std::size_t begin = i;
    std::size_t p = i + 1;
    std::string out;
    for (;;) {
      if (p >= n_) fail("Unterminated string starting at", begin);
      unsigned char c = static_cast<unsigned char>(s_[p]);
      if (c == '"') { ++p; break; }
      if (c < 0x20) fail("Invalid control character at", p);
      if (c != '\\') { out += static_cast<char>(c); ++p; continue; }
      ++p;
      if (p >= n_) fail("Unterminated string starting at", begin);
      char e = s_[p];
      if (e != 'u') {
        switch (e) {
          case '"': out += '"'; break;
          case '\\': out += '\\'; break;
          case '/': out += '/'; break;
          case 'b': out += '\b'; break;
          case 'f': out += '\f'; break;
          case 'n': out += '\n'; break;
          case 'r': out += '\r'; break;
          case 't': out += '\t'; break;
          default: fail("Invalid \\escape", p - 1);
        }
        ++p;
        continue;
      }
      // \uXXXX
      if (p + 5 > n_) fail("Invalid \\uXXXX escape", p);
      int v = hex4(p + 1);
      if (v < 0) fail("Invalid \\uXXXX escape", p);
      p += 5;
      char32_t cp = static_cast<char32_t>(v);
      if (cp >= 0xD800 && cp <= 0xDBFF && p + 1 < n_ && s_[p] == '\\' && s_[p + 1] == 'u') {
        if (p + 6 > n_) fail("Invalid \\uXXXX escape", p + 1);
        int lo = hex4(p + 2);
        if (lo < 0) fail("Invalid \\uXXXX escape", p + 1);
        if (lo >= 0xDC00 && lo <= 0xDFFF) {
          cp = 0x10000 + ((cp - 0xD800) << 10) + static_cast<char32_t>(lo - 0xDC00);
          p += 6;
        }
      }
      out += py::encode_cp(cp);
    }
    i = p;
    return out;
  }

  Value array(std::size_t& i) {
    Value arr = Value::array();
    std::size_t p = ws(i + 1);
    if (p < n_ && s_[p] == ']') { i = p + 1; return arr; }
    for (;;) {
      arr.push(value(p));
      p = ws(p);
      if (p < n_ && s_[p] == ']') { ++p; break; }
      if (p >= n_ || s_[p] != ',') fail("Expecting ',' delimiter", p);
      std::size_t comma = p;
      p = ws(p + 1);
      if (p < n_ && s_[p] == ']') fail("Illegal trailing comma before end of array", comma);
    }
    i = p;
    return arr;
  }

  Value object(std::size_t& i) {
    Value obj = Value::object();
    std::size_t p = ws(i + 1);
    if (p < n_ && s_[p] == '}') { i = p + 1; return obj; }
    if (p >= n_ || s_[p] != '"') fail("Expecting property name enclosed in double quotes", p);
    for (;;) {
      std::string key = string(p);
      p = ws(p);
      if (p >= n_ || s_[p] != ':') fail("Expecting ':' delimiter", p);
      p = ws(p + 1);
      Value v = value(p);
      obj.set(key, std::move(v));
      p = ws(p);
      if (p < n_ && s_[p] == '}') { ++p; break; }
      if (p >= n_ || s_[p] != ',') fail("Expecting ',' delimiter", p);
      std::size_t comma = p;
      p = ws(p + 1);
      if (p < n_ && s_[p] == '}') fail("Illegal trailing comma before end of object", comma);
      if (p >= n_ || s_[p] != '"') fail("Expecting property name enclosed in double quotes", p);
    }
    i = p;
    return obj;
  }

  const std::string& s_;
  std::size_t n_;
};

}  // namespace

Value parse(const std::string& text) { return Parser(text).run(); }

std::string strip_jsonc(const std::string& text) {
  std::string out;
  std::size_t i = 0, n = text.size();
  while (i < n) {
    char ch = text[i];
    if (ch == '"') {
      std::size_t j = i + 1;
      while (j < n && text[j] != '"') j += (text[j] == '\\') ? 2 : 1;
      out.append(text, i, j + 1 > n ? std::string::npos : j + 1 - i);
      i = j + 1;
    } else if (text.compare(i, 2, "//") == 0) {
      while (i < n && text[i] != '\n') ++i;
    } else if (text.compare(i, 2, "/*") == 0) {
      std::size_t end = text.find("*/", i + 2);
      i = end == std::string::npos ? n : end + 2;
    } else {
      out += ch;
      ++i;
    }
  }
  return out;
}

}  // namespace aic::json
