// Profile and machine data models (port of model.py).
#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "archiso_creation/services.hh"

namespace aic {

struct Machine {
  std::string name;
  std::string title;
  std::vector<std::string> dmi;
  std::string sway_source;
  std::vector<std::string> packages;
  std::vector<std::string> kernel_params;
  long long boot_order = 100;

  std::string cmdline_param() const { return "minerva.machine=" + name; }
};

struct Profile {
  std::string name, description, iso_name, iso_label, iso_publisher, iso_application, iso_version;
  std::string live_user, hostname, locale, timezone, cow_spacesize;
  long long boot_timeout = 0;
  std::vector<std::string> packages;
  std::vector<Machine> machines;
  fs::path source_dir, repo_root, profile_file;
  std::optional<fs::path> badged_binary;
  std::map<std::string, std::vector<std::string>> machine_packages;  // filled by the loader

  std::vector<std::string> all_packages() const;
};

}  // namespace aic
