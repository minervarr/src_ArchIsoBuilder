// Render a Minerva profile into an archiso profile directory (port of render.py).
#pragma once

#include <string>
#include <vector>

#include "archiso_creation/model.hh"
#include "archiso_creation/services.hh"

namespace aic {

// Files copied from the desktop-configuration source tree. "{machine}" is expanded for every machine.
// It is an allowlist: nothing else of the source tree can leak into the image.
const std::vector<std::string>& source_files();
// Baseline archiso profile entries that do not belong in this image.
const std::vector<std::string>& baseline_remove();

// Replace @@KEY@@ by value.
std::string fill(const std::string& text, const std::string& key, const std::string& value);
// Drop the swayidle block (a media session must not lock or suspend).
std::string patch_sway_idle(const std::string& text);
std::string patch_waybar(const std::string& text);

// Copies exactly the source files the image uses into build_dir/source and writes MANIFEST.json.
fs::path snapshot_source(Services& sv, const Profile& profile, const fs::path& build_dir);

// Returns build_dir/profile. assets_dir empty = <profile.repo_root>/assets.
fs::path render(Services& sv, const Profile& profile, const fs::path& build_dir, const fs::path& archiso_share,
                const fs::path& assets_dir = {});

}  // namespace aic
