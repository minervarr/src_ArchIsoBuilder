// Everything that touches the real system goes through these small interfaces, so a test can fake it:
//   CommandRunner  run / stream an external program (mkarchiso, xorriso, bash -n, git, lsblk, dd, ...)
//   Host           environment, PATH lookup, euid, free disk space, clock, working directory, block devices
//   Services       the two above plus the three text streams (what Python printed / read from the terminal)
// Writing the rendered profile uses std::filesystem directly: that is what the rendering tests inspect.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aic {

namespace fs = std::filesystem;
using Env = std::map<std::string, std::string>;

struct CommandResult {
  int returncode = 0;
  std::string out;  // text mode: universal newlines already applied
  std::string err;
};

struct CommandOptions {
  std::optional<fs::path> cwd;
  const Env* env = nullptr;  // null = inherit; the program is looked up in this PATH (as Python does)
  bool capture = true;       // false = the child inherits stdin/stdout/stderr (subprocess.run(cmd))
};

class CommandRunner {
 public:
  virtual ~CommandRunner() = default;
  // Runs to completion. Throws Error("FileNotFoundError", ...) etc. when the program cannot be started.
  virtual CommandResult run(const std::vector<std::string>& argv, const CommandOptions& options) = 0;
  // Runs with stdout and stderr merged; every raw chunk read is passed to on_chunk. Returns the exit code
  // (negative signal number when killed, like Popen.returncode).
  virtual int stream(const std::vector<std::string>& argv, const Env* env,
                     const std::function<void(std::string_view)>& on_chunk) = 0;
};

struct Timestamp {
  int year = 1970, month = 1, day = 1, hour = 0, minute = 0, second = 0;
  int utc_offset_seconds = 0;
  std::string date_dotted() const;       // strftime("%Y.%m.%d")
  std::string compact() const;           // strftime("%Y%m%dT%H%M%S")
  std::string isoformat_seconds() const;  // datetime.now().astimezone().isoformat(timespec="seconds")
};

class Host {
 public:
  virtual ~Host() = default;
  virtual Env environ() const = 0;
  virtual std::optional<std::string> getenv(const std::string& name) const;
  // shutil.which(name, path=path); path unset = the PATH of environ().
  virtual std::optional<std::string> which(const std::string& name, const std::optional<std::string>& path) const = 0;
  virtual unsigned euid() const = 0;
  virtual std::uint64_t free_bytes(const fs::path& path) const = 0;
  virtual fs::path cwd() const = 0;
  virtual Timestamp now() const = 0;
  // S_ISBLK(stat(path).st_mode); throws the OSError of a failing stat.
  virtual bool is_block_device(const fs::path& path) const = 0;
};

struct Services {
  CommandRunner& runner;
  Host& host;
  std::ostream& out;
  std::ostream& err;
  std::istream& in;
};

// The real implementations (process-wide objects, std::cout/cerr/cin).
Services real_services();
CommandRunner& real_runner();
Host& real_host();

// Pure helper shared by the real host and by test doubles: the logic of shutil.which.
std::optional<std::string> which_in_path(const std::string& name, const std::string& path);

}  // namespace aic
