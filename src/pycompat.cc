#include "archiso_creation/pycompat.hh"

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>

#include "archiso_creation/error.hh"

namespace aic {

Error os_error(int err, const std::string& path) {
  const char* cls = "OSError";
  switch (err) {
    case ENOENT: cls = "FileNotFoundError"; break;
    case EEXIST: cls = "FileExistsError"; break;
    case EACCES:
    case EPERM: cls = "PermissionError"; break;
    case EISDIR: cls = "IsADirectoryError"; break;
    case ENOTDIR: cls = "NotADirectoryError"; break;
    default: break;
  }
  return Error(cls, "[Errno " + std::to_string(err) + "] " + std::strerror(err) + ": " + py::repr(path));
}

}  // namespace aic

namespace aic::py {

std::string read_bytes(const fs::path& path) {
  int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) throw os_error(errno, path.string());
  std::string data;
  char buf[1 << 16];
  for (;;) {
    ssize_t n = ::read(fd, buf, sizeof buf);
    if (n > 0) { data.append(buf, static_cast<std::size_t>(n)); continue; }
    if (n < 0 && errno == EINTR) continue;
    int err = errno;
    ::close(fd);
    if (n < 0) throw os_error(err, path.string());
    break;
  }
  return data;
}

void write_bytes(const fs::path& path, const std::string& data) {
  int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
  if (fd < 0) throw os_error(errno, path.string());
  std::size_t off = 0;
  while (off < data.size()) {
    ssize_t n = ::write(fd, data.data() + off, data.size() - off);
    if (n < 0) {
      if (errno == EINTR) continue;
      int err = errno;
      ::close(fd);
      throw os_error(err, path.string());
    }
    off += static_cast<std::size_t>(n);
  }
  ::close(fd);
}

bool decode_cp(const std::string& s, std::size_t i, char32_t& cp, std::size_t& len) {
  auto b = [&](std::size_t k) { return static_cast<unsigned char>(s[k]); };
  const std::size_t n = s.size();
  unsigned c = b(i);
  if (c < 0x80) { cp = c; len = 1; return true; }
  auto cont = [&](std::size_t k) { return k < n && (b(k) & 0xC0) == 0x80; };
  if (c >= 0xC2 && c <= 0xDF) {
    if (!cont(i + 1)) return false;
    cp = ((c & 0x1F) << 6) | (b(i + 1) & 0x3F); len = 2; return true;
  }
  if (c >= 0xE0 && c <= 0xEF) {
    if (!cont(i + 1) || !cont(i + 2)) return false;
    char32_t v = ((c & 0x0F) << 12) | ((b(i + 1) & 0x3Fu) << 6) | (b(i + 2) & 0x3F);
    if (v < 0x800 || (v >= 0xD800 && v <= 0xDFFF)) return false;
    cp = v; len = 3; return true;
  }
  if (c >= 0xF0 && c <= 0xF4) {
    if (!cont(i + 1) || !cont(i + 2) || !cont(i + 3)) return false;
    char32_t v = ((c & 0x07u) << 18) | ((b(i + 1) & 0x3Fu) << 12) | ((b(i + 2) & 0x3Fu) << 6) | (b(i + 3) & 0x3F);
    if (v < 0x10000 || v > 0x10FFFF) return false;
    cp = v; len = 4; return true;
  }
  return false;
}

std::string encode_cp(char32_t cp) {
  std::string out;
  if (cp < 0x80) out += static_cast<char>(cp);
  else if (cp < 0x800) {
    out += static_cast<char>(0xC0 | (cp >> 6));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    out += static_cast<char>(0xE0 | (cp >> 12));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (cp >> 18));
    out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  }
  return out;
}

bool valid_utf8(const std::string& text) {
  for (std::size_t i = 0; i < text.size();) {
    char32_t cp; std::size_t len;
    if (!decode_cp(text, i, cp, len)) return false;
    i += len;
  }
  return true;
}

std::string decode_ignore(const std::string& bytes) {
  std::string out;
  out.reserve(bytes.size());
  for (std::size_t i = 0; i < bytes.size();) {
    char32_t cp; std::size_t len;
    if (decode_cp(bytes, i, cp, len)) { out.append(bytes, i, len); i += len; }
    else ++i;
  }
  return out;
}

std::string universal_newlines(const std::string& text) {
  std::string out;
  out.reserve(text.size());
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '\r') {
      out += '\n';
      if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
    } else {
      out += text[i];
    }
  }
  return out;
}

std::string read_text(const fs::path& path) {
  std::string raw = read_bytes(path);
  if (!valid_utf8(raw)) throw Error("UnicodeDecodeError", "'utf-8' codec can't decode " + path.string());
  return universal_newlines(raw);
}

std::string read_text_ignore(const fs::path& path) {
  return universal_newlines(decode_ignore(read_bytes(path)));
}

bool is_space(char32_t cp) {
  if (cp >= 0x09 && cp <= 0x0D) return true;
  if (cp >= 0x1C && cp <= 0x20) return true;
  if (cp == 0x85 || cp == 0xA0 || cp == 0x1680) return true;
  if (cp >= 0x2000 && cp <= 0x200A) return true;
  return cp == 0x2028 || cp == 0x2029 || cp == 0x202F || cp == 0x205F || cp == 0x3000;
}

// Start offset of the code point that ends at `end` (exclusive).
static std::size_t cp_start_before(const std::string& s, std::size_t end) {
  std::size_t i = end;
  while (i > 0 && (static_cast<unsigned char>(s[i - 1]) & 0xC0) == 0x80 && end - i < 3) --i;
  return i > 0 ? i - 1 : 0;
}

std::string rstrip(const std::string& text) {
  std::size_t end = text.size();
  while (end > 0) {
    std::size_t start = cp_start_before(text, end);
    char32_t cp; std::size_t len;
    if (!decode_cp(text, start, cp, len) || start + len != end) break;
    if (!is_space(cp)) break;
    end = start;
  }
  return text.substr(0, end);
}

std::string strip(const std::string& text) {
  std::string r = rstrip(text);
  std::size_t i = 0;
  while (i < r.size()) {
    char32_t cp; std::size_t len;
    if (!decode_cp(r, i, cp, len) || !is_space(cp)) break;
    i += len;
  }
  return r.substr(i);
}

std::string rstrip_chars(const std::string& text, const std::string& chars) {
  std::size_t end = text.size();
  while (end > 0 && chars.find(text[end - 1]) != std::string::npos) --end;
  return text.substr(0, end);
}

std::vector<std::string> splitlines(const std::string& text) {
  std::vector<std::string> lines;
  std::size_t start = 0, i = 0;
  const std::size_t n = text.size();
  auto at = [&](std::size_t k) { return static_cast<unsigned char>(text[k]); };
  while (i < n) {
    std::size_t term = 0;
    unsigned c = at(i);
    if (c == '\n' || c == 0x0B || c == 0x0C || c == 0x1C || c == 0x1D || c == 0x1E) term = 1;
    else if (c == '\r') term = (i + 1 < n && text[i + 1] == '\n') ? 2 : 1;
    else if (c == 0xC2 && i + 1 < n && at(i + 1) == 0x85) term = 2;
    else if (c == 0xE2 && i + 2 < n && at(i + 1) == 0x80 && (at(i + 2) == 0xA8 || at(i + 2) == 0xA9)) term = 3;
    if (term) {
      lines.emplace_back(text, start, i - start);
      i += term;
      start = i;
    } else {
      ++i;
    }
  }
  if (start < n) lines.emplace_back(text, start, n - start);
  return lines;
}

std::string replace_all(std::string text, const std::string& from, const std::string& to) {
  if (from.empty()) return text;
  std::string out;
  std::size_t pos = 0;
  for (;;) {
    std::size_t hit = text.find(from, pos);
    if (hit == std::string::npos) { out.append(text, pos, std::string::npos); break; }
    out.append(text, pos, hit - pos);
    out += to;
    pos = hit + from.size();
  }
  return out;
}

std::string join(const std::vector<std::string>& items, const std::string& sep) {
  std::string out;
  for (std::size_t i = 0; i < items.size(); ++i) {
    if (i) out += sep;
    out += items[i];
  }
  return out;
}

std::string repr(const std::string& text) {
  char quote = '\'';
  if (text.find('\'') != std::string::npos && text.find('"') == std::string::npos) quote = '"';
  std::string out(1, quote);
  for (std::size_t i = 0; i < text.size();) {
    unsigned char c = static_cast<unsigned char>(text[i]);
    if (c < 0x80) {
      if (c == '\\') out += "\\\\";
      else if (c == static_cast<unsigned char>(quote)) { out += '\\'; out += quote; }
      else if (c == '\n') out += "\\n";
      else if (c == '\r') out += "\\r";
      else if (c == '\t') out += "\\t";
      else if (c < 0x20 || c == 0x7F) { char b[8]; std::snprintf(b, sizeof b, "\\x%02x", c); out += b; }
      else out += static_cast<char>(c);
      ++i;
    } else {
      char32_t cp; std::size_t len;
      if (decode_cp(text, i, cp, len)) {
        if (cp < 0xA0 || cp == 0xAD) { char b[8]; std::snprintf(b, sizeof b, "\\x%02x", static_cast<unsigned>(cp)); out += b; }
        else out.append(text, i, len);
        i += len;
      } else {
        char b[8]; std::snprintf(b, sizeof b, "\\x%02x", c); out += b; ++i;
      }
    }
  }
  out += quote;
  return out;
}

std::string repr_list(const std::vector<std::string>& items) {
  std::string out = "[";
  for (std::size_t i = 0; i < items.size(); ++i) {
    if (i) out += ", ";
    out += repr(items[i]);
  }
  return out + "]";
}

std::string oct(unsigned value) {
  char b[24];
  std::snprintf(b, sizeof b, "0o%o", value);
  return b;
}

std::size_t cp_count(const std::string& s, std::size_t n) {
  std::size_t count = 0;
  for (std::size_t i = 0; i < n && i < s.size(); ++i)
    if ((static_cast<unsigned char>(s[i]) & 0xC0) != 0x80) ++count;
  return count;
}

}  // namespace aic::py
