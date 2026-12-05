#include <cassert>
#include <cstdint>
#include <iostream>
#include <string>

#include "core/regex_matcher.h"
#include "core/value.h"

int main() {
  using namespace pyinframe;

  assert(to_string(Value(int64_t{42})) == "42");
  assert(to_string(Value(true)) == "true");
  assert(to_string(Value(std::string("x"))) == "x");

  RegexMatcher matcher("^ERROR\\s+(\\d+)$");
  const MatchResult match = matcher.match("ERROR 42");
  assert(match.matched);
  assert(match.groups.size() == 1);
  assert(match.groups[0] == "42");

  const auto all = matcher.find_all("x");
  assert(all.empty());

  bool rejected = false;
  try {
    RegexMatcher invalid("(?=lookahead)");
  } catch (const RegexError&) {
    rejected = true;
  }
  assert(rejected);

  std::cout << "ok\n";
  return 0;
}
