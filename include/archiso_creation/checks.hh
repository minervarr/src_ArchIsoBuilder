// Preflight and post-render checks (port of checks.py).
#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "archiso_creation/model.hh"
#include "archiso_creation/services.hh"

namespace aic {

struct DoctorResult {
  bool ok = true;
  std::vector<std::string> notes;
};

struct ValidationResult {
  std::vector<std::string> notes;
  std::vector<std::string> errors;
};

DoctorResult doctor(Services& sv, const fs::path& repo_root, const Profile& profile,
                    const std::optional<std::string>& toolchain_override);
// Cheap checks that catch broken generated files before a long build.
ValidationResult validate_rendered(Services& sv, const Profile& profile, const fs::path& profile_dir);

}  // namespace aic
