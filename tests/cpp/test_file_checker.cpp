#include <cstdint>
#include <string>

#include "core/file_checker.h"
#include "core/regex_matcher.h"
#include "test_suites.h"
#include "test_util.h"

namespace pyinframe_tests {

using namespace pyinframe;
using pyintest::contains;
using pyintest::error_message;
using pyintest::TempDir;
using pyintest::write_file;

namespace {

FileCheckOptions options_for(const std::string& path) {
  FileCheckOptions options;
  options.path = path;
  return options;
}

}  // namespace

void test_hash_file() {
  TempDir temp("hash");

  const std::filesystem::path abc = temp.path() / "abc.txt";
  write_file(abc, "abc");
  CHECK(hash_file(abc.string(), "sha256") ==
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  CHECK(hash_file(abc.string(), "md5") == "900150983cd24fb0d6963f7d28e17f72");
  // Algorithm names are case-insensitive.
  CHECK(hash_file(abc.string(), "SHA256") == hash_file(abc.string(), "sha256"));

  const std::filesystem::path empty = temp.path() / "empty.bin";
  write_file(empty, "");
  CHECK(hash_file(empty.string(), "sha256") ==
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");

  // Larger than the 64 KiB streaming chunk to exercise the read loop.
  const std::filesystem::path big = temp.path() / "big.bin";
  write_file(big, std::string(100 * 1024, 'z'));
  CHECK(!hash_file(big.string(), "sha256").empty());
  CHECK(hash_file(big.string(), "md5").size() == 32);

  CHECK(contains(error_message([&] { hash_file(abc.string(), "sha1"); }),
                 "unsupported hash algorithm"));
  CHECK(contains(error_message([&] { hash_file("/no/such/file", "md5"); }),
                 "cannot open file for hashing"));
}

void test_file_checker() {
  TempDir temp("files");
  const std::string missing = (temp.path() / "absent.log").string();
  const std::string file = (temp.path() / "app.log").string();
  write_file(file, "ok\nERROR 42\n");
  const std::string directory = temp.path().string();

  // No path at all.
  CHECK(!check_file(FileCheckOptions{}, nullptr).ok);
  CHECK(contains(check_file(FileCheckOptions{}, nullptr).message, "missing a path"));

  // Existence checks.
  FileCheckResult result = check_file(options_for(missing), nullptr);
  CHECK(!result.ok);
  CHECK(contains(result.message, "path does not exist"));

  result = check_file([&] { auto o = options_for(missing); o.exists = false; return o; }(),
                      nullptr);
  CHECK(result.ok);
  CHECK(contains(result.message, "absent as expected"));

  result = check_file([&] { auto o = options_for(file); o.exists = false; return o; }(),
                      nullptr);
  CHECK(!result.ok);
  CHECK(contains(result.message, "expected to be absent"));

  result = check_file([&] { auto o = options_for(file); o.exists = true; return o; }(),
                      nullptr);
  CHECK(result.ok);
  CHECK(contains(result.message, "file checks passed"));

  // Directory vs regular file.
  result = check_file([&] { auto o = options_for(directory); o.is_file = true; return o; }(),
                      nullptr);
  CHECK(!result.ok);
  CHECK(contains(result.message, "not a regular file"));

  result = check_file([&] { auto o = options_for(directory); o.is_file = false; return o; }(),
                      nullptr);
  CHECK(result.ok);
  CHECK(contains(result.message, "path exists"));

  result = check_file([&] {
    auto o = options_for(directory);
    o.min_size = 1;
    return o;
  }(), nullptr);
  CHECK(!result.ok);
  CHECK(contains(result.message, "content checks require a regular file"));

  // Size bounds (exact boundary passes).
  const int64_t size = 12;  // "ok\nERROR 42\n"
  result = check_file([&] { auto o = options_for(file); o.min_size = size + 1; return o; }(),
                      nullptr);
  CHECK(!result.ok);
  CHECK(contains(result.message, "file is too small"));

  result = check_file([&] { auto o = options_for(file); o.min_size = size; return o; }(),
                      nullptr);
  CHECK(result.ok);

  result = check_file([&] { auto o = options_for(file); o.max_size = size - 1; return o; }(),
                      nullptr);
  CHECK(!result.ok);
  CHECK(contains(result.message, "file is too large"));

  // Hash comparison, case-insensitive on the expected value.
  const std::string sha = hash_file(file, "sha256");
  result = check_file([&] {
    auto o = options_for(file);
    o.hash_algo = "sha256";
    o.expected_hash = sha;
    return o;
  }(), nullptr);
  CHECK(result.ok);

  result = check_file([&] {
    auto o = options_for(file);
    o.hash_algo = "sha256";
    o.expected_hash = std::string(64, '0');
    return o;
  }(), nullptr);
  CHECK(!result.ok);
  CHECK(contains(result.message, "hash mismatch"));

  result = check_file([&] {
    auto o = options_for(file);
    o.hash_algo = "sha256";
    std::string upper = sha;
    for (char& ch : upper) {
      if (ch >= 'a') ch = static_cast<char>(ch - 32);
    }
    o.expected_hash = upper;
    return o;
  }(), nullptr);
  CHECK(result.ok);

  // An unknown algorithm throws (the engine turns this into a failed result).
  CHECK(contains(error_message([&] {
                   check_file([&] {
                     auto o = options_for(file);
                     o.hash_algo = "sha512";
                     o.expected_hash = "x";
                     return o;
                   }(), nullptr);
                 }),
                 "unsupported hash algorithm"));

  // Lines mode.
  const RegexMatcher error_re("^ERROR\\s+\\d+$");
  result = check_file([&] {
    auto o = options_for(file);
    o.content_regex = error_re.pattern();
    return o;
  }(), &error_re);
  CHECK(result.ok);
  CHECK(contains(result.message, "content matched at line 2"));

  const RegexMatcher none_re("NEVER");
  result = check_file([&] {
    auto o = options_for(file);
    o.content_regex = none_re.pattern();
    return o;
  }(), &none_re);
  CHECK(!result.ok);
  CHECK(contains(result.message, "did not match any line"));

  result = check_file([&] {
    auto o = options_for(file);
    o.content_regex = "x";
    return o;
  }(), nullptr);
  CHECK(!result.ok);
  CHECK(contains(result.message, "content regex was not compiled"));

  // CRLF line endings are tolerated.
  const std::string crlf = (temp.path() / "crlf.log").string();
  write_file(crlf, "a\r\nERROR 9\r\n");
  result = check_file([&] {
    auto o = options_for(crlf);
    o.content_regex = error_re.pattern();
    return o;
  }(), &error_re);
  CHECK(result.ok);
  CHECK(contains(result.message, "at line 2"));

  // max_bytes caps the lines scan.
  result = check_file([&] {
    auto o = options_for(file);
    o.content_regex = none_re.pattern();
    o.max_bytes = 3;
    return o;
  }(), &none_re);
  CHECK(!result.ok);
  CHECK(contains(result.message, "exceeds max_bytes while matching"));

  // UTF-8 validation in lines mode; latin1 opts out.
  const std::string binary = (temp.path() / "bin.log").string();
  write_file(binary, "ok\n\xffX\nERROR 1\n");
  result = check_file([&] {
    auto o = options_for(binary);
    o.content_regex = error_re.pattern();
    return o;
  }(), &error_re);
  CHECK(!result.ok);
  CHECK(contains(result.message, "invalid UTF-8 at line 2"));

  result = check_file([&] {
    auto o = options_for(binary);
    o.content_regex = error_re.pattern();
    o.encoding = "latin1";
    return o;
  }(), &error_re);
  CHECK(result.ok);

  // Whole mode.
  const RegexMatcher whole_re("ERROR\\s+\\d+");
  result = check_file([&] {
    auto o = options_for(file);
    o.content_regex = whole_re.pattern();
    o.mode = "whole";
    return o;
  }(), &whole_re);
  CHECK(!result.ok);
  CHECK(contains(result.message, "whole-file matching requires max_bytes"));

  result = check_file([&] {
    auto o = options_for(file);
    o.content_regex = whole_re.pattern();
    o.mode = "whole";
    o.max_bytes = size;  // exactly the file size is allowed
    return o;
  }(), &whole_re);
  CHECK(result.ok);
  CHECK(contains(result.message, "content matched at offset 3"));

  result = check_file([&] {
    auto o = options_for(file);
    o.content_regex = whole_re.pattern();
    o.mode = "whole";
    o.max_bytes = size - 1;
    return o;
  }(), &whole_re);
  CHECK(!result.ok);
  CHECK(contains(result.message, "file exceeds max_bytes"));

  result = check_file([&] {
    auto o = options_for(binary);
    o.content_regex = whole_re.pattern();
    o.mode = "whole";
    o.max_bytes = 4096;
    return o;
  }(), &whole_re);
  CHECK(!result.ok);
  CHECK(contains(result.message, "invalid UTF-8 at byte 3"));

  // Direct guard rails that config parsing normally prevents.
  result = check_file([&] {
    auto o = options_for(file);
    o.content_regex = whole_re.pattern();
    o.mode = "both";
    o.max_bytes = 4096;
    return o;
  }(), &whole_re);
  CHECK(!result.ok);
  CHECK(contains(result.message, "unsupported match mode"));

  result = check_file([&] {
    auto o = options_for(file);
    o.content_regex = whole_re.pattern();
    o.encoding = "utf16";
    return o;
  }(), &whole_re);
  CHECK(!result.ok);
  CHECK(contains(result.message, "unsupported encoding"));
}

}  // namespace pyinframe_tests
