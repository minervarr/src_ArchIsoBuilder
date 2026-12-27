#include "archiso_creation/build.hh"

#include <fnmatch.h>
#include <sys/stat.h>

#include <algorithm>
#include <fstream>
#include <ostream>

#include "archiso_creation/error.hh"
#include "archiso_creation/json.hh"
#include "archiso_creation/pycompat.hh"
#include "archiso_creation/sha256.hh"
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

fs::path bin_dir_of(const fs::path& root) { return is_dir(root / "usr/bin") ? root / "usr/bin" : root / "bin"; }

}  // namespace

const std::vector<std::string>& toolchain_binaries() {
  static const std::vector<std::string> v = {"mkarchiso", "xorriso", "mksquashfs", "mkfs.fat", "mcopy", "mmd"};
  return v;
}

fs::path find_toolchain(const Host& host, const fs::path& repo_root, const std::optional<std::string>& override_path,
                        const std::vector<fs::path>& system_candidates) {
  std::vector<fs::path> candidates;
  if (override_path && !override_path->empty()) {
    std::string expanded = expand_user(*override_path, host);
    if (!expanded.empty() && expanded[0] == '~') throw runtime_error("Could not determine home directory.");
    candidates.push_back(expanded);
  }
  candidates.push_back(repo_root / "build/toolchain");
  for (const auto& c : system_candidates) candidates.push_back(c);
  for (const auto& raw : candidates) {
    fs::path candidate = resolve(raw, host);
    if (is_file(bin_dir_of(candidate) / "mkarchiso")) return candidate;
  }
  throw file_not_found(
      "mkarchiso not found. Install archiso (sudo pacman -S archiso) or keep a rootless toolchain under "
      "build/toolchain.");
}

Env toolchain_env(const Host& host, const fs::path& root) {
  Env env = host.environ();
  fs::path bin_dir = bin_dir_of(root);
  std::vector<std::string> lib_dirs;
  for (const char* rel : {"usr/lib", "usr/lib64"})
    if (is_dir(root / rel)) lib_dirs.push_back(pstr(root / rel));
  auto get = [&](const char* k) { auto it = env.find(k); return it == env.end() ? std::string() : it->second; };
  env["PATH"] = pstr(bin_dir) + ":" + get("PATH");
  if (!lib_dirs.empty()) {
    lib_dirs.push_back(get("LD_LIBRARY_PATH"));
    env["LD_LIBRARY_PATH"] = py::rstrip_chars(py::join(lib_dirs, ":"), ":");
  }
  env.emplace("LC_ALL", "C.UTF-8");
  return env;
}

fs::path toolchain_share(const fs::path& root, const fs::path& fallback_share) {
  for (const fs::path& candidate : {root / "usr/share/archiso", fallback_share})
    if (is_dir(candidate / "configs/baseline")) return candidate;
  throw file_not_found("archiso share directory (configs/baseline) not found");
}

std::vector<std::pair<std::string, std::string>> toolchain_version(Services& sv, const Env& env) {
  std::vector<std::pair<std::string, std::string>> versions;
  for (const char* name : {"mkarchiso", "xorriso", "mksquashfs"}) {
    CommandOptions opt;
    opt.env = &env;
    CommandResult r = sv.runner.run({std::string(name), std::string("--version")}, opt);
    std::vector<std::string> lines = py::splitlines(py::strip(!r.out.empty() ? r.out : r.err));
    versions.emplace_back(name, lines.empty() ? "unknown" : lines.front());
  }
  return versions;
}

namespace {

// Splits a byte stream into lines the way a text-mode pipe does: \n, \r\n and \r all end a line, and the
// line is delivered with a single "\n".
class LineSplitter {
 public:
  template <class F>
  void feed(std::string_view chunk, F&& emit) {
    for (char c : chunk) {
      if (pending_cr_) {
        pending_cr_ = false;
        if (c == '\n') continue;
      }
      if (c == '\r') { buf_ += '\n'; emit(buf_); buf_.clear(); pending_cr_ = true; }
      else if (c == '\n') { buf_ += '\n'; emit(buf_); buf_.clear(); }
      else buf_ += c;
    }
  }
  template <class F>
  void finish(F&& emit) {
    if (!buf_.empty()) { emit(buf_); buf_.clear(); }
  }

 private:
  std::string buf_;
  bool pending_cr_ = false;
};

}  // namespace

int stream_command(Services& sv, const std::vector<std::string>& argv, const Env& env, const fs::path& log_path) {
  make_dirs(log_path.parent_path());
  std::string printable = py::join(argv, " ");
  sv.out << "$ " << printable << std::endl;
  std::ofstream log(log_path, std::ios::binary | std::ios::trunc);
  if (!log) throw os_error(errno ? errno : EIO, pstr(log_path));
  log << "$ " << printable << '\n';
  log.flush();
  LineSplitter splitter;
  auto emit = [&](const std::string& line) {
    sv.out << line << std::flush;
    log << line;
    log.flush();
  };
  int rc = sv.runner.stream(argv, &env, [&](std::string_view chunk) { splitter.feed(chunk, emit); });
  splitter.finish(emit);
  return rc;
}

fs::path build_iso(Services& sv, const Profile& profile, const fs::path& profile_dir, const fs::path& build_dir,
                   const fs::path& out_dir, const fs::path& toolchain) {
  Env env = toolchain_env(sv.host, toolchain);
  make_dirs(out_dir);
  fs::path work_dir = build_dir / "work";
  make_dirs(work_dir);
  fs::path log_path = build_dir / "logs/mkarchiso.log";

  auto mkarchiso = sv.host.which("mkarchiso", env["PATH"]);
  if (!mkarchiso) throw file_not_found("mkarchiso not found in the toolchain PATH");

  std::vector<std::string> argv = {*mkarchiso, "-v", "-w", pstr(work_dir), "-o", pstr(out_dir), pstr(profile_dir)};
  int rc = stream_command(sv, argv, env, log_path);
  if (rc != 0)
    throw runtime_error("mkarchiso failed (" + std::to_string(rc) + "); log: " + pstr(log_path));

  const std::string pattern = profile.iso_name + "-*-x86_64.iso";
  std::vector<std::pair<std::pair<long long, long long>, fs::path>> candidates;
  {
    std::error_code ec;
    fs::directory_iterator it(out_dir, ec);
    if (!ec) {
      for (const auto& e : it) {
        std::string name = e.path().filename().string();
        if (::fnmatch(pattern.c_str(), name.c_str(), 0) != 0) continue;
        struct stat st;
        if (::stat(e.path().c_str(), &st) != 0) continue;
        candidates.push_back({{static_cast<long long>(st.st_mtim.tv_sec), static_cast<long long>(st.st_mtim.tv_nsec)}, e.path()});
      }
    }
  }
  if (candidates.empty()) throw file_not_found("mkarchiso finished but no ISO was found in " + pstr(out_dir));
  std::sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) {
    if (a.first != b.first) return a.first < b.first;
    return a.second.filename().string() < b.second.filename().string();
  });
  fs::path iso = candidates.back().second;
  const std::string iso_name = iso.filename().string();

  std::string digest = sha256_file(iso);
  py::write_bytes(iso.string() + ".sha256", digest + "  " + iso_name + "\n");

  json::Value source_manifest = json::Value::object();
  fs::path source_manifest_path = build_dir / "source/MANIFEST.json";
  if (is_file(source_manifest_path)) source_manifest = json::parse(py::read_text(source_manifest_path));

  json::Value manifest = json::Value::object();
  manifest.set("profile", json::Value::string(profile.name));
  manifest.set("iso", json::Value::string(iso_name));
  manifest.set("iso_path", json::Value::string(pstr(iso)));
  manifest.set("sha256", json::Value::string(digest));
  manifest.set("size", json::Value::integer(static_cast<long long>(fs::file_size(iso))));
  manifest.set("created", json::Value::string(sv.host.now().isoformat_seconds()));
  json::Value machines = json::Value::array();
  for (const auto& machine : profile.machines) {
    json::Value m = json::Value::object();
    m.set("name", json::Value::string(machine.name));
    m.set("title", json::Value::string(machine.title));
    m.set("kernel_params", json::Value::array_of(machine.kernel_params));
    m.set("packages", json::Value::array_of(machine.packages));
    machines.push(std::move(m));
  }
  manifest.set("machines", std::move(machines));
  manifest.set("packages", json::Value::array_of(profile.packages));
  manifest.set("source", std::move(source_manifest));
  json::Value toolchain_info = json::Value::object();
  toolchain_info.set("root", json::Value::string(pstr(toolchain)));
  json::Value versions = json::Value::object();
  for (const auto& kv : toolchain_version(sv, env)) versions.set(kv.first, json::Value::string(kv.second));
  toolchain_info.set("versions", std::move(versions));
  manifest.set("toolchain", std::move(toolchain_info));
  py::write_bytes(iso.string() + ".json", json::dumps(manifest, 2) + "\n");
  return iso;
}

void check_free_space(Services& sv, const fs::path& build_dir, const fs::path& out_dir, unsigned minimum_gib) {
  std::uint64_t free = std::min(sv.host.free_bytes(build_dir), sv.host.free_bytes(out_dir));
  if (free < static_cast<std::uint64_t>(minimum_gib) * 1024ULL * 1024ULL * 1024ULL)
    throw runtime_error("not enough free space: " + human_size(free) + " available, need at least " +
                        std::to_string(minimum_gib) + " GiB");
}

}  // namespace aic
