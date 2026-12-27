// Load TOML profile and machine definitions (port of profiles.py).
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "archiso_creation/model.hh"

namespace aic {

inline constexpr const char* kProfileDir = "profiles";
inline constexpr const char* kMachineDir = "machines";

// The directory containing profiles/.
fs::path repo_root_for(const fs::path& profile_file, const Host& host);
Machine load_machine(const fs::path& path);
// source_override empty/unset -> $MINERVA_SOURCE -> the profile's "source" -> ~/code/vacamu/14ARP10.
Profile load_profile(const fs::path& path, const std::optional<std::string>& source_override, const Host& host);
fs::path find_profile(const fs::path& repo_root, const std::string& name);
std::vector<fs::path> list_profiles(const fs::path& repo_root);
std::vector<std::string> available_machines(const fs::path& repo_root);

}  // namespace aic
