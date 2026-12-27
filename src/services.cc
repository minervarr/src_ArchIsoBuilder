#include "archiso_creation/services.hh"

#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <iostream>

#include "archiso_creation/error.hh"
#include "archiso_creation/pycompat.hh"

extern char** environ;

namespace aic {

// ---------------------------------------------------------------- Timestamp

std::string Timestamp::date_dotted() const {
  char b[32];
  std::snprintf(b, sizeof b, "%04d.%02d.%02d", year, month, day);
  return b;
}

std::string Timestamp::compact() const {
  char b[32];
  std::snprintf(b, sizeof b, "%04d%02d%02dT%02d%02d%02d", year, month, day, hour, minute, second);
  return b;
}

std::string Timestamp::isoformat_seconds() const {
  char b[48];
  int off = utc_offset_seconds;
  char sign = off < 0 ? '-' : '+';
  if (off < 0) off = -off;
  int hh = off / 3600, mm = (off % 3600) / 60, ss = off % 60;
  int n = std::snprintf(b, sizeof b, "%04d-%02d-%02dT%02d:%02d:%02d%c%02d:%02d", year, month, day, hour, minute,
                        second, sign, hh, mm);
  std::string out(b, static_cast<std::size_t>(n));
  if (ss) { std::snprintf(b, sizeof b, ":%02d", ss); out += b; }
  return out;
}

// ---------------------------------------------------------------- Host

std::optional<std::string> Host::getenv(const std::string& name) const {
  Env e = environ();
  auto it = e.find(name);
  if (it == e.end()) return std::nullopt;
  return it->second;
}

namespace {

bool access_check(const std::string& fn) {
  struct stat st;
  if (::stat(fn.c_str(), &st) != 0) return false;
  if (::access(fn.c_str(), X_OK) != 0) return false;
  return !S_ISDIR(st.st_mode);
}

}  // namespace

std::optional<std::string> which_in_path(const std::string& name, const std::string& path) {
  if (name.find('/') != std::string::npos) {
    if (access_check(name)) return name;
    return std::nullopt;
  }
  if (path.empty()) return std::nullopt;
  std::vector<std::string> seen;
  std::size_t start = 0;
  for (;;) {
    std::size_t colon = path.find(':', start);
    std::string dir = path.substr(start, colon == std::string::npos ? std::string::npos : colon - start);
    bool dup = false;
    for (const auto& s : seen) if (s == dir) dup = true;
    if (!dup) {
      seen.push_back(dir);
      std::string candidate = dir.empty() ? name : (dir.back() == '/' ? dir + name : dir + "/" + name);
      if (access_check(candidate)) return candidate;
    }
    if (colon == std::string::npos) break;
    start = colon + 1;
  }
  return std::nullopt;
}

namespace {

class RealHost final : public Host {
 public:
  Env environ() const override {
    Env e;
    for (char** p = ::environ; p && *p; ++p) {
      const char* eq = std::strchr(*p, '=');
      if (!eq) continue;
      e[std::string(*p, static_cast<std::size_t>(eq - *p))] = eq + 1;
    }
    return e;
  }
  std::optional<std::string> getenv(const std::string& name) const override {
    const char* v = std::getenv(name.c_str());
    if (!v) return std::nullopt;
    return std::string(v);
  }
  std::optional<std::string> which(const std::string& name, const std::optional<std::string>& path) const override {
    if (path) return which_in_path(name, *path);
    auto p = getenv("PATH");
    return which_in_path(name, p ? *p : std::string("/bin:/usr/bin"));
  }
  unsigned euid() const override { return ::geteuid(); }
  std::uint64_t free_bytes(const fs::path& path) const override {
    struct statvfs sv;
    if (::statvfs(path.c_str(), &sv) != 0) throw os_error(errno, path.string());
    return static_cast<std::uint64_t>(sv.f_bavail) * static_cast<std::uint64_t>(sv.f_frsize);
  }
  fs::path cwd() const override {
    std::error_code ec;
    fs::path p = fs::current_path(ec);
    if (ec) throw os_error(ec.value(), ".");
    return p;
  }
  Timestamp now() const override {
    std::time_t t = std::time(nullptr);
    struct tm tmv;
    localtime_r(&t, &tmv);
    Timestamp ts;
    ts.year = tmv.tm_year + 1900; ts.month = tmv.tm_mon + 1; ts.day = tmv.tm_mday;
    ts.hour = tmv.tm_hour; ts.minute = tmv.tm_min; ts.second = tmv.tm_sec;
    ts.utc_offset_seconds = static_cast<int>(tmv.tm_gmtoff);
    return ts;
  }
  bool is_block_device(const fs::path& path) const override {
    struct stat st;
    if (::stat(path.c_str(), &st) != 0) throw os_error(errno, path.string());
    return S_ISBLK(st.st_mode);
  }
};

// ---------------------------------------------------------------- process spawning

struct Child {
  pid_t pid = -1;
  int out_fd = -1;
  int err_fd = -1;
};

enum class Mode { Capture, Merge, Inherit };

std::string lookup_path(const Env* env) {
  if (env) {
    auto it = env->find("PATH");
    if (it != env->end()) return it->second;
    return "/bin:/usr/bin";
  }
  const char* p = std::getenv("PATH");
  return p ? p : "/bin:/usr/bin";
}

Child spawn(const std::vector<std::string>& argv, const Env* env, const std::optional<fs::path>& cwd, Mode mode) {
  if (argv.empty()) throw value_error("empty command");
  std::vector<std::string> envstore;
  if (env) {
    for (const auto& kv : *env) envstore.push_back(kv.first + "=" + kv.second);
  }
  std::vector<char*> envp;
  for (auto& s : envstore) envp.push_back(s.data());
  envp.push_back(nullptr);
  std::vector<std::string> argstore = argv;
  std::vector<char*> argp;
  for (auto& s : argstore) argp.push_back(s.data());
  argp.push_back(nullptr);

  std::vector<std::string> candidates;
  if (argv[0].find('/') != std::string::npos) {
    candidates.push_back(argv[0]);
  } else {
    std::string path = lookup_path(env);
    std::size_t start = 0;
    for (;;) {
      std::size_t colon = path.find(':', start);
      std::string dir = path.substr(start, colon == std::string::npos ? std::string::npos : colon - start);
      candidates.push_back((dir.empty() ? "." : dir) + "/" + argv[0]);
      if (colon == std::string::npos) break;
      start = colon + 1;
    }
  }

  int errpipe[2], outpipe[2] = {-1, -1}, errout[2] = {-1, -1};
  if (::pipe2(errpipe, O_CLOEXEC) != 0) throw os_error(errno, argv[0]);
  if (mode != Mode::Inherit && ::pipe2(outpipe, O_CLOEXEC) != 0) throw os_error(errno, argv[0]);
  if (mode == Mode::Capture && ::pipe2(errout, O_CLOEXEC) != 0) throw os_error(errno, argv[0]);

  std::string cwd_s = cwd ? cwd->string() : "";
  pid_t pid = ::fork();
  if (pid < 0) throw os_error(errno, argv[0]);
  if (pid == 0) {
    if (mode != Mode::Inherit) {
      ::dup2(outpipe[1], 1);
      ::dup2(mode == Mode::Merge ? outpipe[1] : errout[1], 2);
      int devnull = ::open("/dev/null", O_RDONLY);
      if (devnull >= 0) ::dup2(devnull, 0);
    }
    auto report = [&](char what, int e) {
      char buf[1 + sizeof(int)];
      buf[0] = what;
      std::memcpy(buf + 1, &e, sizeof(int));
      ssize_t w = ::write(errpipe[1], buf, sizeof buf);
      (void)w;
      ::_exit(127);
    };
    if (cwd && ::chdir(cwd_s.c_str()) != 0) report('c', errno);
    int last = ENOENT;
    for (const auto& cand : candidates) {
      if (env) ::execve(cand.c_str(), argp.data(), envp.data());
      else ::execv(cand.c_str(), argp.data());
      if (errno != ENOENT && errno != ENOTDIR) last = errno;
      else if (last == ENOENT) last = errno;
    }
    report('e', last);
  }
  ::close(errpipe[1]);
  if (mode != Mode::Inherit) ::close(outpipe[1]);
  if (mode == Mode::Capture) ::close(errout[1]);
  char buf[1 + sizeof(int)];
  ssize_t got;
  do { got = ::read(errpipe[0], buf, sizeof buf); } while (got < 0 && errno == EINTR);
  ::close(errpipe[0]);
  if (got > 0) {
    int e;
    std::memcpy(&e, buf + 1, sizeof(int));
    int status;
    ::waitpid(pid, &status, 0);
    if (mode != Mode::Inherit) ::close(outpipe[0]);
    if (mode == Mode::Capture) ::close(errout[0]);
    throw os_error(e, buf[0] == 'c' ? cwd_s : argv[0]);
  }
  Child c;
  c.pid = pid;
  c.out_fd = mode == Mode::Inherit ? -1 : outpipe[0];
  c.err_fd = mode == Mode::Capture ? errout[0] : -1;
  return c;
}

int wait_child(pid_t pid) {
  int status = 0;
  while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
  if (WIFEXITED(status)) return WEXITSTATUS(status);
  if (WIFSIGNALED(status)) return -WTERMSIG(status);
  return -1;
}

class RealRunner final : public CommandRunner {
 public:
  CommandResult run(const std::vector<std::string>& argv, const CommandOptions& options) override {
    Child c = spawn(argv, options.env, options.cwd, options.capture ? Mode::Capture : Mode::Inherit);
    CommandResult res;
    if (options.capture) {
      pollfd fds[2] = {{c.out_fd, POLLIN, 0}, {c.err_fd, POLLIN, 0}};
      std::string* sinks[2] = {&res.out, &res.err};
      int open = 2;
      char buf[8192];
      while (open > 0) {
        if (::poll(fds, 2, -1) < 0) { if (errno == EINTR) continue; break; }
        for (int k = 0; k < 2; ++k) {
          if (fds[k].fd < 0) continue;
          if (fds[k].revents & (POLLIN | POLLHUP | POLLERR)) {
            ssize_t n = ::read(fds[k].fd, buf, sizeof buf);
            if (n > 0) sinks[k]->append(buf, static_cast<std::size_t>(n));
            else if (n == 0 || (n < 0 && errno != EINTR)) { ::close(fds[k].fd); fds[k].fd = -1; --open; }
          }
        }
      }
      res.out = py::universal_newlines(res.out);
      res.err = py::universal_newlines(res.err);
    }
    res.returncode = wait_child(c.pid);
    return res;
  }

  int stream(const std::vector<std::string>& argv, const Env* env,
             const std::function<void(std::string_view)>& on_chunk) override {
    Child c = spawn(argv, env, std::nullopt, Mode::Merge);
    char buf[8192];
    for (;;) {
      ssize_t n = ::read(c.out_fd, buf, sizeof buf);
      if (n > 0) on_chunk(std::string_view(buf, static_cast<std::size_t>(n)));
      else if (n == 0 || errno != EINTR) break;
    }
    ::close(c.out_fd);
    return wait_child(c.pid);
  }
};

}  // namespace

CommandRunner& real_runner() {
  static RealRunner r;
  return r;
}

Host& real_host() {
  static RealHost h;
  return h;
}

Services real_services() { return Services{real_runner(), real_host(), std::cout, std::cerr, std::cin}; }

}  // namespace aic
