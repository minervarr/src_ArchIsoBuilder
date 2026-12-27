#include "archiso_creation/util.hh"

#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>

#include <cerrno>
#include <cstdio>
#include <ostream>

#include "archiso_creation/error.hh"
#include "archiso_creation/pycompat.hh"

namespace aic {

std::string human_size(std::uint64_t num) {
  double value = static_cast<double>(num);
  static const char* const units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
  for (int i = 0; i < 5; ++i) {
    if (value < 1024 || i == 4) {
      if (i == 0) return std::to_string(static_cast<long long>(value)) + " B";
      char b[64];
      std::snprintf(b, sizeof b, "%.1f %s", value, units[i]);
      return b;
    }
    value /= 1024;
  }
  return std::to_string(num) + " B";
}

std::vector<std::string> dedupe(const std::vector<std::string>& items) {
  std::vector<std::string> result;
  for (const auto& item : items) {
    bool seen = false;
    for (const auto& r : result) if (r == item) { seen = true; break; }
    if (!seen) result.push_back(item);
  }
  return result;
}

void make_dirs(const fs::path& path) {
  if (path.empty()) return;
  std::error_code ec;
  fs::create_directories(path, ec);
  if (ec) {
    // create_directories reports an existing non-directory (or an existing component that is a file).
    throw os_error(ec.value() ? ec.value() : EEXIST, path.string());
  }
  struct stat st;
  if (::stat(path.c_str(), &st) != 0) throw os_error(errno, path.string());
  if (!S_ISDIR(st.st_mode)) throw os_error(EEXIST, path.string());
}

void chmod_path(const fs::path& path, unsigned mode) {
  if (::chmod(path.c_str(), static_cast<mode_t>(mode)) != 0) throw os_error(errno, path.string());
}

static void copy_stat(const fs::path& src, const fs::path& dst, bool follow) {
  struct stat st;
  if ((follow ? ::stat(src.c_str(), &st) : ::lstat(src.c_str(), &st)) != 0) throw os_error(errno, src.string());
  struct timespec ts[2] = {st.st_atim, st.st_mtim};
  ::utimensat(AT_FDCWD, dst.c_str(), ts, follow ? 0 : AT_SYMLINK_NOFOLLOW);
  if (follow) chmod_path(dst, st.st_mode & 07777);
}

void copy2(const fs::path& src, const fs::path& dst, std::optional<unsigned> mode) {
  make_dirs(dst.parent_path());
  std::string data = py::read_bytes(src);
  py::write_bytes(dst, data);
  copy_stat(src, dst, true);
  if (mode) chmod_path(dst, *mode);
}

static void rmtree(const fs::path& path) {
  std::error_code ec;
  fs::remove_all(path, ec);
  if (ec) throw os_error(ec.value(), path.string());
}

static void copytree(const fs::path& src, const fs::path& dst) {
  struct stat st;
  if (::stat(src.c_str(), &st) != 0) throw os_error(errno, src.string());
  if (!S_ISDIR(st.st_mode)) throw os_error(ENOTDIR, src.string());
  if (::mkdir(dst.c_str(), 0777) != 0) {
    if (errno == ENOENT) make_dirs(dst); else throw os_error(errno, dst.string());
  }
  std::vector<fs::directory_entry> entries;
  for (const auto& e : fs::directory_iterator(src)) entries.push_back(e);
  for (const auto& e : entries) {
    fs::path from = e.path(), to = dst / from.filename();
    if (e.is_symlink()) {
      std::string target = fs::read_symlink(from).string();
      if (::symlink(target.c_str(), to.c_str()) != 0) throw os_error(errno, to.string());
      copy_stat(from, to, false);
    } else if (e.is_directory()) {
      copytree(from, to);
    } else if (e.is_regular_file()) {
      copy2(from, to);
    }
  }
  copy_stat(src, dst, true);
}

void copy_tree(const fs::path& src, const fs::path& dst) {
  struct stat st;
  if (::stat(dst.c_str(), &st) == 0) rmtree(dst);
  copytree(src, dst);
}

void write_text(const fs::path& path, const std::string& text, unsigned mode) {
  make_dirs(path.parent_path());
  py::write_bytes(path, text);
  chmod_path(path, mode);
}

void make_symlink(const std::string& target, const fs::path& link) {
  make_dirs(link.parent_path());
  struct stat st;
  if (::lstat(link.c_str(), &st) == 0 || ::stat(link.c_str(), &st) == 0) {
    if (::unlink(link.c_str()) != 0) throw os_error(errno, link.string());
  }
  if (::symlink(target.c_str(), link.c_str()) != 0) throw os_error(errno, link.string());
}

void remove_path(const fs::path& path) {
  struct stat st;
  if (::lstat(path.c_str(), &st) != 0) return;
  if (S_ISLNK(st.st_mode)) {
    if (::unlink(path.c_str()) != 0) throw os_error(errno, path.string());
    return;
  }
  if (S_ISREG(st.st_mode)) {
    if (::unlink(path.c_str()) != 0) throw os_error(errno, path.string());
  } else if (S_ISDIR(st.st_mode)) {
    rmtree(path);
  }
}

void ensure_empty_dir(const fs::path& path) {
  struct stat st;
  if (::stat(path.c_str(), &st) == 0 || ::lstat(path.c_str(), &st) == 0) {
    if (S_ISDIR(st.st_mode) && ::lstat(path.c_str(), &st) == 0 && !S_ISLNK(st.st_mode)) rmtree(path);
    else if (::unlink(path.c_str()) != 0) throw os_error(errno, path.string());  // shutil.rmtree would refuse; unreachable in practice
  }
  make_dirs(path);
}

std::string expand_user(const std::string& path, const Host& host) {
  if (path.empty() || path[0] != '~') return path;
  std::size_t i = path.find('/', 1);
  if (i == std::string::npos) i = path.size();
  std::string userhome;
  if (i == 1) {
    auto home = host.getenv("HOME");
    if (home) userhome = *home;
    else {
      struct passwd* pw = ::getpwuid(::getuid());
      if (!pw) return path;
      userhome = pw->pw_dir;
    }
  } else {
    struct passwd* pw = ::getpwnam(path.substr(1, i - 1).c_str());
    if (!pw) return path;
    userhome = pw->pw_dir;
  }
  userhome = py::rstrip_chars(userhome, "/");
  std::string out = userhome + path.substr(i);
  return out.empty() ? "/" : out;
}

fs::path resolve(const fs::path& input, const Host& host) {
  std::string p = input.string();
  if (p.empty()) p = ".";
  if (p[0] != '/') p = host.cwd().string() + "/" + p;
  std::vector<std::string> pending;  // components still to process, reversed
  auto push_components = [&](const std::string& s) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (start <= s.size()) {
      std::size_t slash = s.find('/', start);
      std::string c = s.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
      if (!c.empty()) parts.push_back(c);
      if (slash == std::string::npos) break;
      start = slash + 1;
    }
    for (auto it = parts.rbegin(); it != parts.rend(); ++it) pending.push_back(*it);
  };
  push_components(p);
  std::vector<std::string> done;
  int links = 0;
  while (!pending.empty()) {
    std::string c = pending.back();
    pending.pop_back();
    if (c == ".") continue;
    if (c == "..") { if (!done.empty()) done.pop_back(); continue; }
    std::string candidate = "/";
    for (const auto& d : done) candidate += d + "/";
    candidate += c;
    struct stat st;
    if (::lstat(candidate.c_str(), &st) == 0 && S_ISLNK(st.st_mode)) {
      if (++links > 40) throw os_error(ELOOP, input.string());
      char buf[4096];
      ssize_t n = ::readlink(candidate.c_str(), buf, sizeof buf);
      if (n < 0) throw os_error(errno, candidate);
      std::string target(buf, static_cast<std::size_t>(n));
      if (!target.empty() && target[0] == '/') done.clear();
      push_components(target);
    } else {
      done.push_back(c);
    }
  }
  std::string out = "/";
  for (std::size_t i = 0; i < done.size(); ++i) out += (i ? "/" : "") + done[i];
  return out;
}

json::Value git_info(Services& sv, const fs::path& path) {
  json::Value info = json::Value::object();
  info.set("path", json::Value::string(path.string()));
  auto git = [&](const std::vector<std::string>& args) -> std::optional<std::string> {
    std::vector<std::string> argv = {"git", "-C", path.string()};
    argv.insert(argv.end(), args.begin(), args.end());
    CommandResult r;
    try {
      r = sv.runner.run(argv, CommandOptions{});
    } catch (const Error& e) {
      if (e.python_class() == "FileNotFoundError" || e.python_class() == "PermissionError" ||
          e.python_class() == "OSError")
        return std::nullopt;
      throw;
    }
    if (r.returncode != 0) return std::nullopt;
    return r.out;
  };
  auto commit = git({"rev-parse", "HEAD"});
  if (!commit) return info;
  auto branch = git({"rev-parse", "--abbrev-ref", "HEAD"});
  if (!branch) return info;
  auto status = git({"status", "--porcelain"});
  if (!status) return info;
  auto top = git({"rev-parse", "--show-toplevel"});
  if (!top) return info;
  info.set("commit", json::Value::string(py::strip(*commit)));
  info.set("branch", json::Value::string(py::strip(*branch)));
  info.set("dirty", json::Value::boolean(!py::strip(*status).empty()));
  json::Value files = json::Value::array();
  for (const auto& line : py::splitlines(*status))
    if (!py::strip(line).empty()) files.push(json::Value::string(line));
  info.set("dirty_files", std::move(files));
  info.set("top_level", json::Value::string(py::strip(*top)));
  return info;
}

CommandResult run_command(Services& sv, const std::vector<std::string>& argv, const CommandOptions& options,
                          bool check, bool quiet) {
  std::string printable = py::join(argv, " ");
  if (!quiet) sv.out << "$ " << printable << '\n';
  CommandResult r = sv.runner.run(argv, options);
  if (!quiet && !r.out.empty()) sv.out << r.out;
  if (!quiet && !r.err.empty()) sv.err << r.err;
  if (check && r.returncode != 0)
    throw runtime_error("command failed (" + std::to_string(r.returncode) + "): " + printable);
  return r;
}

bool path_less(const fs::path& a, const fs::path& b) { return a.compare(b) < 0; }

std::string pstr(const fs::path& path) {
  const std::string s = path.string();
  if (s.empty()) return ".";
  std::string out = s[0] == '/' ? "/" : "";
  bool first = true;
  std::size_t start = 0;
  while (start <= s.size()) {
    std::size_t slash = s.find('/', start);
    std::string c = s.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
    if (!c.empty() && c != ".") {
      if (!first) out += '/';
      out += c;
      first = false;
    }
    if (slash == std::string::npos) break;
    start = slash + 1;
  }
  return out.empty() ? "." : out;
}

}  // namespace aic
