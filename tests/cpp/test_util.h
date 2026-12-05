#pragma once

#include <filesystem>
#include <fstream>
#include <string>

#include <cstdio>
#include <cstdlib>
#include <unistd.h>

namespace pyintest {

// Active even when NDEBUG strips plain asserts from the build.
inline int check_count = 0;

}  // namespace pyintest

#define CHECK(cond)                                                            \
  do {                                                                        \
    ++::pyintest::check_count;                                                \
    if (!(cond)) {                                                            \
      std::fprintf(stderr, "FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
      std::abort();                                                           \
    }                                                                         \
  } while (0)

namespace pyintest {

inline bool contains(const std::string& haystack, const std::string& needle) {
  return haystack.find(needle) != std::string::npos;
}

// Runs fn, expects it to throw std::exception, and returns what() for message
// checks. Aborts the binary when nothing was thrown.
template <typename Fn>
std::string error_message(Fn&& fn) {
  try {
    (void)fn();
  } catch (const std::exception& error) {
    return error.what();
  }
  std::fprintf(stderr, "FAILED: expected an exception from the call\n");
  std::abort();
}

// Unique scratch directory removed on destruction; never assume a shared tmp
// name across concurrent test binaries.
class TempDir {
 public:
  explicit TempDir(const std::string& tag)
      : root_(std::filesystem::temp_directory_path() /
              ("pyinframe_cpp_" + std::to_string(static_cast<long>(::getpid())) + "_" + tag)) {
    std::error_code ignored;
    std::filesystem::remove_all(root_, ignored);
    std::filesystem::create_directories(root_);
  }

  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;

  ~TempDir() {
    std::error_code ignored;
    std::filesystem::remove_all(root_, ignored);
  }

  const std::filesystem::path& path() const { return root_; }

 private:
  std::filesystem::path root_;
};

inline void write_file(const std::filesystem::path& path, const std::string& data) {
  std::ofstream stream(path, std::ios::binary | std::ios::trunc);
  stream.write(data.data(), static_cast<std::streamsize>(data.size()));
  stream.close();
  if (stream.fail()) {
    std::fprintf(stderr, "FAILED: cannot write temp file %s\n", path.string().c_str());
    std::abort();
  }
}

}  // namespace pyintest
