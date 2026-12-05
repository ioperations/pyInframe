#include "core/regex_matcher.h"

#include <cstdint>

namespace pyinframe {
namespace {

constexpr int kReIgnoreCase = 2;
constexpr int kReLocale = 4;
constexpr int kReMultiline = 8;
constexpr int kReDotAll = 16;
constexpr int kReVerbose = 64;
constexpr int kReDebug = 128;

re2::RE2::Options make_options(int python_flags) {
  const int unsupported = python_flags & (kReLocale | kReVerbose | kReDebug);
  if (unsupported != 0) {
    throw RegexError(
        "unsupported Python regex flags for RE2 (LOCALE/VERBOSE/DEBUG): " +
        std::to_string(unsupported));
  }

  re2::RE2::Options options;
  options.set_log_errors(false);
  options.set_max_mem(8 * 1024 * 1024);
  options.set_case_sensitive((python_flags & kReIgnoreCase) == 0);
  options.set_dot_nl((python_flags & kReDotAll) != 0);
  return options;
}

}  // namespace

RegexMatcher::RegexMatcher(const std::string& pattern, int python_flags)
    : pattern_(pattern) {
  // RE2 always compiles with LikePerl semantics, whose OneLine flag cannot be
  // cleared via Options::set_one_line (it only re-adds the flag). The only
  // supported way to get Python re.MULTILINE anchors is an inline (?m) group.
  std::string effective = (python_flags & kReMultiline) ? "(?m)" + pattern : pattern;
  re_ = std::make_unique<re2::RE2>(effective, make_options(python_flags));
  if (!re_->ok()) {
    std::string message = "invalid RE2 pattern '" + pattern + "': " + re_->error();
    if (!re_->error_arg().empty()) {
      message += " (" + re_->error_arg() + ")";
    }
    throw RegexError(message);
  }
  group_count_ = re_->NumberOfCapturingGroups();
  named_groups_ = re_->NamedCapturingGroups();
}

MatchResult RegexMatcher::match_from(const std::string& text, std::size_t start,
                                     re2::RE2::Anchor anchor) const {
  MatchResult result;
  const int capture_slots = group_count_ + 1;
  std::vector<re2::StringPiece> groups(static_cast<std::size_t>(capture_slots));

  if (!re_->Match(text, start, text.size(), anchor, groups.data(), capture_slots)) {
    return result;
  }

  result.matched = true;
  if (groups[0].data() != nullptr) {
    result.begin = static_cast<std::size_t>(groups[0].data() - text.data());
    result.end = result.begin + groups[0].size();
    result.text.assign(groups[0].data(), groups[0].size());
  } else {
    result.begin = start;
    result.end = start;
  }

  result.groups.reserve(static_cast<std::size_t>(group_count_));
  for (int index = 1; index < capture_slots; ++index) {
    result.groups.push_back(groups[static_cast<std::size_t>(index)].data() != nullptr
                                ? std::string(groups[static_cast<std::size_t>(index)].data(),
                                              groups[static_cast<std::size_t>(index)].size())
                                : std::string());
  }

  for (const auto& entry : named_groups_) {
    const int index = entry.second;
    if (index >= 0 && index < capture_slots) {
      const auto& piece = groups[static_cast<std::size_t>(index)];
      result.named[entry.first] =
          piece.data() != nullptr ? std::string(piece.data(), piece.size()) : "";
    }
  }
  return result;
}

bool RegexMatcher::full_match(const std::string& text) const {
  return match_from(text, 0, re2::RE2::ANCHOR_BOTH).matched;
}

bool RegexMatcher::partial_match(const std::string& text) const {
  return match_from(text, 0, re2::RE2::UNANCHORED).matched;
}

MatchResult RegexMatcher::match(const std::string& text) const {
  return match_from(text, 0, re2::RE2::UNANCHORED);
}

std::vector<MatchResult> RegexMatcher::find_all(const std::string& text,
                                                std::size_t max_matches) const {
  std::vector<MatchResult> results;
  std::size_t start = 0;
  while (start <= text.size()) {
    MatchResult current = match_from(text, start, re2::RE2::UNANCHORED);
    if (!current.matched) {
      break;
    }
    results.push_back(current);
    if (max_matches != 0 && results.size() >= max_matches) {
      break;
    }
    if (current.end == current.begin) {
      start = current.end + 1;
    } else {
      start = current.end;
    }
  }
  return results;
}

}  // namespace pyinframe
