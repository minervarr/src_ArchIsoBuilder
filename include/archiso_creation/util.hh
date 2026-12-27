// Filesystem, hashing and process helpers (port of util.py).
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "archiso_creation/json.hh"
#include "archiso_creation/services.hh"

namespace aic {

std::string human_size(std::uint64_t num);
std::vector<std::string> dedupe(const std::vector<std::string>& items);

// mkdir -p; throws the Python-style OSError.
void make_dirs(const fs::path& path);
// shutil.copy2: content, permission bits and mtime; creates the parent directory.
void copy2(const fs::path& src, const fs::path& dst, std::optional<unsigned> mode = std::nullopt);
// Removes dst if present, then shutil.copytree(src, dst, symlinks=True).
void copy_tree(const fs::path& src, const fs::path& dst);
// Writes UTF-8 text (no newline translation) then chmod(mode).
void write_text(const fs::path& path, const std::string& text, unsigned mode = 0644);
void make_symlink(const std::string& target, const fs::path& link);
void remove_path(const fs::path& path);
void ensure_empty_dir(const fs::path& path);
void chmod_path(const fs::path& path, unsigned mode);

// os.path.expanduser: "~" and "~/..." use HOME (from the host), then the password database.
std::string expand_user(const std::string& path, const Host& host);
// Path.resolve() (non-strict): absolute, symlinks followed, "." and ".." removed.
fs::path resolve(const fs::path& path, const Host& host);

// Commit, branch and dirty state of the repository containing path (only "path" when git fails).
json::Value git_info(Services& sv, const fs::path& path);

// subprocess run printing the command, as util.run did. Throws RuntimeError when check and rc != 0.
CommandResult run_command(Services& sv, const std::vector<std::string>& argv, const CommandOptions& options = {},
                          bool check = true, bool quiet = false);

// Component-wise order, as Python sorts paths.
bool path_less(const fs::path& a, const fs::path& b);
// str(Path(...)): "//" and "/./" collapsed, no trailing slash (".." untouched).
std::string pstr(const fs::path& path);

}  // namespace aic
