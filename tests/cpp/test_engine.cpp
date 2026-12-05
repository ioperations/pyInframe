#include <string>
#include <variant>

#include "core/config.h"
#include "core/engine.h"
#include "core/file_checker.h"
#include "test_suites.h"
#include "test_util.h"

namespace pyinframe_tests {

using namespace pyinframe;
using pyintest::contains;
using pyintest::TempDir;
using pyintest::write_file;

void test_engine() {
  TempDir temp("engine");
  const std::string file = (temp.path() / "app.log").string();
  write_file(file, "ok\nERROR 42\n");
  const std::string sha = hash_file(file, "sha256");

  // File task: existence, hash, and content regex all pass.
  {
    const std::string xml = "<config><file id=\"log\" path=\"" + file +
                            "\" exists=\"true\" hash=\"sha256\" expected=\"" + sha +
                            "\" content_regex=\"^ERROR \\d+$\"/></config>";
    const Report report = run_config(parse_config(xml, {}));
    CHECK(report.ok);
    CHECK(report.results.size() == 1);
    const Result& result = report.results[0];
    CHECK(result.id == "log");
    CHECK(result.type == "file");
    CHECK(result.ok);
    CHECK(contains(result.message, "line 2"));
  }

  // Hash mismatch fails the task and reports both digests.
  {
    const std::string xml = "<config><file path=\"" + file +
                            "\" hash=\"md5\" expected=\"" + std::string(32, 'a') +
                            "\"/></config>";
    const Report report = run_config(parse_config(xml, {}));
    CHECK(!report.ok);
    CHECK(contains(report.results[0].message, "hash mismatch"));
  }

  // Empty config runs successfully with no results.
  {
    const Report report = run_config(parse_config("<config/>", {}));
    CHECK(report.ok);
    CHECK(report.results.empty());
  }

  // Process task with a passing expectation.
  {
    const Report report = run_config(parse_config(
        "<config><process id=\"echo\" program=\"/bin/echo\"><arg value=\"ACK:9\"/>"
        "<expect regex=\"ACK:\\d+\"/></process></config>",
        {}));
    CHECK(report.ok);
    const Result& result = report.results[0];
    CHECK(result.type == "process");
    CHECK(result.exit_code == 0);
    CHECK(result.stdout_data == "ACK:9\n");
    CHECK(result.matches.size() == 1);
    CHECK(result.matches[0] == "ACK:9");
    CHECK(result.message == "process completed");
  }

  // Failing expectation: message names the stream and pattern.
  {
    const Report report = run_config(parse_config(
        "<config><process program=\"/bin/echo\"><arg value=\"hello\"/>"
        "<expect regex=\"NOPE\"/></process></config>",
        {}));
    CHECK(!report.ok);
    CHECK(report.results[0].matches.empty());
    CHECK(contains(report.results[0].message, "expectation did not match (stdout): NOPE"));
  }

  // Expectations on stderr and on the concatenation of both streams.
  {
    const Report report = run_config(parse_config(
        "<config><process id=\"err\" program=\"/bin/sh\">"
        "<arg value=\"-c\"/><arg value=\"echo E 1>&amp;2\"/>"
        "<expect regex=\"E\" stream=\"stderr\"/></process></config>",
        {}));
    CHECK(report.ok);
    CHECK(report.results[0].matches.size() == 1);
  }
  {
    const Report report = run_config(parse_config(
        "<config><process program=\"/bin/sh\">"
        "<arg value=\"-c\"/><arg value=\"echo OUT; echo ERR 1>&amp;2\"/>"
        "<expect regex=\"OUT\" stream=\"both\"/><expect regex=\"ERR\" stream=\"both\"/>"
        "</process></config>",
        {}));
    CHECK(report.ok);
    CHECK(report.results[0].matches.size() == 2);
    CHECK(report.results[0].matches[0] == "OUT");
    CHECK(report.results[0].matches[1] == "ERR");
  }

  // Nonzero exit without expectations still fails.
  {
    const Report report = run_config(parse_config(
        "<config><process program=\"/bin/sh\"><arg value=\"-c\"/>"
        "<arg value=\"exit 4\"/></process></config>",
        {}));
    CHECK(!report.ok);
    CHECK(report.results[0].exit_code == 4);
    CHECK(contains(report.results[0].message, "exited with code 4"));
  }

  // A timed-out process is reported through Result::timed_out.
  {
    const Report report = run_config(parse_config(
        "<config><process program=\"/bin/sleep\" timeout=\"100ms\">"
        "<arg value=\"30\"/></process></config>",
        {}));
    CHECK(!report.ok);
    CHECK(report.results[0].timed_out);
  }

  // stop_on_error truncates after the first failure; without it all tasks run.
  {
    Config config = parse_config(
        "<config stop_on_error=\"true\"><file id=\"a\" path=\"/definitely/not/a\"/>"
        "<file id=\"b\" path=\"/definitely/not/b\"/></config>",
        {});
    const Report report = run_config(config);
    CHECK(!report.ok);
    CHECK(report.results.size() == 1);
    CHECK(report.results[0].id == "a");
  }
  {
    Config config = parse_config(
        "<config><file id=\"a\" path=\"/definitely/not/a\"/>"
        "<file id=\"b\" path=\"/definitely/not/b\"/></config>",
        {});
    const Report report = run_config(config);
    CHECK(!report.ok);
    CHECK(report.results.size() == 2);
  }

  // Mixed tasks keep per-task results independent (failure first, pass after).
  {
    const Report report = run_config(parse_config(
        "<config><file id=\"missing\" path=\"/definitely/not/c\"/>"
        "<file id=\"present\" path=\"" + file + "\" exists=\"true\"/></config>",
        {}));
    CHECK(!report.ok);
    CHECK(report.results.size() == 2);
    CHECK(!report.results[0].ok);
    CHECK(report.results[1].ok);
  }
}

}  // namespace pyinframe_tests
