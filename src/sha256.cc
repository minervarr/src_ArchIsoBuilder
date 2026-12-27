#include "archiso_creation/sha256.hh"

#include <cerrno>

#include "arc/sha256.hh"
#include "archiso_creation/error.hh"

namespace aic {

// The implementation lives in src_ArchiveEngine (arc::sha256*, hardware SHA instructions when the CPU has them).
std::string sha256_hex(const std::string& data) { return arc::sha256_hex(data); }

std::string sha256_file(const std::filesystem::path& path) {
  const int saved = errno;
  errno = 0;
  auto r = arc::sha256_file_hex(path.string());
  if (!r) throw os_error(errno ? errno : (saved ? saved : ENOENT), path.string());
  return r.take();
}

}  // namespace aic
