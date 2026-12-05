#pragma once

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>

namespace pyinframe {

class RegexMatcher;

class FileCheckError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

struct FileCheckOptions {
  std::string path;
  std::optional<bool> exists;
  std::optional<bool> is_file;
  std::optional<int64_t> min_size;
  std::optional<int64_t> max_size;
  std::string hash_algo;
  std::string expected_hash;
  std::string content_regex;
  std::string mode = "lines";
  std::string encoding = "utf8";
  int64_t max_bytes = 0;
};

struct FileCheckResult {
  bool ok = false;
  std::string message;
};

FileCheckResult check_file(const FileCheckOptions& options,
                           const RegexMatcher* content_regex);

std::string hash_file(const std::string& path, const std::string& algorithm);

}  // namespace pyinframe
