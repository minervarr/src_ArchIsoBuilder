#include "archiso_creation/toml.hh"

#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>

#include "archiso_creation/error.hh"
#include "archiso_creation/pycompat.hh"

namespace aic::toml {
namespace {

[[noreturn]] void fail(const std::string& msg, std::size_t line) {
  throw Error("TOMLDecodeError", msg + " (line " + std::to_string(line) + ")");
}

class Reader {
 public:
  explicit Reader(const std::string& s) : s_(s) {}

  json::Value run() {
    if (!py::valid_utf8(s_)) throw Error("UnicodeDecodeError", "'utf-8' codec can't decode the TOML text");
    json::Value doc = json::Value::object();
    for (;;) {
      skip_blank();
      if (eof()) break;
      if (peek() == '[') fail("tables are not supported by this reader", line_);
      std::string key = parse_key();
      skip_inline_ws();
      if (eof() || peek() != '=') {
        if (!eof() && peek() == '.') fail("dotted keys are not supported by this reader", line_);
        fail("expected '=' after key", line_);
      }
      ++i_;
      skip_inline_ws();
      json::Value v = parse_value();
      if (doc.find(key)) fail("duplicate key '" + key + "'", line_);
      doc.set(key, std::move(v));
      skip_inline_ws();
      skip_comment();
      if (!eof()) {
        if (peek() == '\r' && i_ + 1 < s_.size() && s_[i_ + 1] == '\n') ++i_;
        if (peek() != '\n') fail("expected newline after value", line_);
        ++i_;
        ++line_;
      }
    }
    return doc;
  }

 private:
  bool eof() const { return i_ >= s_.size(); }
  char peek() const { return s_[i_]; }

  void skip_inline_ws() {
    while (!eof() && (peek() == ' ' || peek() == '\t')) ++i_;
  }
  void skip_comment() {
    if (!eof() && peek() == '#') {
      while (!eof() && peek() != '\n') ++i_;
    }
  }
  // Whitespace, comments and newlines between top-level statements.
  void skip_blank() {
    for (;;) {
      skip_inline_ws();
      skip_comment();
      if (eof()) return;
      if (peek() == '\n') { ++i_; ++line_; continue; }
      if (peek() == '\r' && i_ + 1 < s_.size() && s_[i_ + 1] == '\n') { i_ += 2; ++line_; continue; }
      return;
    }
  }
  // Same inside arrays (newlines allowed).
  void skip_array_ws() { skip_blank(); }

  static bool bare(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
  }

  std::string parse_key() {
    if (eof()) fail("expected a key", line_);
    if (peek() == '"') return basic_string(false);
    if (peek() == '\'') return literal_string(false);
    std::size_t start = i_;
    while (!eof() && bare(peek())) ++i_;
    if (i_ == start) fail("invalid key", line_);
    return s_.substr(start, i_ - start);
  }

  json::Value parse_value() {
    if (eof()) fail("expected a value", line_);
    char c = peek();
    if (c == '"') {
      if (s_.compare(i_, 3, "\"\"\"") == 0) return json::Value::string(basic_string(true));
      return json::Value::string(basic_string(false));
    }
    if (c == '\'') {
      if (s_.compare(i_, 3, "'''") == 0) return json::Value::string(literal_string(true));
      return json::Value::string(literal_string(false));
    }
    if (c == '[') return parse_array();
    if (c == '{') fail("inline tables are not supported by this reader", line_);
    if (s_.compare(i_, 4, "true") == 0 && !bare_at(i_ + 4)) { i_ += 4; return json::Value::boolean(true); }
    if (s_.compare(i_, 5, "false") == 0 && !bare_at(i_ + 5)) { i_ += 5; return json::Value::boolean(false); }
    return parse_number();
  }

  bool bare_at(std::size_t k) const { return k < s_.size() && (bare(s_[k]) || s_[k] == '.'); }

  json::Value parse_number() {
    std::size_t start = i_;
    while (!eof() && (bare(peek()) || peek() == '+' || peek() == '.' || peek() == ':')) ++i_;
    std::string tok = s_.substr(start, i_ - start);
    if (tok.empty()) fail("invalid value", line_);
    if (tok.find(':') != std::string::npos || (tok.size() >= 10 && tok[4] == '-' && tok[7] == '-'))
      fail("dates and times are not supported by this reader", line_);
    std::string clean;
    for (std::size_t k = 0; k < tok.size(); ++k) {
      if (tok[k] == '_') {
        bool ok = k > 0 && k + 1 < tok.size() && std::isalnum(static_cast<unsigned char>(tok[k - 1])) &&
                  std::isalnum(static_cast<unsigned char>(tok[k + 1]));
        if (!ok) fail("invalid underscore in number", line_);
      } else {
        clean += tok[k];
      }
    }
    if (clean == "inf" || clean == "+inf") return json::Value::floating(HUGE_VAL);
    if (clean == "-inf") return json::Value::floating(-HUGE_VAL);
    if (clean == "nan" || clean == "+nan" || clean == "-nan") return json::Value::floating(std::nan(""));
    std::string body = clean;
    bool neg = false;
    if (!body.empty() && (body[0] == '+' || body[0] == '-')) { neg = body[0] == '-'; body.erase(0, 1); }
    if (body.empty()) fail("invalid number", line_);
    int base = 10;
    if (body.size() > 2 && body[0] == '0' && (body[1] == 'x' || body[1] == 'o' || body[1] == 'b')) {
      if (clean[0] == '+' || clean[0] == '-') fail("invalid number", line_);
      base = body[1] == 'x' ? 16 : (body[1] == 'o' ? 8 : 2);
      body = body.substr(2);
    } else if (body.size() > 1 && body[0] == '0' && std::isdigit(static_cast<unsigned char>(body[1]))) {
      fail("leading zeros are not allowed", line_);
    }
    bool is_float = base == 10 && body.find_first_of(".eE") != std::string::npos;
    if (is_float) {
      char* end = nullptr;
      double d = std::strtod(clean.c_str(), &end);
      if (*end != '\0' || body.front() == '.' || body.back() == '.') fail("invalid float", line_);
      return json::Value::floating(d);
    }
    for (char ch : body) {
      int d = std::isdigit(static_cast<unsigned char>(ch)) ? ch - '0'
              : (ch >= 'a' && ch <= 'f') ? 10 + ch - 'a' : (ch >= 'A' && ch <= 'F') ? 10 + ch - 'A' : 99;
      if (d >= base) fail("invalid number", line_);
    }
    char* end = nullptr;
    errno = 0;
    long long v = std::strtoll(body.c_str(), &end, base);
    if (errno == ERANGE) fail("integer out of range for this reader", line_);
    return json::Value::integer(neg ? -v : v);
  }

  json::Value parse_array() {
    ++i_;  // [
    json::Value arr = json::Value::array();
    for (;;) {
      skip_array_ws();
      if (eof()) fail("unterminated array", line_);
      if (peek() == ']') { ++i_; return arr; }
      arr.push(parse_value());
      skip_array_ws();
      if (eof()) fail("unterminated array", line_);
      if (peek() == ',') { ++i_; continue; }
      if (peek() == ']') { ++i_; return arr; }
      fail("expected ',' or ']' in array", line_);
    }
  }

  std::string literal_string(bool multi) {
    if (!multi) {
      ++i_;
      std::string out;
      while (!eof() && peek() != '\'') {
        if (peek() == '\n') fail("unterminated string", line_);
        out += s_[i_++];
      }
      if (eof()) fail("unterminated string", line_);
      ++i_;
      return out;
    }
    i_ += 3;
    if (!eof() && peek() == '\n') { ++i_; ++line_; }
    else if (s_.compare(i_, 2, "\r\n") == 0) { i_ += 2; ++line_; }
    std::string out;
    for (;;) {
      if (eof()) fail("unterminated string", line_);
      if (s_.compare(i_, 3, "'''") == 0) {
        i_ += 3;
        int extra = 0;  // up to two more quotes belong to the string
        while (!eof() && peek() == '\'' && extra < 2) { out += '\''; ++i_; ++extra; }
        return out;
      }
      if (peek() == '\n') ++line_;
      out += s_[i_++];
    }
  }

  static void append_cp(std::string& out, unsigned long cp) {
    if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) throw Error("TOMLDecodeError", "invalid unicode escape");
    out += py::encode_cp(static_cast<char32_t>(cp));
  }

  std::string basic_string(bool multi) {
    i_ += multi ? 3 : 1;
    std::string out;
    if (multi) {
      if (!eof() && peek() == '\n') { ++i_; ++line_; }
      else if (s_.compare(i_, 2, "\r\n") == 0) { i_ += 2; ++line_; }
    }
    for (;;) {
      if (eof()) fail("unterminated string", line_);
      char c = peek();
      if (multi) {
        if (s_.compare(i_, 3, "\"\"\"") == 0) {
          i_ += 3;
          int extra = 0;
          while (!eof() && peek() == '"' && extra < 2) { out += '"'; ++i_; ++extra; }
          return out;
        }
      } else if (c == '"') {
        ++i_;
        return out;
      } else if (c == '\n') {
        fail("unterminated string", line_);
      }
      if (c == '\\') {
        ++i_;
        if (eof()) fail("unterminated string", line_);
        char e = s_[i_++];
        switch (e) {
          case 'b': out += '\b'; break;
          case 't': out += '\t'; break;
          case 'n': out += '\n'; break;
          case 'f': out += '\f'; break;
          case 'r': out += '\r'; break;
          case '"': out += '"'; break;
          case '\\': out += '\\'; break;
          case 'u':
          case 'U': {
            std::size_t digits = e == 'u' ? 4 : 8;
            if (i_ + digits > s_.size()) fail("invalid unicode escape", line_);
            unsigned long cp = 0;
            for (std::size_t k = 0; k < digits; ++k) {
              char h = s_[i_ + k];
              int d = (h >= '0' && h <= '9') ? h - '0' : (h >= 'a' && h <= 'f') ? 10 + h - 'a'
                      : (h >= 'A' && h <= 'F') ? 10 + h - 'A' : -1;
              if (d < 0) fail("invalid unicode escape", line_);
              cp = cp * 16 + static_cast<unsigned long>(d);
            }
            i_ += digits;
            append_cp(out, cp);
            break;
          }
          case ' ': case '\t': case '\r': case '\n': {
            // line-ending backslash (multi-line only): trim whitespace and newlines that follow
            if (!multi) fail("invalid escape", line_);
            std::size_t k = i_ - 1;
            while (k < s_.size() && (s_[k] == ' ' || s_[k] == '\t')) ++k;
            if (k < s_.size() && s_[k] == '\r') ++k;
            if (k >= s_.size() || s_[k] != '\n') fail("invalid escape", line_);
            while (k < s_.size() && (s_[k] == ' ' || s_[k] == '\t' || s_[k] == '\n' || s_[k] == '\r')) {
              if (s_[k] == '\n') ++line_;
              ++k;
            }
            i_ = k;
            break;
          }
          default: fail("invalid escape", line_);
        }
        continue;
      }
      if (c == '\n') ++line_;
      if (static_cast<unsigned char>(c) < 0x20 && c != '\t' && c != '\n' && c != '\r') fail("control character in string", line_);
      out += c;
      ++i_;
    }
  }

  const std::string& s_;
  std::size_t i_ = 0;
  std::size_t line_ = 1;
};

}  // namespace

json::Value parse(const std::string& text) {
  // tomllib.loads does the same: CRLF is plain LF for the grammar.
  const std::string normalised = py::replace_all(text, "\r\n", "\n");
  return Reader(normalised).run();
}

}  // namespace aic::toml
