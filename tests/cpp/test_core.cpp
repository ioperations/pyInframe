#include <cstdint>
#include <string>

#include "core/regex_matcher.h"
#include "core/value.h"
#include "test_suites.h"
#include "test_util.h"

namespace pyinframe_tests {

using namespace pyinframe;
using pyintest::contains;
using pyintest::error_message;

void test_value() {
  CHECK(to_string(Value(std::nullptr_t{})) == "");
  CHECK(to_string(Value(true)) == "true");
  CHECK(to_string(Value(false)) == "false");
  CHECK(to_string(Value(int64_t{42})) == "42");
  CHECK(to_string(Value(int64_t{-7})) == "-7");
  CHECK(to_string(Value(INT64_MIN)) == "-9223372036854775808");
  CHECK(to_string(Value(std::string("sp ace"))) == "sp ace");

  // Doubles round-trip at max_digits10 precision.
  const std::string precise = to_string(Value(0.1));
  CHECK(precise == "0.10000000000000001");
  CHECK(std::stod(to_string(Value(1.5))) == 1.5);
  CHECK(std::stod(to_string(Value(-2.25))) == -2.25);
}

void test_regex_matcher() {
  RegexMatcher matcher("^ERROR\\s+(\\d+)$");
  const MatchResult match = matcher.match("ERROR 42");
  CHECK(match.matched);
  CHECK(match.groups.size() == 1);
  CHECK(match.groups[0] == "42");
  CHECK(match.begin == 0);
  CHECK(match.end == 8);
  CHECK(match.text == "ERROR 42");

  const auto all = matcher.find_all("x");
  CHECK(all.empty());

  CHECK(matcher.pattern() == "^ERROR\\s+(\\d+)$");

  bool rejected = false;
  try {
    RegexMatcher invalid("(?=lookahead)");
  } catch (const RegexError&) {
    rejected = true;
  }
  CHECK(rejected);

  const std::string message = error_message([] { RegexMatcher broken("("); });
  CHECK(contains(message, "invalid RE2 pattern"));

  // full_match anchors at both ends; partial_match finds anywhere.
  RegexMatcher dots("a.c");
  CHECK(dots.full_match("abc"));
  CHECK(!dots.full_match("xabcx"));
  CHECK(dots.partial_match("xabcx"));
  CHECK(!dots.partial_match("zzz"));

  // Match offsets into the middle of the haystack.
  const MatchResult middle = dots.match("xaycz");
  CHECK(middle.matched);
  CHECK(middle.begin == 1);
  CHECK(middle.end == 4);
  CHECK(middle.text == "ayc");

  // Python-style named groups are exposed.
  RegexMatcher named("(?P<num>\\d+)(?P<unit>[a-z]+)");
  const MatchResult named_match = named.match("read 42ms done");
  CHECK(named_match.matched);
  CHECK(named_match.named.size() == 2);
  CHECK(named_match.named.at("num") == "42");
  CHECK(named_match.named.at("unit") == "ms");
  CHECK(named_match.groups.size() == 2);
  CHECK(named_match.groups[0] == "42");
  CHECK(named_match.groups[1] == "ms");

  // A group that does not participate yields an empty string.
  RegexMatcher optional("(a)?b");
  const MatchResult skipped = optional.match("b");
  CHECK(skipped.matched);
  CHECK(skipped.groups.size() == 1);
  CHECK(skipped.groups[0] == "");

  // Python flag mapping: IGNORECASE=2, MULTILINE=8, DOTALL=16.
  CHECK(RegexMatcher("hello", 2).full_match("HELLO"));
  CHECK(!RegexMatcher("hello").full_match("HELLO"));

  // MULTILINE maps to inline (?m): RE2's one_line option is inert under
  // LikePerl, so string anchoring is the default and only (?m) unlocks lines.
  RegexMatcher anchored("^b$");
  CHECK(!anchored.partial_match("a\nb"));
  CHECK(anchored.full_match("b"));
  CHECK(RegexMatcher("^b$", 8).partial_match("a\nb"));
  CHECK(RegexMatcher("^b$", 8).match("b\nc").begin == 0);
  CHECK(RegexMatcher("^B$", 8 | 2).partial_match("a\nb"));
  CHECK(!RegexMatcher("^B$", 2).partial_match("a\nb"));

  // DOTALL maps to set_dot_nl and is observable against embedded newlines.
  CHECK(!RegexMatcher("a.b").partial_match("a\nb"));
  CHECK(RegexMatcher("a.b", 16).partial_match("a\nb"));
  CHECK(RegexMatcher("a.b", 16 | 2).partial_match("A\nb"));

  // LOCALE=4, VERBOSE=64, DEBUG=128 are rejected.
  CHECK(contains(error_message([] { RegexMatcher v("x", 64); }), "unsupported Python regex flags"));
  CHECK(contains(error_message([] { RegexMatcher d("x", 128); }), "unsupported Python regex flags"));
  CHECK(contains(error_message([] { RegexMatcher l("x", 4); }), "unsupported Python regex flags"));

  // find_all walks every match and honours the cap.
  RegexMatcher digits("\\d+");
  const auto found = digits.find_all("a1b22c333");
  CHECK(found.size() == 3);
  CHECK(found[0].text == "1");
  CHECK(found[1].text == "22");
  CHECK(found[2].text == "333");
  const std::size_t cap = digits.find_all("a1b22c333", 2).size();
  CHECK(cap == 2);

  // Zero-width matches advance instead of looping forever.
  RegexMatcher star("x*");
  const auto zeros = star.find_all("yy");
  CHECK(zeros.size() == 3);

  // RE2 Perl classes are ASCII; Unicode needs \p{...}.
  RegexMatcher upper("\\p{Lu}+");
  const MatchResult unicode = upper.match("aBcD");
  CHECK(unicode.matched);
  CHECK(unicode.text == "B");
  CHECK(unicode.begin == 1);

  // An empty pattern matches at offset zero.
  const MatchResult empty = RegexMatcher("").match("abc");
  CHECK(empty.matched);
  CHECK(empty.begin == 0);
  CHECK(empty.end == 0);
}

}  // namespace pyinframe_tests
