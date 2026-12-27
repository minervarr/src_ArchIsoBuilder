// Umbrella header of the core: include this and link archiso_creation_core.
//
//   aic::Services sv = aic::real_services();
//   aic::Profile p = aic::load_profile(aic::find_profile(repo_root, "videos"), std::nullopt, sv.host);
//   fs::path toolchain = aic::find_toolchain(sv.host, repo_root, std::nullopt);
//   fs::path profile_dir = aic::render(sv, p, build_dir, aic::toolchain_share(toolchain));
//   auto checks = aic::validate_rendered(sv, p, profile_dir);
//   fs::path iso = aic::build_iso(sv, p, profile_dir, build_dir, out_dir, toolchain);
#pragma once

#include "archiso_creation/build.hh"
#include "archiso_creation/checks.hh"
#include "archiso_creation/error.hh"
#include "archiso_creation/json.hh"
#include "archiso_creation/model.hh"
#include "archiso_creation/profiles.hh"
#include "archiso_creation/pycompat.hh"
#include "archiso_creation/render.hh"
#include "archiso_creation/services.hh"
#include "archiso_creation/sha256.hh"
#include "archiso_creation/toml.hh"
#include "archiso_creation/usb.hh"
#include "archiso_creation/util.hh"
#include "archiso_creation/verify.hh"
