// Toolchain lookup and the mkarchiso run (port of build.py). Nothing here runs a program by itself: every
// execution goes through the CommandRunner of the Services.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "archiso_creation/model.hh"
#include "archiso_creation/services.hh"

namespace aic {

const std::vector<std::string>& toolchain_binaries();  // mkarchiso, xorriso, mksquashfs, mkfs.fat, mcopy, mmd

// Locate an archiso toolchain root (the directory containing usr/bin). Candidates, in order: override,
// <repo_root>/build/toolchain, then system_candidates (default /tmp/minerva-toolchain and /usr).
fs::path find_toolchain(const Host& host, const fs::path& repo_root, const std::optional<std::string>& override_path,
                        const std::vector<fs::path>& system_candidates = {"/tmp/minerva-toolchain", "/usr"});
Env toolchain_env(const Host& host, const fs::path& root);
// <root>/usr/share/archiso or fallback_share (default /usr/share/archiso) when it has configs/baseline.
fs::path toolchain_share(const fs::path& root, const fs::path& fallback_share = "/usr/share/archiso");
// First line of "<tool> --version" (stdout, else stderr) for mkarchiso, xorriso and mksquashfs, in that order.
std::vector<std::pair<std::string, std::string>> toolchain_version(Services& sv, const Env& env);

// Run a command with merged output, echo it and copy it to log_path (universal newlines, line by line).
int stream_command(Services& sv, const std::vector<std::string>& argv, const Env& env, const fs::path& log_path);

// mkarchiso -v -w build/work -o out profile_dir; writes <iso>.sha256 and <iso>.json. Returns the ISO path.
fs::path build_iso(Services& sv, const Profile& profile, const fs::path& profile_dir, const fs::path& build_dir,
                   const fs::path& out_dir, const fs::path& toolchain);

void check_free_space(Services& sv, const fs::path& build_dir, const fs::path& out_dir, unsigned minimum_gib = 12);

}  // namespace aic
