// Small helpers that reproduce the exact behaviour of the Python standard library calls the original
// code relied on (universal newlines, str.splitlines, str.strip, repr, oct, ...). They exist so that the
// generated files are byte-identical to the ones the Python implementation wrote.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace aic::py {

namespace fs = std::filesystem;

// Raw file content. Throws the Python-style OSError subclass on failure.
std::string read_bytes(const fs::path& path);
// Path.read_text(encoding="utf-8"): strict UTF-8 (UnicodeDecodeError) and universal newlines.
std::string read_text(const fs::path& path);
// Path.read_text(errors="ignore"): invalid bytes dropped, universal newlines.
std::string read_text_ignore(const fs::path& path);
std::string universal_newlines(const std::string& text);
bool valid_utf8(const std::string& text);
std::string decode_ignore(const std::string& bytes);
// Path.write_bytes/write_text: opens with truncation (follows symlinks). No chmod.
void write_bytes(const fs::path& path, const std::string& data);

// UTF-8 decode of one code point; false when invalid. Accepts nothing beyond U+10FFFF and no surrogates.
bool decode_cp(const std::string& s, std::size_t i, char32_t& cp, std::size_t& len);
bool is_space(char32_t cp);  // str.isspace for one code point
std::string encode_cp(char32_t cp);  // also encodes surrogates (WTF-8), like a Python str can hold them

std::vector<std::string> splitlines(const std::string& text);
std::string strip(const std::string& text);
std::string rstrip(const std::string& text);
std::string rstrip_chars(const std::string& text, const std::string& chars);
std::string replace_all(std::string text, const std::string& from, const std::string& to);
std::string join(const std::vector<std::string>& items, const std::string& sep);

// repr() of a str, repr() of a list of str, oct() of a mode ("0o440").
std::string repr(const std::string& text);
std::string repr_list(const std::vector<std::string>& items);
std::string oct(unsigned value);

// Number of code points in the first n bytes of s.
std::size_t cp_count(const std::string& s, std::size_t n);

}  // namespace aic::py
