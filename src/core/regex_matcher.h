#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <re2/re2.h>

namespace pyinframe {

class RegexError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

struct MatchResult {
  bool matched = false;
  std::size_t begin = 0;
  std::size_t end = 0;
  std::string text;
  std::vector<std::string> groups;
  std::map<std::string, std::string> named;
};

class RegexMatcher {
 public:
  explicit RegexMatcher(const std::string& pattern, int python_flags = 0);

  bool full_match(const std::string& text) const;
  bool partial_match(const std::string& text) const;
  MatchResult match(const std::string& text) const;
  std::vector<MatchResult> find_all(const std::string& text,
                                    std::size_t max_matches = 0) const;

  const std::string& pattern() const { return pattern_; }

 private:
  MatchResult match_from(const std::string& text, std::size_t start,
                         re2::RE2::Anchor anchor) const;

  std::unique_ptr<re2::RE2> re_;
  std::string pattern_;
  int group_count_ = 0;
  std::map<std::string, int> named_groups_;
};

}  // namespace pyinframe
