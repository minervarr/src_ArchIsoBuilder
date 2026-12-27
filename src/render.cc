#include "archiso_creation/render.hh"

#include <algorithm>
#include <cctype>

#include "archiso_creation/error.hh"
#include "archiso_creation/json.hh"
#include "archiso_creation/pycompat.hh"
#include "archiso_creation/sha256.hh"
#include "archiso_creation/util.hh"

namespace aic {

const std::vector<std::string>& source_files() {
  static const std::vector<std::string> v = {
      "sway/base.conf", "sway/generated/{machine}.conf", "waybar/config.jsonc", "waybar/style.css",
      "waybar/power-profiles.sh", "waybar/power_profiles_menu.xml", "waybar/bluetooth_menu.xml",
      "waybar/clock-iso.c", "foot/foot.ini", "gtk/settings.ini", "fcitx5/config", "fcitx5/profile",
      "fcitx5/conf/pinyin.conf", "fcitx5/start.bash", "fcitx5/switch.bash", "chrome/userChrome.css",
      "user-dirs.dirs"};
  return v;
}

const std::vector<std::string>& baseline_remove() {
  static const std::vector<std::string> v = {
      "grub", "syslinux", "bootstrap_packages", "airootfs/etc/ssh", "airootfs/etc/systemd/network",
      "airootfs/etc/systemd/networkd.conf.d", "airootfs/etc/systemd/resolved.conf.d",
      "airootfs/etc/systemd/system/cloud-init.target.wants",
      "airootfs/etc/systemd/system/network-online.target.wants",
      "airootfs/etc/systemd/system/sockets.target.wants/systemd-networkd.socket",
      "airootfs/etc/systemd/system/systemd-networkd-wait-online.service.d",
      "airootfs/etc/systemd/system/system-generators/systemd-gpt-auto-generator",
      "airootfs/etc/systemd/system/multi-user.target.wants/sshd.service",
      "airootfs/etc/systemd/system/multi-user.target.wants/systemd-networkd.service",
      "airootfs/etc/systemd/system/multi-user.target.wants/systemd-resolved.service",
      "airootfs/etc/systemd/system/multi-user.target.wants/vboxservice.service",
      "airootfs/etc/systemd/system/multi-user.target.wants/vmtoolsd.service",
      "airootfs/etc/systemd/system/multi-user.target.wants/vmware-vmblock-fuse.service"};
  return v;
}

std::string fill(const std::string& text, const std::string& key, const std::string& value) {
  return py::replace_all(text, "@@" + key + "@@", value);
}

std::string patch_sway_idle(const std::string& text) {
  std::vector<std::string> out;
  bool skipping = false;
  for (const auto& line : py::splitlines(text)) {
    if (line.rfind("exec swayidle", 0) == 0) { skipping = true; continue; }
    if (skipping) {
      if (!py::rstrip(line).empty() && py::rstrip(line).back() == '\\') continue;
      skipping = false;
      continue;
    }
    out.push_back(line);
  }
  return py::rstrip(py::join(out, "\n")) + "\n";
}

std::string patch_waybar(const std::string& text) {
  // pwvucontrol is CachyOS-only; the official repositories have pavucontrol.
  return py::replace_all(text, "\"pwvucontrol\"", "\"pavucontrol\"");
}

namespace {

bool is_file(const fs::path& p) {
  std::error_code ec;
  return fs::is_regular_file(p, ec);
}
bool is_dir(const fs::path& p) {
  std::error_code ec;
  return fs::is_directory(p, ec);
}

struct Ctx {
  Services& sv;
  const Profile& profile;
  fs::path assets;
};

std::string asset(const Ctx& c, const std::string& name) { return py::read_text(c.assets / name); }

fs::path copy_allowlisted(const fs::path& source_dir, const fs::path& snapshot, const std::string& rel) {
  fs::path src = source_dir / rel;
  if (!is_file(src)) throw file_not_found("source file missing: " + pstr(src));
  fs::path dst = snapshot / rel;
  copy2(src, dst);
  return dst;
}

std::string format_machine(const std::string& templ, const std::string& machine) {
  return py::replace_all(templ, "{machine}", machine);
}

}  // namespace

fs::path snapshot_source(Services& sv, const Profile& profile, const fs::path& build_dir) {
  fs::path snapshot = build_dir / "source";
  ensure_empty_dir(snapshot);
  const fs::path& source_dir = profile.source_dir;
  if (!is_dir(source_dir)) throw file_not_found("source directory missing: " + pstr(source_dir));

  std::vector<fs::path> copied;
  for (const auto& rel : source_files()) {
    if (rel.find("{machine}") != std::string::npos) {
      for (const auto& machine : profile.machines)
        copied.push_back(copy_allowlisted(source_dir, snapshot, format_machine(rel, machine.name)));
    } else {
      copied.push_back(copy_allowlisted(source_dir, snapshot, rel));
    }
  }

  // Optional prebuilt fallback; the renderer compiles clock-iso.c first.
  fs::path prebuilt = source_dir / "waybar/clock-iso";
  if (is_file(prebuilt)) {
    copy2(prebuilt, snapshot / "waybar/clock-iso");
    copied.push_back(snapshot / "waybar/clock-iso");
  }

  json::Value manifest = json::Value::object();
  manifest.set("source", json::Value::string(pstr(source_dir)));
  manifest.set("snapshot", json::Value::string(pstr(snapshot)));
  manifest.set("git", git_info(sv, source_dir));
  std::sort(copied.begin(), copied.end(), path_less);
  json::Value files = json::Value::object();
  for (const auto& path : copied) {
    json::Value entry = json::Value::object();
    entry.set("sha256", json::Value::string(sha256_file(path)));
    entry.set("size", json::Value::integer(static_cast<long long>(fs::file_size(path))));
    files.set(pstr(path.lexically_relative(snapshot)), std::move(entry));
  }
  manifest.set("files", std::move(files));
  manifest.set("created", json::Value::string(sv.host.now().isoformat_seconds()));
  write_text(snapshot / "MANIFEST.json", json::dumps(manifest, 2) + "\n");
  return snapshot;
}

namespace {

void clean_baseline(const fs::path& profile_dir) {
  for (const auto& rel : baseline_remove()) remove_path(profile_dir / rel);
  fs::path wants = profile_dir / "airootfs/etc/systemd/system/multi-user.target.wants";
  if (is_dir(wants)) {
    std::vector<fs::path> hv;
    for (const auto& e : fs::directory_iterator(wants))
      if (e.path().filename().string().rfind("hv_", 0) == 0) hv.push_back(e.path());
    for (const auto& p : hv) remove_path(p);
  }
  // We replace these with our own files.
  for (const char* rel : {"airootfs/etc/locale.conf", "airootfs/etc/localtime", "airootfs/etc/shadow",
                          "airootfs/etc/mkinitcpio.conf.d/archiso.conf", "efiboot/loader/loader.conf"})
    remove_path(profile_dir / rel);
  fs::path entries = profile_dir / "efiboot/loader/entries";
  if (is_dir(entries)) {
    std::vector<fs::path> confs;
    for (const auto& e : fs::directory_iterator(entries)) {
      std::string n = e.path().filename().string();
      if (n.size() >= 5 && n.compare(n.size() - 5, 5, ".conf") == 0) confs.push_back(e.path());
    }
    for (const auto& p : confs) remove_path(p);
  }
}

std::string iso_version(Services& sv, const Profile& profile) {
  if (!profile.iso_version.empty() && profile.iso_version != "auto") return profile.iso_version;
  return sv.host.now().date_dotted();
}

void write_profiledef(Services& sv, const fs::path& profile_dir, const Profile& profile) {
  static const std::vector<std::pair<std::string, std::string>> perms = {
      {"/etc/shadow", "0:0:400"},
      {"/etc/sudoers.d/10-live", "0:0:440"},
      {"/usr/bin/badged", "0:0:755"},
      {"/usr/local/bin/minerva-session", "0:0:755"},
      {"/usr/local/bin/minerva-create-user", "0:0:755"},
      {"/usr/local/bin/minerva-selftest", "0:0:755"},
      {"/etc/skel/.config/fcitx5/start.bash", "0:0:755"},
      {"/etc/skel/.config/fcitx5/switch.bash", "0:0:755"},
      {"/etc/skel/.config/waybar/clock-iso", "0:0:755"},
      {"/etc/skel/.config/waybar/power-profiles.sh", "0:0:755"}};
  std::vector<std::string> lines = {
      "#!/usr/bin/env bash",
      "# shellcheck disable=SC2034",
      "",
      "iso_name=\"" + profile.iso_name + "\"",
      "iso_label=\"" + profile.iso_label + "\"",
      "iso_publisher=\"" + profile.iso_publisher + "\"",
      "iso_application=\"" + profile.iso_application + "\"",
      "iso_version=\"" + iso_version(sv, profile) + "\"",
      "install_dir=\"arch\"",
      "buildmodes=('iso')",
      "bootmodes=('uefi.systemd-boot')",
      "pacman_conf=\"pacman.conf\"",
      "airootfs_image_type=\"squashfs\"",
      "airootfs_image_tool_options=('-comp' 'zstd' '-Xcompression-level' '15')",
      "file_permissions=("};
  for (const auto& kv : perms) lines.push_back("  [\"" + kv.first + "\"]=\"" + kv.second + "\"");
  lines.push_back(")");
  write_text(profile_dir / "profiledef.sh", py::join(lines, "\n") + "\n", 0755);
}

void write_packages(const fs::path& profile_dir, const Profile& profile) {
  std::vector<std::string> common = profile.packages;
  for (const char* required : {"base", "linux", "mkinitcpio", "mkinitcpio-archiso"})
    if (std::find(common.begin(), common.end(), required) == common.end()) common.insert(common.begin(), required);
  std::vector<std::string> lines = {
      "# Generated by archiso_creation. Union of the profile and machine packages.",
      "# Install order does not matter; pacman resolves dependencies.", ""};
  for (const auto& p : dedupe(common)) lines.push_back(p);
  for (const auto& machine : profile.machines) {
    lines.push_back("");
    lines.push_back("# machine: " + machine.name);
    for (const auto& p : dedupe(machine.packages)) lines.push_back(p);
  }
  write_text(profile_dir / "packages.x86_64", py::join(lines, "\n") + "\n");
}

void write_pacman_conf(const fs::path& profile_dir, const Profile& profile) {
  fs::path cache = profile.repo_root / "build/cache/pacman/pkg";
  make_dirs(cache);
  const std::string cache_line = "CacheDir = " + pstr(cache) + "\n";
  const std::string text =
      "[options]\n"
      "Architecture = auto\n"
      "HoldPkg = pacman glibc\n" +
      cache_line +
      "ParallelDownloads = 5\n"
      "SigLevel = Required DatabaseOptional\n"
      "LocalFileSigLevel = Optional\n"
      "Color\n"
      "\n"
      "[core]\n"
      "Server = https://geo.mirror.pkgbuild.com/core/os/$arch\n"
      "\n"
      "[extra]\n"
      "Server = https://geo.mirror.pkgbuild.com/extra/os/$arch\n";
  write_text(profile_dir / "pacman.conf", text);
  // The live environment has its own writable overlay; do not point it at the build host's cache path.
  write_text(profile_dir / "airootfs/etc/pacman.conf", py::replace_all(text, cache_line, ""));
}

void write_sway_configs(const fs::path& profile_dir, const Profile& profile, const fs::path& snapshot) {
  fs::path dest = profile_dir / "airootfs/etc/minerva/sway";
  make_dirs(dest);

  fs::path base_path = snapshot / "sway/base.conf";
  std::string base = py::read_text(base_path);
  const std::string begin = "# >>> machine-specific";
  const std::string end = "# <<< machine-specific";
  if (base.find(begin) == std::string::npos || base.find(end) == std::string::npos)
    throw value_error("missing machine markers in " + pstr(base_path));
  std::vector<std::string> lines = py::splitlines(base);
  auto index_of = [&](const std::string& needle) -> std::size_t {
    for (std::size_t i = 0; i < lines.size(); ++i) if (lines[i] == needle) return i;
    throw value_error("list.index(x): x not in list");
  };
  std::size_t b = index_of(begin);
  std::size_t e = index_of(end);
  std::vector<std::string> parts = {"# Minerva default layout: machine-specific block removed."};
  for (std::size_t i = 0; i <= b && i < lines.size(); ++i) parts.push_back(lines[i]);
  parts.push_back("# (no machine layout selected)");
  for (std::size_t i = e; i < lines.size(); ++i) parts.push_back(lines[i]);
  write_text(dest / "default.conf", patch_sway_idle(py::join(parts, "\n")));

  for (const auto& machine : profile.machines) {
    fs::path src = snapshot / machine.sway_source;
    if (!is_file(src)) throw file_not_found("sway config missing for " + machine.name + ": " + pstr(src));
    std::string text = patch_sway_idle(py::read_text(src));
    std::string header =
        "# Minerva live copy of the 14ARP10 sway config.\n"
        "# Machine: " + machine.name + "\n"
        "# The swayidle/suspend block is removed for media playback.\n"
        "# Edit the source in 14ARP10, not this generated file.\n\n";
    write_text(dest / (machine.name + ".conf"), header + text);
  }
}

void compile_clock_iso(Services& sv, const fs::path& snapshot, const fs::path& dst) {
  fs::path src = snapshot / "waybar/clock-iso.c";
  make_dirs(dst.parent_path());
  std::vector<std::string> argv = {"cc", "-O2", "-march=x86-64", "-mtune=generic", "-o", pstr(dst), pstr(src)};
  std::optional<Error> failure;
  try {
    CommandResult r = sv.runner.run(argv, CommandOptions{});
    if (r.returncode == 0) {
      chmod_path(dst, 0755);
      return;
    }
    failure = Error("CalledProcessError", "Command '" + py::repr_list(argv) + "' returned non-zero exit status " +
                                              std::to_string(r.returncode) + ".");
  } catch (const Error& e) {
    const std::string& c = e.python_class();
    if (c != "FileNotFoundError" && c != "PermissionError" && c != "OSError" && c != "NotADirectoryError" &&
        c != "IsADirectoryError" && c != "FileExistsError")
      throw;
    failure = e;
  }
  fs::path prebuilt = snapshot / "waybar/clock-iso";
  if (!is_file(prebuilt)) throw *failure;
  copy2(prebuilt, dst, 0755);
}

void write_skel(Services& sv, const Ctx& c, const fs::path& profile_dir, const fs::path& snapshot) {
  fs::path skel = profile_dir / "airootfs/etc/skel";
  make_dirs(skel);

  write_text(skel / ".bash_profile", asset(c, "live/bash_profile"));
  write_text(skel / ".bashrc", asset(c, "live/bashrc"));

  copy2(snapshot / "foot/foot.ini", skel / ".config/foot/foot.ini");
  for (const char* gtk : {"gtk-3.0", "gtk-4.0"})
    copy2(snapshot / "gtk/settings.ini", skel / (std::string(".config/") + gtk + "/settings.ini"));

  // fcitx5 seeds and helpers.
  for (const char* rel : {"config", "profile", "conf/pinyin.conf", "start.bash", "switch.bash"})
    copy2(snapshot / (std::string("fcitx5/") + rel), skel / (std::string(".config/fcitx5/") + rel));
  for (const char* helper : {"start.bash", "switch.bash"})
    chmod_path(skel / (std::string(".config/fcitx5/") + helper), 0755);

  // waybar.
  fs::path waybar = skel / ".config/waybar";
  make_dirs(waybar);
  std::string config = patch_waybar(py::read_text(snapshot / "waybar/config.jsonc"));
  try {
    json::parse(json::strip_jsonc(config));
  } catch (const Error& e) {
    if (e.python_class() != "JSONDecodeError") throw;
    throw value_error(std::string("waybar config is not valid JSON after patching: ") + e.what());
  }
  write_text(waybar / "config.jsonc", config);
  for (const char* name : {"style.css", "power_profiles_menu.xml", "bluetooth_menu.xml"})
    copy2(snapshot / (std::string("waybar/") + name), waybar / name);
  copy2(snapshot / "waybar/power-profiles.sh", waybar / "power-profiles.sh", 0755);
  compile_clock_iso(sv, snapshot, waybar / "clock-iso");
  chmod_path(waybar / "clock-iso", 0755);

  // mpv.
  write_text(skel / ".config/mpv/mpv.conf", asset(c, "live/mpv.conf"));

  // Firefox profile and theme.
  fs::path ff = skel / ".mozilla/firefox";
  write_text(ff / "profiles.ini", asset(c, "live/firefox-profiles.ini"));
  write_text(ff / "minerva.default/user.js", asset(c, "live/firefox-user.js"));
  copy2(snapshot / "chrome/userChrome.css", ff / "minerva.default/chrome/userChrome.css");

  // XDG dirs from the user's own list, plus the directories themselves.
  copy2(snapshot / "user-dirs.dirs", skel / ".config/user-dirs.dirs");
  for (const char* name : {"docs", "webdl", "img", "msik", "pub", "tmpl", "vid", "udesk", "code"}) make_dirs(skel / name);

  // The session creates ~/.config/sway/config at login.
  make_dirs(skel / ".config/sway");
}

void write_system_files(const Ctx& c, const fs::path& profile_dir) {
  const Profile& profile = c.profile;
  fs::path root = profile_dir / "airootfs";
  fs::path etc = root / "etc";
  write_text(etc / "hostname", profile.hostname + "\n");
  write_text(etc / "os-release", asset(c, "live/os-release"));
  write_text(etc / "motd", asset(c, "live/motd"));
  write_text(etc / "locale.conf", fill(asset(c, "live/locale.conf"), "LOCALE", profile.locale));
  write_text(etc / "locale.gen", asset(c, "live/locale.gen"));
  write_text(etc / "vconsole.conf", asset(c, "live/vconsole.conf"));
  write_text(etc / "shadow", "root:!::0:::::\n", 0400);
  make_symlink("/usr/share/zoneinfo/" + profile.timezone, etc / "localtime");

  write_text(etc / "sudoers.d/10-live", fill(asset(c, "live/sudoers-live"), "LIVE_USER", profile.live_user), 0440);
  write_text(etc / "systemd/system/getty@tty1.service.d/autologin.conf",
             fill(asset(c, "live/autologin.conf"), "LIVE_USER", profile.live_user));
  write_text(etc / "NetworkManager/conf.d/wifi-iwd.conf", asset(c, "live/networkmanager-wifi-iwd.conf"));

  write_text(etc / "mkinitcpio.conf.d/archiso.conf",
             "HOOKS=(base udev microcode modconf kms archiso block filesystems keyboard)\n"
             "COMPRESSION=\"zstd\"\n");

  write_text(etc / "minerva/README", fill(asset(c, "live/README"), "LIVE_USER", profile.live_user));

  // Binaries and helpers.
  for (const char* name : {"minerva-session", "minerva-selftest"})
    copy2(c.assets / (std::string("live/") + name), root / (std::string("usr/local/bin/") + name), 0755);
  copy2(c.assets / "live/minerva-create-user", root / "usr/local/bin/minerva-create-user", 0755);
  fs::path create_user = root / "usr/local/bin/minerva-create-user";
  py::write_bytes(create_user, fill(py::read_text(create_user), "LIVE_USER", profile.live_user));
  chmod_path(create_user, 0755);

  if (!profile.badged_binary || !is_file(*profile.badged_binary))
    throw file_not_found(
        "badged binary missing; set badged_binary in the profile "
        "(ownAurRepos/badged-bin/badged-x86_64-unknown-linux-gnu)");
  copy2(*profile.badged_binary, root / "usr/bin/badged", 0755);

  copy2(c.assets / "live/minerva-diagnostics.service", root / "etc/systemd/system/minerva-diagnostics.service");

  // Build-only pacman hooks.
  fs::path hooks = root / "etc/pacman.d/hooks";
  fs::path hooks_src = c.assets / "live/pacman-hooks";
  if (is_dir(hooks_src)) {
    std::vector<fs::path> found;
    for (const auto& e : fs::directory_iterator(hooks_src)) {
      std::string n = e.path().filename().string();
      if (n.size() >= 5 && n.compare(n.size() - 5, 5, ".hook") == 0) found.push_back(e.path());
    }
    std::sort(found.begin(), found.end(), path_less);
    for (const auto& hook : found) copy2(hook, hooks / hook.filename(), 0644);
  }

  // Service enablement.
  fs::path system_wants = etc / "systemd/system/multi-user.target.wants";
  for (const char* unit : {"NetworkManager.service", "iwd.service", "bluetooth.service",
                           "power-profiles-daemon.service", "upower.service", "udisks2.service"})
    make_symlink(std::string("/usr/lib/systemd/system/") + unit, system_wants / unit);
  make_symlink("/etc/systemd/system/minerva-diagnostics.service", system_wants / "minerva-diagnostics.service");

  fs::path user_sockets = etc / "systemd/user/sockets.target.wants";
  for (const char* unit : {"dbus.socket", "pipewire.socket", "pipewire-pulse.socket"})
    make_symlink(std::string("/usr/lib/systemd/user/") + unit, user_sockets / unit);
  make_symlink("/usr/lib/systemd/user/wireplumber.service",
               etc / "systemd/user/pipewire.service.wants/wireplumber.service");
}

std::string two_digits(long long n) {
  char b[32];
  std::snprintf(b, sizeof b, "%02lld", n);
  return b;
}

void write_boot(const fs::path& profile_dir, const Profile& profile) {
  fs::path loader = profile_dir / "efiboot/loader";
  fs::path entries = loader / "entries";
  make_dirs(entries);
  std::vector<Machine> machines = profile.machines;
  std::sort(machines.begin(), machines.end(), [](const Machine& a, const Machine& b) {
    if (a.boot_order != b.boot_order) return a.boot_order < b.boot_order;
    return a.name < b.name;
  });
  if (machines.empty()) throw value_error("profile has no machines");
  std::string def = two_digits(machines[0].boot_order) + "-" + machines[0].name + ".conf";
  write_text(loader / "loader.conf",
             "timeout " + std::to_string(std::max(profile.boot_timeout, 0LL)) + "\n"
             "default " + def + "\n"
             "editor yes\n"
             "auto-firmware no\n");

  for (const auto& machine : machines) {
    std::vector<std::string> params = {"archisobasedir=%INSTALL_DIR%", "archisosearchuuid=%ARCHISO_UUID%",
                                       "cow_spacesize=" + profile.cow_spacesize, "console=tty0",
                                       "console=ttyS0,115200"};
    params.insert(params.end(), machine.kernel_params.begin(), machine.kernel_params.end());
    std::string text =
        "title   " + machine.title + "\n"
        "linux   /%INSTALL_DIR%/boot/%ARCH%/vmlinuz-linux\n"
        "initrd  /%INSTALL_DIR%/boot/%ARCH%/initramfs-linux.img\n"
        "options " + py::join(params, " ") + "\n";
    write_text(entries / (two_digits(machine.boot_order) + "-" + machine.name + ".conf"), text);
  }
}

}  // namespace

fs::path render(Services& sv, const Profile& profile, const fs::path& build_dir, const fs::path& archiso_share,
                const fs::path& assets_dir) {
  Ctx c{sv, profile, assets_dir.empty() ? profile.repo_root / "assets" : assets_dir};
  fs::path profile_dir = build_dir / "profile";
  ensure_empty_dir(profile_dir);
  fs::path source_root = snapshot_source(sv, profile, build_dir);
  copy_tree(archiso_share / "configs/baseline", profile_dir);
  clean_baseline(profile_dir);

  write_profiledef(sv, profile_dir, profile);
  write_packages(profile_dir, profile);
  write_pacman_conf(profile_dir, profile);
  write_system_files(c, profile_dir);
  write_sway_configs(profile_dir, profile, source_root);
  write_skel(sv, c, profile_dir, source_root);
  write_boot(profile_dir, profile);
  return profile_dir;
}

}  // namespace aic
