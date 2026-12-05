#include <cstdint>
#include <string>
#include <variant>
#include <vector>

#include "core/config.h"
#include "core/regex_matcher.h"
#include "test_suites.h"
#include "test_util.h"

namespace pyinframe_tests {

using namespace pyinframe;
using pyintest::contains;
using pyintest::error_message;

namespace {

const FileTask* first_file(const Config& config) {
  if (config.tasks.empty()) {
    return nullptr;
  }
  return std::get_if<FileTask>(&config.tasks[0]);
}

const ProcessTask* first_process(const Config& config) {
  if (config.tasks.empty()) {
    return nullptr;
  }
  return std::get_if<ProcessTask>(&config.tasks[0]);
}

TokenMap token(std::string name, Value whole, std::string embedded) {
  TokenMap map;
  map.emplace(std::move(name), TokenValue{std::move(whole), std::move(embedded)});
  return map;
}

}  // namespace

void test_duration() {
  CHECK(parse_duration_ms("500") == 500);
  CHECK(parse_duration_ms("0") == 0);
  CHECK(parse_duration_ms("100ms") == 100);
  CHECK(parse_duration_ms("5s") == 5000);
  CHECK(parse_duration_ms("2m") == 120000);
  CHECK(parse_duration_ms(" 1 s ") == 1000);
  CHECK(parse_duration_ms("2147483s") == 2147483000);

  CHECK(contains(error_message([] { parse_duration_ms(""); }), "empty duration"));
  CHECK(contains(error_message([] { parse_duration_ms("abc"); }), "invalid duration"));
  CHECK(contains(error_message([] { parse_duration_ms("-5"); }), "invalid duration"));
  CHECK(contains(error_message([] { parse_duration_ms("1.5"); }), "invalid duration"));
  CHECK(contains(error_message([] { parse_duration_ms("10MB"); }), "invalid duration"));
  CHECK(contains(error_message([] { parse_duration_ms("1S"); }), "invalid duration"));
  CHECK(contains(error_message([] { parse_duration_ms("ms"); }), "invalid duration"));
  CHECK(contains(error_message([] { parse_duration_ms("25d"); }), "invalid duration"));
  CHECK(contains(error_message([] { parse_duration_ms("99999999s"); }), "too large"));
  CHECK(contains(error_message([] { parse_duration_ms("9223372036854775807s"); }),
                 "too large"));
  CHECK(contains(error_message([] { parse_duration_ms("99999999999999999999999999s"); }),
                 "invalid duration"));  // strtoll ERANGE
}

void test_config_parsing() {
  // Root element and XML sanity.
  CHECK(contains(error_message([] { parse_config("<other/>", {}); }),
                 "root element must be <config>"));
  CHECK(contains(error_message([] { parse_config("<config><file path=\"/x\"", {}); }),
                 "XML parse error"));

  const std::string bad_child =
      error_message([] { parse_config("<config>\n  <task/>\n</config>", {}); });
  CHECK(contains(bad_child, "unsupported task element: task"));
  CHECK(contains(bad_child, "line 2, column"));

  // File task defaults and identity.
  Config config = parse_config(R"(<config><file path="/tmp/x"/></config>)", {});
  CHECK(config.tasks.size() == 1);
  CHECK(config.stop_on_error == false);
  const FileTask* file = first_file(config);
  CHECK(file != nullptr);
  CHECK(file->id == "file#0");
  CHECK(file->options.path == "/tmp/x");
  CHECK(file->options.mode == "lines");
  CHECK(file->options.encoding == "utf8");
  CHECK(!file->options.exists.has_value());
  CHECK(!file->options.is_file.has_value());
  CHECK(!file->options.min_size.has_value());
  CHECK(!file->options.max_bytes);
  CHECK(file->content_matcher == nullptr);

  // id falls back to name, then to an auto counter shared with processes.
  config = parse_config(
      R"(<config><file name="alt" path="/a"/><file path="/b"/><process program="/bin/true"/></config>)",
      {});
  CHECK(std::get<FileTask>(config.tasks[0]).id == "alt");
  CHECK(std::get<FileTask>(config.tasks[1]).id == "file#0");
  // The auto-id counter is shared across file and process elements.
  CHECK(std::get<ProcessTask>(config.tasks[2]).id == "process#1");

  // Attribute validation.
  CHECK(contains(error_message([] { parse_config(R"(<config><file/></config>)", {}); }),
                 "missing required attribute 'path'"));
  CHECK(contains(
      error_message([] { parse_config(R"(<config><file path=""/></config>)", {}); }),
      "must not be empty"));
  CHECK(contains(error_message(
                     [] { parse_config(R"(<config><file path="/x" mode="bogus"/></config>)", {}); }),
                 "mode must be 'lines' or 'whole'"));
  CHECK(contains(
      error_message([] {
        parse_config(R"(<config><file path="/x" encoding="utf16"/></config>)", {});
      }),
      "encoding must be 'utf8' or 'latin1'"));
  CHECK(contains(error_message([] {
                   parse_config(R"(<config><file path="/x" hash="sha256"/></config>)", {});
                 }),
                 "hash requires an expected value"));
  CHECK(contains(error_message([] {
                   parse_config(R"(<config><file path="/x" exists="maybe"/></config>)", {});
                 }),
                 "attribute 'exists' is not a boolean: maybe"));
  CHECK(contains(error_message([] {
                   parse_config(R"(<config><file path="/x" min_size="abc"/></config>)", {});
                 }),
                 "attribute 'min_size' is not an integer: abc"));
  CHECK(contains(error_message([] {
                   parse_config(R"(<config><process program="/x" timeout="bogus"/></config>)", {});
                 }),
                 "invalid duration: bogus"));
  CHECK(contains(
      error_message([] { parse_config(R"(<config><file path="/x" content_regex="(?="/></config>)", {}); }),
      "RE2"));

  // mode/encoding are case-insensitive.
  config = parse_config(R"(<config><file path="/x" mode="WHOLE" encoding="Latin1" max_bytes="10"/></config>)", {});
  CHECK(first_file(config)->options.mode == "whole");
  CHECK(first_file(config)->options.encoding == "latin1");

  // stop_on_error vs on_error.
  config = parse_config(R"(<config stop_on_error="true"><file path="/x"/></config>)", {});
  CHECK(config.stop_on_error);
  config = parse_config(R"(<config on_error="stop"><file path="/x"/></config>)", {});
  CHECK(config.stop_on_error);
  config = parse_config(R"(<config on_error="CONTINUE"><file path="/x"/></config>)", {});
  CHECK(!config.stop_on_error);
  // stop_on_error wins when both are present.
  config = parse_config(
      R"(<config stop_on_error="false" on_error="stop"><file path="/x"/></config>)", {});
  CHECK(!config.stop_on_error);
  CHECK(contains(error_message([] {
                   parse_config(R"(<config on_error="halt"><file path="/x"/></config>)", {});
                 }),
                 "on_error must be 'stop' or 'continue'"));

  // Process: program/command selection and shlex splitting.
  config = parse_config(R"(<config><process program="/bin/echo"><arg value="one"/><arg>two</arg></process></config>)", {});
  const ProcessTask* process = first_process(config);
  CHECK(process->transport == "stdio");
  CHECK(process->timeout_ms == 5000);
  CHECK(process->program == "/bin/echo");
  CHECK(process->args == std::vector<std::string>({"one", "two"}));

  config = parse_config(R"(<config><process command="/bin/echo 'a b' c&quot;d&quot;"/></config>)", {});
  process = first_process(config);
  CHECK(process->program == "/bin/echo");
  CHECK(process->args == std::vector<std::string>({"a b", "cd"}));

  // Backslash escape keeps a space inside one argument.
  config = parse_config(R"(<config><process command="/bin/echo a\ b"/></config>)", {});
  process = first_process(config);
  CHECK(process->args == std::vector<std::string>({"a b"}));

  // Backslash inside single quotes is literal.
  config = parse_config(R"(<config><process command="/bin/echo 'a\b'"/></config>)", {});
  process = first_process(config);
  CHECK(process->args == std::vector<std::string>({"a\\b"}));

  CHECK(contains(error_message([] {
                   parse_config(R"(<config><process command="/bin/echo 'unterminated"/></config>)", {});
                 }),
                 "unterminated quote in command"));
  CHECK(contains(error_message([] {
                   parse_config(R"(<config><process command="   "/></config>)", {});
                 }),
                 "command is empty"));
  CHECK(contains(error_message([] {
                   parse_config(
                       R"(<config><process program="/x" command="/y"/></config>)", {});
                 }),
                 "use either 'command' or 'program', not both"));
  CHECK(contains(error_message([] { parse_config(R"(<config><process/></config>)", {}); }),
                 "stdio process requires 'program' or 'command'"));
  CHECK(contains(error_message([] {
                   parse_config(R"(<config><process program="/x"><bogus/></process></config>)", {});
                 }),
                 "unsupported process child element: bogus"));

  // stdin from attribute or element text.
  config = parse_config(
      R"(<config><process program="/bin/cat"><stdin value="from-attr"/></process></config>)",
      {});
  CHECK(first_process(config)->stdin_data == "from-attr");
  config = parse_config(
      R"(<config><process program="/bin/cat"><stdin>from-text</stdin></process></config>)",
      {});
  CHECK(first_process(config)->stdin_data == "from-text");

  // tcp/uds transport validation.
  config = parse_config(
      R"(<config><process transport="tcp" host="127.0.0.1" port="9"><send value="hi"/><expect regex="x"/></process></config>)",
      {});
  process = first_process(config);
  CHECK(process->transport == "tcp");
  CHECK(process->host == "127.0.0.1");
  CHECK(process->port == 9);
  CHECK(process->send_data == "hi");
  CHECK(process->expects.size() == 1);

  CHECK(contains(error_message([] {
                   parse_config(R"(<config><process transport="tcp" host="h"/></config>)", {});
                 }),
                 "requires a valid 'port'"));
  CHECK(contains(error_message([] {
                   parse_config(
                       R"(<config><process transport="tcp" host="h" port="70000"/></config>)", {});
                 }),
                 "requires a valid 'port'"));
  CHECK(contains(error_message([] {
                   parse_config(
                       R"(<config><process transport="tcp" host="" port="1"/></config>)", {});
                 }),
                 "must not be empty"));
  CHECK(contains(error_message([] {
                   parse_config(R"(<config><process transport="uds"/></config>)", {});
                 }),
                 "missing required attribute 'path'"));
  CHECK(contains(error_message([] {
                   parse_config(R"(<config><process transport="udp" host="h"/></config>)", {});
                 }),
                 "unsupported transport: udp"));
  CHECK(contains(error_message([] {
                   parse_config(
                       R"(<config><process transport="uds" path="/x"><arg value="no"/></process></config>)",
                       {});
                 }),
                 "unsupported process child element: arg"));

  // Expect validation and timeout inheritance.
  config = parse_config(
      R"(<config><process program="/x" timeout="2s"><expect regex="a"/><expect regex="b" timeout="300ms" stream="STDERR"/></process></config>)",
      {});
  process = first_process(config);
  CHECK(process->expects.size() == 2);
  CHECK(process->expects[0].timeout_ms == 2000);  // inherits the task timeout
  CHECK(process->expects[0].stream == "stdout");
  CHECK(process->expects[1].timeout_ms == 300);
  CHECK(process->expects[1].stream == "stderr");
  CHECK(process->expects[1].matcher != nullptr);

  CHECK(contains(error_message([] {
                   parse_config(R"(<config><process program="/x"><expect/></process></config>)", {});
                 }),
                 "missing required attribute 'regex'"));
  CHECK(contains(error_message([] {
                   parse_config(
                       R"(<config><process program="/x"><expect regex=""/></process></config>)", {});
                 }),
                 "must not be empty"));
  CHECK(contains(error_message([] {
                   parse_config(
                       R"(<config><process program="/x"><expect regex="a" stream="fd"/></process></config>)",
                       {});
                 }),
                 "expect stream must be stdout, stderr, or both"));
  CHECK(contains(error_message([] {
                   parse_config(
                       R"(<config><process program="/x"><expect regex="(?="/></process></config>)", {});
                 }),
                 "RE2"));

  // Empty <arg> text is allowed and preserved in order.
  config = parse_config(
      R"(<config><process program="/x"><arg></arg><arg value="b"/></process></config>)", {});
  CHECK(first_process(config)->args == std::vector<std::string>({"", "b"}));
}

void test_token_resolution() {
  Config config;
  TokenMap tokens;
  tokens.emplace("__T0__", TokenValue{Value(std::string("named")), "named"});
  tokens.emplace("__T1__", TokenValue{Value(true), "true"});
  tokens.emplace("__T2__", TokenValue{Value(int64_t{640}), "640"});
  tokens.emplace("__T3__", TokenValue{Value(std::string("yes")), "yes"});
  tokens.emplace("__T4__", TokenValue{Value(std::nullptr_t{}), ""});
  tokens.emplace("__T5__", TokenValue{Value(std::string("app.log")), "app.log"});
  tokens.emplace("__T6__", TokenValue{Value(std::string("(?i)^err$")), "(?i)^err$"});

  config = parse_config(
      R"(<config><file id="__T0__" path="/x" exists="__T1__" min_size="__T2__"/></config>)",
      tokens);
  const FileTask* file = first_file(config);
  CHECK(file->id == "named");
  CHECK(file->options.exists.has_value() && *file->options.exists);
  CHECK(file->options.min_size.has_value() && *file->options.min_size == 640);

  // Text tokens feed the same bool/int parsers.
  config = parse_config(R"(<config><file path="/x" exists="__T3__"/></config>)", tokens);
  CHECK(first_file(config)->options.exists.has_value());
  CHECK(*first_file(config)->options.exists);

  // A null token is not a boolean.
  CHECK(contains(error_message([&] {
                   parse_config(R"(<config><file path="/x" exists="__T4__"/></config>)", tokens);
                 }),
                 "is not a boolean"));

  // Embedded tokens use the stringified form and keep surrounding text.
  config = parse_config(R"(<config><file path="/logs/__T5__" id="f-__T5__-x"/></config>)", tokens);
  file = first_file(config);
  CHECK(file->options.path == "/logs/app.log");
  CHECK(file->id == "f-app.log-x");

  // Regex tokens compile inline-flag patterns via RE2.
  config = parse_config(
      R"(<config><file path="/x" content_regex="__T6__"/></config>)", tokens);
  CHECK(first_file(config)->content_matcher != nullptr);
  CHECK(first_file(config)->content_matcher->full_match("ERR"));

  // Durations accept int tokens directly and text tokens via parsing.
  TokenMap timeout_tokens = token("__D__", Value(int64_t{250}), "250");
  config = parse_config(R"(<config><process program="/x" timeout="__D__"/></config>)",
                        timeout_tokens);
  CHECK(first_process(config)->timeout_ms == 250);
  timeout_tokens = token("__D__", Value(std::string("3s")), "3s");
  config = parse_config(R"(<config><process program="/x" timeout="__D__"/></config>)",
                        timeout_tokens);
  CHECK(first_process(config)->timeout_ms == 3000);

  // An int token embedded in text stringifies into the command.
  TokenMap cmd_tokens = token("__N__", Value(int64_t{42}), "42");
  config = parse_config(R"(<config><process command="/bin/echo n=__N__"/></config>)",
                        cmd_tokens);
  CHECK(first_process(config)->args == std::vector<std::string>({"n=42"}));

  // Tokens that appear nowhere in the XML are simply unused.
  config = parse_config(R"(<config><file path="/x"/></config>)",
                        token("__UNUSED__", Value(int64_t{1}), "1"));
  CHECK(config.tasks.size() == 1);
}

}  // namespace pyinframe_tests
