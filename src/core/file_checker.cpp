#include "core/file_checker.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <digestpp.hpp>

#include "core/regex_matcher.h"

namespace pyinframe {
namespace {

namespace fs = std::filesystem;

constexpr std::size_t kReadChunk = 64 * 1024;

bool valid_utf8(const std::string& text, std::size_t* bad_offset = nullptr) {
  std::size_t index = 0;
  while (index < text.size()) {
    const unsigned char first = static_cast<unsigned char>(text[index]);
    std::size_t needed = 0;
    std::uint32_t codepoint = 0;

    if (first < 0x80) {
      ++index;
      continue;
    } else if ((first & 0xE0) == 0xC0) {
      needed = 1;
      codepoint = first & 0x1F;
    } else if ((first & 0xF0) == 0xE0) {
      needed = 2;
      codepoint = first & 0x0F;
    } else if ((first & 0xF8) == 0xF0) {
      needed = 3;
      codepoint = first & 0x07;
    } else {
      if (bad_offset != nullptr) {
        *bad_offset = index;
      }
      return false;
    }

    if (index + needed >= text.size()) {
      if (bad_offset != nullptr) {
        *bad_offset = index;
      }
      return false;
    }

    for (std::size_t offset = 1; offset <= needed; ++offset) {
      const unsigned char next = static_cast<unsigned char>(text[index + offset]);
      if ((next & 0xC0) != 0x80) {
        if (bad_offset != nullptr) {
          *bad_offset = index + offset;
        }
        return false;
      }
      codepoint = (codepoint << 6) | (next & 0x3F);
    }

    if ((needed == 1 && codepoint < 0x80) ||
        (needed == 2 && codepoint < 0x800) ||
        (needed == 3 && codepoint < 0x10000) || codepoint > 0x10FFFF ||
        (codepoint >= 0xD800 && codepoint <= 0xDFFF)) {
      if (bad_offset != nullptr) {
        *bad_offset = index;
      }
      return false;
    }
    index += needed + 1;
  }
  return true;
}

std::string lowercase(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
    return static_cast<char>(std::tolower(ch));
  });
  return value;
}

std::string format_size(std::int64_t value) {
  return std::to_string(value);
}

}  // namespace

namespace {

template <typename Hasher>
std::string digest_file(const std::string& path, Hasher hasher) {
  std::ifstream stream(path, std::ios::binary);
  if (!stream) {
    throw FileCheckError("cannot open file for hashing: " + path);
  }

  std::vector<char> buffer(kReadChunk);
  while (stream) {
    stream.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    const std::streamsize count = stream.gcount();
    if (count > 0) {
      hasher.absorb(buffer.data(), static_cast<std::size_t>(count));
    }
  }
  return hasher.hexdigest();
}

}  // namespace

std::string hash_file(const std::string& path, const std::string& algorithm) {
  const std::string algo = lowercase(algorithm);
  if (algo == "sha256") {
    return digest_file(path, digestpp::sha256());
  }
  if (algo == "md5") {
    return digest_file(path, digestpp::md5());
  }
  throw FileCheckError("unsupported hash algorithm: " + algorithm);
}

FileCheckResult check_file(const FileCheckOptions& options,
                           const RegexMatcher* content_regex) {
  if (options.path.empty()) {
    return {false, "file task is missing a path"};
  }

  std::error_code error;
  const bool exists = fs::exists(options.path, error);
  if (error) {
    return {false, "cannot inspect path '" + options.path + "': " + error.message()};
  }

  if (options.exists.has_value() && !*options.exists) {
    if (exists) {
      return {false, "path exists but was expected to be absent: " + options.path};
    }
    return {true, "path is absent as expected: " + options.path};
  }

  if (!exists) {
    return {false, "path does not exist: " + options.path};
  }

  if (options.is_file.has_value()) {
    const bool is_regular = fs::is_regular_file(options.path, error);
    if (error) {
      return {false, "cannot inspect file type '" + options.path + "': " + error.message()};
    }
    if (*options.is_file && !is_regular) {
      return {false, "path is not a regular file: " + options.path};
    }
    if (!*options.is_file && is_regular) {
      return {false, "path is a regular file but was expected not to be: " + options.path};
    }
  }

  if (!fs::is_regular_file(options.path, error)) {
    if (options.min_size.has_value() || options.max_size.has_value() ||
        !options.hash_algo.empty() || !options.content_regex.empty()) {
      return {false, "content checks require a regular file: " + options.path};
    }
    return {true, "path exists: " + options.path};
  }

  const std::int64_t size = static_cast<std::int64_t>(fs::file_size(options.path, error));
  if (error) {
    return {false, "cannot read file size '" + options.path + "': " + error.message()};
  }

  if (options.min_size.has_value() && size < *options.min_size) {
    return {false, "file is too small: " + format_size(size) + " < " +
                       format_size(*options.min_size)};
  }
  if (options.max_size.has_value() && size > *options.max_size) {
    return {false, "file is too large: " + format_size(size) + " > " +
                       format_size(*options.max_size)};
  }

  if (!options.hash_algo.empty()) {
    if (options.expected_hash.empty()) {
      return {false, "hash algorithm was provided without an expected hash"};
    }
    const std::string actual = hash_file(options.path, options.hash_algo);
    if (lowercase(actual) != lowercase(options.expected_hash)) {
      return {false, "hash mismatch: expected " + options.expected_hash + ", got " + actual};
    }
  }

  if (!options.content_regex.empty()) {
    if (content_regex == nullptr) {
      return {false, "content regex was not compiled"};
    }

    const bool utf8 = lowercase(options.encoding) == "utf8";
    if (lowercase(options.encoding) != "utf8" && lowercase(options.encoding) != "latin1") {
      return {false, "unsupported encoding: " + options.encoding};
    }

    if (options.mode == "lines") {
      std::ifstream stream(options.path, std::ios::binary);
      if (!stream) {
        return {false, "cannot open file for content matching: " + options.path};
      }

      std::string line;
      std::size_t line_number = 0;
      std::size_t bytes_read = 0;
      while (std::getline(stream, line)) {
        ++line_number;
        bytes_read += line.size() + 1;
        if (options.max_bytes > 0 && static_cast<int64_t>(bytes_read) > options.max_bytes) {
          return {false, "file exceeds max_bytes while matching: " + options.path};
        }
        if (!line.empty() && line.back() == '\r') {
          line.pop_back();
        }
        if (utf8) {
          std::size_t bad = 0;
          if (!valid_utf8(line, &bad)) {
            return {false, "invalid UTF-8 at line " + std::to_string(line_number) +
                               ", byte " + std::to_string(bad)};
          }
        }
        if (content_regex->partial_match(line)) {
          return {true, "content matched at line " + std::to_string(line_number)};
        }
      }
      return {false, "content did not match any line: " + options.path};
    }

    if (options.mode != "whole") {
      return {false, "unsupported match mode: " + options.mode};
    }
    if (options.max_bytes <= 0) {
      return {false, "whole-file matching requires max_bytes"};
    }
    if (size > options.max_bytes) {
      return {false, "file exceeds max_bytes: " + format_size(size) + " > " +
                         format_size(options.max_bytes)};
    }

    std::ifstream stream(options.path, std::ios::binary);
    if (!stream) {
      return {false, "cannot open file for content matching: " + options.path};
    }
    std::string content(static_cast<std::size_t>(size), '\0');
    stream.read(content.data(), static_cast<std::streamsize>(content.size()));
    if (!stream && !stream.eof()) {
      return {false, "failed to read file: " + options.path};
    }

    if (utf8) {
      std::size_t bad = 0;
      if (!valid_utf8(content, &bad)) {
        return {false, "invalid UTF-8 at byte " + std::to_string(bad)};
      }
    }

    const MatchResult result = content_regex->match(content);
    if (!result.matched) {
      return {false, "content did not match: " + options.path};
    }
    return {true, "content matched at offset " + std::to_string(result.begin)};
  }

  return {true, "file checks passed: " + options.path};
}

}  // namespace pyinframe
