// Inspection of a built ISO (port of verify.py).
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "archiso_creation/services.hh"

namespace aic {

struct VerifyResult {
  std::vector<std::string> notes;
  std::vector<std::string> errors;
  fs::path verify_dir;
};

// Extracts the squashfs and boot files with xorriso/unsquashfs (through the CommandRunner) and checks them.
VerifyResult verify_iso(Services& sv, const fs::path& iso, const fs::path& verify_dir,
                        const std::optional<std::string>& toolchain_override,
                        const std::optional<fs::path>& repo_root);

}  // namespace aic
