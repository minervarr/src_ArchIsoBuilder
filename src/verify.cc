#include "archiso_creation/verify.hh"

#include <sys/stat.h>

#include <algorithm>

#include "archiso_creation/build.hh"
#include "archiso_creation/error.hh"
#include "archiso_creation/pycompat.hh"
#include "archiso_creation/util.hh"

namespace aic {

namespace {

bool is_file(const fs::path& p) {
  std::error_code ec;
  return fs::is_regular_file(p, ec);
}

void xorriso_extract(Services& sv, const fs::path& iso, const std::string& xorriso, const Env& env,
                     const std::string& src, const fs::path& dst) {
  make_dirs(dst.parent_path());
  CommandOptions opt;
  opt.env = &env;
  CommandResult r = sv.runner.run({xorriso, "-osirrox", "on", "-indev", pstr(iso), "-extract", src, pstr(dst)}, opt);
  if (r.returncode) throw runtime_error("xorriso extract " + src + ": " + py::strip(r.err));
}

}  // namespace

VerifyResult verify_iso(Services& sv, const fs::path& iso_in, const fs::path& verify_dir_in,
                        const std::optional<std::string>& toolchain_override,
                        const std::optional<fs::path>& repo_root) {
  VerifyResult res;
  res.verify_dir = verify_dir_in;
  fs::path iso = resolve(iso_in, sv.host);
  std::vector<std::string>& notes = res.notes;
  std::vector<std::string>& errors = res.errors;

  if (!is_file(iso)) {
    errors.push_back("ISO not found: " + pstr(iso));
    return res;
  }

  fs::path root = find_toolchain(sv.host, repo_root ? *repo_root : sv.host.cwd(), toolchain_override);
  Env env = toolchain_env(sv.host, root);
  auto xorriso = sv.host.which("xorriso", env["PATH"]);
  auto unsquashfs = sv.host.which("unsquashfs", env["PATH"]);
  if (!xorriso || !unsquashfs) {
    errors.push_back("xorriso or unsquashfs missing in the toolchain");
    return res;
  }

  fs::path verify_dir = verify_dir_in;
  {
    std::error_code ec;
    if (fs::exists(verify_dir, ec)) {
      std::string stamp = sv.host.now().compact();
      verify_dir = verify_dir.parent_path() / (verify_dir.filename().string() + "-" + stamp);
    }
  }
  res.verify_dir = verify_dir;
  {
    std::error_code ec;
    if (fs::exists(verify_dir, ec)) throw os_error(EEXIST, pstr(verify_dir));
  }
  make_dirs(verify_dir);

  fs::path sfs = verify_dir / "airootfs.sfs";
  xorriso_extract(sv, iso, *xorriso, env, "/arch/x86_64/airootfs.sfs", sfs);
  for (const auto& item : std::vector<std::pair<std::string, std::string>>{
           {"/loader", "loader"},
           {"/EFI/BOOT/BOOTx64.EFI", "EFI/BOOT/BOOTx64.EFI"},
           {"/arch/boot/x86_64", "arch/boot/x86_64"}})
    xorriso_extract(sv, iso, *xorriso, env, item.first, verify_dir / item.second);

  fs::path squash = verify_dir / "root";
  CommandOptions opt;
  opt.env = &env;
  CommandResult r = sv.runner.run({*unsquashfs, "-no-xattrs", "-d", pstr(squash), pstr(sfs)}, opt);
  if (r.returncode) {
    errors.clear();
    errors.push_back("unsquashfs failed: " + py::strip(r.err));
    return res;
  }

  auto exists_or_link = [](const fs::path& p) {
    std::error_code ec;
    return fs::exists(p, ec) || fs::is_symlink(p, ec);
  };
  auto must_exist = [&](const std::string& rel, const std::string& description) {
    if (exists_or_link(squash / rel)) notes.push_back("ok    " + description + ": " + rel);
    else errors.push_back("missing " + description + ": " + rel);
  };
  auto must_contain = [&](const std::string& rel, const std::string& needle, const std::string& description) {
    std::string text;
    try {
      text = py::read_text_ignore(squash / rel);
    } catch (const Error& exc) {
      errors.push_back("cannot read " + rel + ": " + exc.what());
      return;
    }
    if (text.find(needle) != std::string::npos) notes.push_back("ok    " + description);
    else errors.push_back(description + ": '" + needle + "' not found in " + rel);
  };

  must_exist("etc/passwd", "live user database");
  must_contain("etc/passwd", "live:", "live user entry");
  must_contain("etc/shadow", "root:!", "root password locked");
  must_contain("etc/sudoers.d/10-live", "NOPASSWD", "passwordless sudo");
  must_exist("usr/bin/badged", "polkit agent");
  must_exist("usr/local/bin/minerva-session", "session launcher");
  must_exist("etc/minerva/sway/lenovo.conf", "Lenovo sway layout");
  must_exist("etc/minerva/sway/acer.conf", "Acer sway layout");
  must_exist("home/live/.bash_profile", "live home skeleton");
  must_exist("home/live/.config/waybar/clock-iso", "waybar clock binary");
  must_exist("home/live/.config/fcitx5/start.bash", "fcitx5 starter");
  must_exist("home/live/.mozilla/firefox/minerva.default/user.js", "Firefox profile");
  must_exist("etc/systemd/system/multi-user.target.wants/NetworkManager.service", "NetworkManager enabled");
  must_exist("etc/systemd/user/sockets.target.wants/pipewire.socket", "PipeWire user socket");
  must_exist("etc/pacman.conf", "live pacman config");

  std::vector<std::string> hooks;
  {
    std::error_code ec;
    fs::path dir = squash / "etc/pacman.d/hooks";
    if (fs::is_directory(dir, ec)) {
      for (const auto& e : fs::directory_iterator(dir)) {
        std::string n = e.path().filename().string();
        if (n.size() >= 5 && n.compare(n.size() - 5, 5, ".hook") == 0) hooks.push_back(n);
      }
      std::sort(hooks.begin(), hooks.end());
    }
  }
  if (!hooks.empty()) errors.push_back("build-only pacman hooks still present: " + py::repr_list(hooks));
  else notes.push_back("ok    build-only pacman hooks removed");

  for (const char* rel : {"etc/sudoers.d/10-live", "usr/bin/badged"}) {
    fs::path path = squash / rel;
    if (is_file(path)) {
      struct stat st;
      if (::stat(path.c_str(), &st) != 0) throw os_error(errno, pstr(path));
      unsigned mode = st.st_mode & 07777;
      std::string r_ = rel;
      unsigned expected = r_.size() >= 7 && r_.compare(r_.size() - 7, 7, "10-live") == 0 ? 0440 : 0755;
      if (mode == expected) notes.push_back("ok    mode " + py::oct(mode) + " " + r_);
      else errors.push_back("mode " + py::oct(mode) + " for " + r_ + ", expected " + py::oct(expected));
    }
  }

  // Boot artifacts are outside the squashfs.
  for (const char* rel : {"EFI/BOOT/BOOTx64.EFI", "loader/loader.conf", "arch/boot/x86_64/vmlinuz-linux",
                          "arch/boot/x86_64/initramfs-linux.img"}) {
    if (exists_or_link(verify_dir / rel) && [&] { std::error_code ec; return fs::exists(verify_dir / rel, ec); }())
      notes.push_back(std::string("ok    ISO file: ") + rel);
    else
      errors.push_back(std::string("missing ISO file: ") + rel);
  }

  {
    std::vector<fs::path> entries;
    std::error_code ec;
    fs::path dir = verify_dir / "loader/entries";
    if (fs::is_directory(dir, ec)) {
      for (const auto& e : fs::directory_iterator(dir)) {
        std::string n = e.path().filename().string();
        if (n.size() >= 5 && n.compare(n.size() - 5, 5, ".conf") == 0) entries.push_back(e.path());
      }
      std::sort(entries.begin(), entries.end(), path_less);
    }
    for (const auto& entry : entries) {
      std::string text = py::read_text_ignore(entry);
      if (text.find("minerva.machine=") != std::string::npos)
        notes.push_back("ok    boot entry: " + entry.filename().string());
      else
        errors.push_back("boot entry lacks minerva.machine: " + entry.filename().string());
    }
  }
  return res;
}

}  // namespace aic
