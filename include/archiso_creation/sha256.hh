// SHA-256 (FIPS 180-4): thin wrapper over arc::sha256 of src_ArchiveEngine.
#pragma once

#include <filesystem>
#include <string>

namespace aic {

std::string sha256_hex(const std::string& data);
std::string sha256_file(const std::filesystem::path& path);

}  // namespace aic
