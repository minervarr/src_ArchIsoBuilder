#include "archiso_creation/checks.hh"

#include <algorithm>
#include <set>

#include "archiso_creation/build.hh"
#include "archiso_creation/error.hh"
#include "archiso_creation/json.hh"
#include "archiso_creation/pycompat.hh"
#include "archiso_creation/util.hh"

namespace aic {

namespace {

bool is_dir(const fs::path& p) {
  std::error_code ec;
  return fs::is_directory(p, ec);
}
bool is_file(const fs::path& p) {
  std::error_code ec;
  return fs::is_regular_file(p, ec);
}

CommandResult run_quiet(Services& sv, const std::vector<std::string>& argv) {
  return sv.runner.run(argv, CommandOptions{});
}

}  // namespace

DoctorResult doctor(Services& sv, const fs::path& repo_root, const Profile& profile,
                    const std::optional<std::string>& toolchain_override) {
  DoctorResult res;
  auto check = [&](bool condition, const std::string& good, const std::string& bad) {
    if (condition) {
      res.notes.push_back("ok    " + good);
    } else {
      res.ok = false;
      res.notes.push_back("FAIL  " + bad);
    }
  };

  check(is_dir(profile.source_dir), "source: " + pstr(profile.source_dir),
        "source missing: " + pstr(profile.source_dir));
  for (const auto& machine : profile.machines) {
    fs::path src = profile.source_dir / machine.sway_source;
    check(is_file(src), "sway: " + machine.name + " -> " + machine.sway_source, "sway missing: " + pstr(src));
  }
  const std::string badged = profile.badged_binary ? pstr(*profile.badged_binary) : "None";
  check(profile.badged_binary && is_file(*profile.badged_binary), "badged: " + badged,
        "badged binary missing: " + badged);

  try {
    fs::path root = find_toolchain(sv.host, repo_root, toolchain_override);
    Env env = toolchain_env(sv.host, root);
    fs::path share = toolchain_share(root);
    res.notes.push_back("ok    toolchain: " + pstr(root));
    res.notes.push_back("ok    archiso share: " + pstr(share));
    const std::string path_env = env["PATH"];
    for (const auto& name : toolchain_binaries()) {
      auto path = sv.host.which(name, path_env);
      check(path.has_value(), "tool: " + name + " -> " + path.value_or("None"), "tool missing: " + name);
    }
    for (const char* name : {"pacman", "pacstrap", "arch-chroot", "unshare"}) {
      auto path = sv.host.which(name, path_env);
      check(path.has_value(), std::string("tool: ") + name + " -> " + path.value_or("None"),
            std::string("tool missing: ") + name);
    }
    CommandResult test = run_quiet(sv, {"unshare", "--map-auto", "--map-root-user", "true"});
    check(test.returncode == 0, "rootless user namespaces", "rootless user namespaces unavailable");
  } catch (const Error& exc) {  // doctor reports, does not crash
    res.ok = false;
    res.notes.push_back(std::string("FAIL  toolchain: ") + exc.what());
  }

  for (const char* name : {"qemu-system-x86_64"}) {
    auto path = sv.host.which(name, std::nullopt);
    check(path.has_value(), std::string("optional: ") + name + " -> " + path.value_or("None"),
          std::string("optional missing: ") + name);
  }
  const std::string ovmf = "/usr/share/edk2/x64/OVMF_CODE.secboot.4m.fd";
  check(is_file(ovmf), "optional: OVMF -> " + ovmf, "optional missing: " + ovmf);

  std::uint64_t free = sv.host.free_bytes(repo_root);
  check(free >= 12ULL * 1024 * 1024 * 1024, "free space: " + human_size(free), "low free space: " + human_size(free));
  return res;
}

namespace {

// SECRET_RE = ^(?:auth_token|app_secret)\s*=\s*"([^"]+)"   (re.MULTILINE), finditer
std::set<std::string> find_secrets(const std::string& text) {
  std::set<std::string> found;
  auto skip_ws = [&](std::size_t p) {
    while (p < text.size()) {
      char32_t cp; std::size_t len;
      if (!py::decode_cp(text, p, cp, len) || !py::is_space(cp)) break;
      p += len;
    }
    return p;
  };
  std::size_t pos = 0;
  for (std::size_t p = 0; p <= text.size();) {
    if (p >= pos && (p == 0 || text[p - 1] == '\n')) {
      std::size_t q = p;
      if (text.compare(q, 10, "auth_token") == 0) q += 10;
      else if (text.compare(q, 10, "app_secret") == 0) q += 10;
      else q = std::string::npos;
      if (q != std::string::npos) {
        q = skip_ws(q);
        if (q < text.size() && text[q] == '=') {
          q = skip_ws(q + 1);
          if (q < text.size() && text[q] == '"') {
            std::size_t close = text.find('"', q + 1);
            if (close != std::string::npos && close > q + 1) {
              found.insert(text.substr(q + 1, close - q - 1));
              pos = close + 1;
              p = std::max(p + 1, pos);
              // the next candidate must start at a line start at or after pos
              continue;
            }
          }
        }
      }
    }
    std::size_t nl = text.find('\n', p);
    if (nl == std::string::npos) break;
    p = nl + 1;
  }
  return found;
}

}  // namespace

ValidationResult validate_rendered(Services& sv, const Profile& profile, const fs::path& profile_dir) {
  ValidationResult res;

  CommandResult result = run_quiet(sv, {"bash", "-n", pstr(profile_dir / "profiledef.sh")});
  if (result.returncode) res.errors.push_back("profiledef.sh: " + py::strip(result.err));
  else res.notes.push_back("ok    profiledef.sh syntax");

  for (const char* rel : {"airootfs/usr/local/bin/minerva-session", "airootfs/usr/local/bin/minerva-create-user",
                          "airootfs/usr/local/bin/minerva-selftest", "airootfs/etc/skel/.config/fcitx5/start.bash",
                          "airootfs/etc/skel/.config/fcitx5/switch.bash",
                          "airootfs/etc/skel/.config/waybar/power-profiles.sh", "airootfs/etc/skel/.bash_profile",
                          "airootfs/etc/skel/.bashrc"}) {
    fs::path script = profile_dir / rel;
    if (!is_file(script)) {
      res.errors.push_back("missing script: " + pstr(script));
      continue;
    }
    CommandResult r = run_quiet(sv, {"bash", "-n", pstr(script)});
    if (r.returncode) res.errors.push_back(script.filename().string() + ": " + py::strip(r.err));
  }

  for (const auto& machine : profile.machines) {
    fs::path conf = profile_dir / ("airootfs/etc/minerva/sway/" + machine.name + ".conf");
    if (!is_file(conf)) {
      res.errors.push_back("missing sway config: " + pstr(conf));
      continue;
    }
    if (sv.host.which("sway", std::nullopt)) {
      CommandResult r = run_quiet(sv, {"sway", "--validate", "-c", pstr(conf)});
      if (r.returncode)
        res.errors.push_back("sway " + machine.name + ": " + py::strip(!r.err.empty() ? r.err : r.out));
      else
        res.notes.push_back("ok    sway validate " + machine.name);
    } else {
      res.notes.push_back("skip  sway validate " + machine.name + " (sway not installed)");
    }
  }

  fs::path waybar = profile_dir / "airootfs/etc/skel/.config/waybar/config.jsonc";
  try {
    json::parse(json::strip_jsonc(py::read_text(waybar)));
    res.notes.push_back("ok    waybar JSON");
  } catch (const Error& exc) {
    res.errors.push_back(std::string("waybar config: ") + exc.what());
  }

  fs::path source_streamer = profile.source_dir / "streamer";
  std::error_code ec;
  if (fs::exists(source_streamer, ec)) {
    std::set<std::string> secrets = find_secrets(py::read_text_ignore(source_streamer / "config.toml"));
    if (!secrets.empty()) {
      std::vector<fs::path> files;
      for (fs::recursive_directory_iterator it(profile_dir, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::directory_entry& e = *it;
        if (e.is_symlink(ec) || !e.is_regular_file(ec)) continue;
        files.push_back(e.path());
      }
      std::sort(files.begin(), files.end(), path_less);
      for (const auto& path : files) {
        std::string text;
        try {
          text = py::read_text_ignore(path);
        } catch (const Error&) {
          continue;
        }
        for (const auto& secret : secrets)
          if (text.find(secret) != std::string::npos) {
            res.errors.push_back("secret leaked into rendered file: " + pstr(path));
            break;
          }
      }
      res.notes.push_back("ok    checked " + std::to_string(secrets.size()) + " streamer secret(s) are absent");
    }
  }
  return res;
}

}  // namespace aic
