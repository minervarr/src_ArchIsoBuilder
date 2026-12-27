// Errors of the core. Every failure carries the name of the Python exception class that the original
// implementation raised (FileNotFoundError, RuntimeError, ...), so a front end can report it the same way.
#pragma once

#include <stdexcept>
#include <string>

namespace aic {

class Error : public std::runtime_error {
 public:
  Error(std::string python_class, const std::string& message)
      : std::runtime_error(message), cls_(std::move(python_class)) {}
  const std::string& python_class() const { return cls_; }

 private:
  std::string cls_;
};

inline Error file_not_found(const std::string& m) { return Error("FileNotFoundError", m); }
inline Error runtime_error(const std::string& m) { return Error("RuntimeError", m); }
inline Error value_error(const std::string& m) { return Error("ValueError", m); }
inline Error type_error(const std::string& m) { return Error("TypeError", m); }

// "[Errno 2] No such file or directory: '/x'" with the Python class chosen from errno.
Error os_error(int err, const std::string& path);

}  // namespace aic
