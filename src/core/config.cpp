#include "core/config.h"

#include <pugixml.hpp>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <optional>
#include <sstream>
#include <string_view>

#include "core/regex_matcher.h"

namespace pyinframe {
namespace {

std::string lowercase(std::string value) {
  std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
    return static_cast<char>(std::tolower(ch));
  });
  return value;
}

std::string location(const std::string& xml, std::ptrdiff_t offset) {
  if (offset < 0) {
    return "<unknown location>";
  }
  std::size_t line = 1;
  std::size_t column = 1;
  const std::size_t limit = std::min<std::size_t>(static_cast<std::size_t>(offset), xml.size());
  for (std::size_t index = 0; index < limit; ++index) {
    if (xml[index] == '\n') {
      ++line;
      column = 1;
    } else {
      ++column;
    }
  }
  return "line " + std::to_string(line) + ", column " + std::to_string(column);
}

std::optional<bool> parse_bool_text(std::string value) {
  value = lowercase(value);
  if (value == "true" || value == "1" || value == "yes" || value == "on") {
    return true;
  }
  if (value == "false" || value == "0" || value == "no" || value == "off") {
    return false;
  }
  return std::nullopt;
}

std::optional<bool> value_to_bool(const Value& value) {
  if (const auto* flag = std::get_if<bool>(&value)) {
    return *flag;
  }
  if (const auto* number = std::get_if<int64_t>(&value)) {
    return *number != 0;
  }
  if (const auto* text = std::get_if<std::string>(&value)) {
    return parse_bool_text(*text);
  }
  return std::nullopt;
}

std::optional<int64_t> value_to_int(const Value& value) {
  if (const auto* number = std::get_if<int64_t>(&value)) {
    return *number;
  }
  if (const auto* flag = std::get_if<bool>(&value)) {
    return *flag ? 1 : 0;
  }
  if (const auto* text = std::get_if<std::string>(&value)) {
    if (text->empty()) {
      return std::nullopt;
    }
    errno = 0;
    char* end = nullptr;
    const long long parsed = std::strtoll(text->c_str(), &end, 10);
    if (errno != 0 || end == text->c_str() || *end != '\0') {
      return std::nullopt;
    }
    return static_cast<int64_t>(parsed);
  }
  return std::nullopt;
}

class Resolver {
 public:
  struct Resolved {
    bool whole = false;
    Value value = std::string();
    std::string text;
  };

  Resolver(const std::string& xml, const TokenMap& tokens) : xml_(xml), tokens_(tokens) {}

  Resolved resolve(const std::string& raw) const {
    const auto exact = tokens_.find(raw);
    if (exact != tokens_.end()) {
      return {true, exact->second.whole, to_string(exact->second.whole)};
    }

    std::string replaced;
    replaced.reserve(raw.size());
    bool changed = false;
    std::size_t index = 0;
    while (index < raw.size()) {
      bool matched = false;
      for (const auto& entry : tokens_) {
        const std::string& token = entry.first;
        if (raw.size() - index >= token.size() &&
            raw.compare(index, token.size(), token) == 0) {
          replaced += entry.second.embedded;
          index += token.size();
          matched = true;
          changed = true;
          break;
        }
      }
      if (!matched) {
        replaced += raw[index++];
      }
    }

    if (!changed) {
      return {false, Value(raw), raw};
    }
    return {false, Value(replaced), replaced};
  }

  std::optional<Resolved> optional_attr(const pugi::xml_node& node, const char* name) const {
    const pugi::xml_attribute attribute = node.attribute(name);
    if (!attribute) {
      return std::nullopt;
    }
    return resolve(attribute.value());
  }

  Resolved required_attr(const pugi::xml_node& node, const char* name) const {
    const auto attribute = optional_attr(node, name);
    if (!attribute.has_value()) {
      fail(node, std::string("missing required attribute '") + name + "'");
    }
    return *attribute;
  }

  std::optional<std::string> optional_string(const pugi::xml_node& node,
                                             const char* name) const {
    const auto attribute = optional_attr(node, name);
    if (!attribute.has_value()) {
      return std::nullopt;
    }
    return attribute->text;
  }

  std::string string_attr(const pugi::xml_node& node, const char* name, bool required,
                          const std::string& fallback = "") const {
    const auto attribute = optional_attr(node, name);
    if (!attribute.has_value()) {
      if (required) {
        fail(node, std::string("missing required attribute '") + name + "'");
      }
      return fallback;
    }
    return attribute->text;
  }

  std::optional<bool> bool_attr(const pugi::xml_node& node, const char* name) const {
    const auto attribute = optional_attr(node, name);
    if (!attribute.has_value()) {
      return std::nullopt;
    }
    const auto parsed = value_to_bool(attribute->value);
    if (!parsed.has_value()) {
      fail(node, std::string("attribute '") + name + "' is not a boolean: " + attribute->text);
    }
    return *parsed;
  }

  std::optional<int64_t> int_attr(const pugi::xml_node& node, const char* name) const {
    const auto attribute = optional_attr(node, name);
    if (!attribute.has_value()) {
      return std::nullopt;
    }
    const auto parsed = value_to_int(attribute->value);
    if (!parsed.has_value()) {
      fail(node, std::string("attribute '") + name + "' is not an integer: " + attribute->text);
    }
    return *parsed;
  }

  std::optional<int> duration_attr(const pugi::xml_node& node, const char* name) const {
    const auto attribute = optional_attr(node, name);
    if (!attribute.has_value()) {
      return std::nullopt;
    }
    if (const auto* number = std::get_if<int64_t>(&attribute->value)) {
      return static_cast<int>(*number);
    }
    try {
      return parse_duration_ms(attribute->text);
    } catch (const ConfigError& error) {
      fail(node, std::string("attribute '") + name + "': " + error.what());
    }
  }

  std::string element_text(const pugi::xml_node& node) const {
    return resolve(node.text().as_string()).text;
  }

  std::shared_ptr<RegexMatcher> compile_regex(const pugi::xml_node& node,
                                              const std::string& pattern) const {
    try {
      return std::make_shared<RegexMatcher>(pattern);
    } catch (const RegexError& error) {
      fail(node, error.what());
    }
  }

  [[noreturn]] void fail(const pugi::xml_node& node, const std::string& message) const {
    throw ConfigError(location(xml_, node.offset_debug()) + ": " + message);
  }

 private:
  const std::string& xml_;
  const TokenMap& tokens_;
};

std::vector<std::string> split_command(const std::string& input, const Resolver& resolver,
                                       const pugi::xml_node& node) {
  std::vector<std::string> parts;
  std::string current;
  bool single_quote = false;
  bool double_quote = false;
  bool escaped = false;

  for (const char ch : input) {
    if (escaped) {
      current += ch;
      escaped = false;
      continue;
    }
    if (ch == '\\' && !single_quote) {
      escaped = true;
      continue;
    }
    if (ch == '\'' && !double_quote) {
      single_quote = !single_quote;
      continue;
    }
    if (ch == '"' && !single_quote) {
      double_quote = !double_quote;
      continue;
    }
    if (std::isspace(static_cast<unsigned char>(ch)) && !single_quote && !double_quote) {
      if (!current.empty()) {
        parts.push_back(current);
        current.clear();
      }
      continue;
    }
    current += ch;
  }

  if (escaped) {
    current += '\\';
  }
  if (single_quote || double_quote) {
    resolver.fail(node, "unterminated quote in command");
  }
  if (!current.empty()) {
    parts.push_back(current);
  }
  return parts;
}

std::string require_nonempty(const Resolver& resolver, const pugi::xml_node& node,
                             const char* name, const std::string& value) {
  if (value.empty()) {
    resolver.fail(node, std::string("attribute '") + name + "' must not be empty");
  }
  return value;
}

FileTask parse_file(const pugi::xml_node& node, const Resolver& resolver, int& counter) {
  FileTask task;
  task.id = resolver.string_attr(node, "id", false, "");
  if (task.id.empty()) {
    task.id = resolver.string_attr(node, "name", false, "");
  }
  if (task.id.empty()) {
    task.id = "file#" + std::to_string(counter++);
  }

  task.options.path = require_nonempty(
      resolver, node, "path", resolver.string_attr(node, "path", true));
  task.options.exists = resolver.bool_attr(node, "exists");
  task.options.is_file = resolver.bool_attr(node, "is_file");
  task.options.min_size = resolver.int_attr(node, "min_size");
  task.options.max_size = resolver.int_attr(node, "max_size");
  task.options.hash_algo = resolver.string_attr(node, "hash", false, "");
  task.options.expected_hash = resolver.string_attr(node, "expected", false, "");
  task.options.content_regex = resolver.string_attr(node, "content_regex", false, "");
  task.options.mode = lowercase(resolver.string_attr(node, "mode", false, "lines"));
  task.options.encoding = lowercase(resolver.string_attr(node, "encoding", false, "utf8"));
  task.options.max_bytes = resolver.int_attr(node, "max_bytes").value_or(0);

  if (task.options.mode != "lines" && task.options.mode != "whole") {
    resolver.fail(node, "mode must be 'lines' or 'whole'");
  }
  if (task.options.encoding != "utf8" && task.options.encoding != "latin1") {
    resolver.fail(node, "encoding must be 'utf8' or 'latin1'");
  }
  if (!task.options.hash_algo.empty() && task.options.expected_hash.empty()) {
    resolver.fail(node, "hash requires an expected value");
  }
  if (!task.options.content_regex.empty()) {
    task.content_matcher = resolver.compile_regex(node, task.options.content_regex);
  }
  return task;
}

ProcessTask parse_process(const pugi::xml_node& node, const Resolver& resolver,
                          int& counter) {
  ProcessTask task;
  task.id = resolver.string_attr(node, "id", false, "");
  if (task.id.empty()) {
    task.id = resolver.string_attr(node, "name", false, "");
  }
  if (task.id.empty()) {
    task.id = "process#" + std::to_string(counter++);
  }
  task.transport = lowercase(resolver.string_attr(node, "transport", false, "stdio"));
  task.timeout_ms = resolver.duration_attr(node, "timeout").value_or(5000);

  if (task.transport == "stdio") {
    const auto command = resolver.optional_string(node, "command");
    const auto program = resolver.optional_string(node, "program");
    if (command.has_value() && program.has_value()) {
      resolver.fail(node, "use either 'command' or 'program', not both");
    }
    if (command.has_value()) {
      const auto parts = split_command(*command, resolver, node);
      if (parts.empty()) {
        resolver.fail(node, "command is empty");
      }
      task.program = require_nonempty(resolver, node, "command", parts.front());
      task.args.assign(parts.begin() + 1, parts.end());
    } else if (program.has_value()) {
      task.program = require_nonempty(resolver, node, "program", *program);
    } else {
      resolver.fail(node, "stdio process requires 'program' or 'command'");
    }

    for (pugi::xml_node child = node.first_child(); child;
         child = child.next_sibling()) {
      if (child.type() != pugi::node_element) {
        continue;
      }
      const std::string name = child.name();
      if (name == "arg") {
        const auto value = resolver.optional_attr(child, "value");
        task.args.push_back(value.has_value() ? value->text : resolver.element_text(child));
      } else if (name == "stdin") {
        const auto value = resolver.optional_attr(child, "value");
        task.stdin_data = value.has_value() ? value->text : resolver.element_text(child);
      } else if (name != "expect") {
        resolver.fail(child, "unsupported process child element: " + name);
      }
    }
  } else if (task.transport == "tcp") {
    task.host = require_nonempty(
        resolver, node, "host", resolver.string_attr(node, "host", true));
    const auto port = resolver.int_attr(node, "port");
    if (!port.has_value() || *port < 0 || *port > 65535) {
      resolver.fail(node, "tcp process requires a valid 'port'");
    }
    task.port = static_cast<int>(*port);
  } else if (task.transport == "uds") {
    task.socket_path = require_nonempty(
        resolver, node, "path", resolver.string_attr(node, "path", true));
  } else {
    resolver.fail(node, "unsupported transport: " + task.transport);
  }

  if (task.transport != "stdio") {
    for (pugi::xml_node child = node.first_child(); child;
         child = child.next_sibling()) {
      if (child.type() != pugi::node_element) {
        continue;
      }
      const std::string name = child.name();
      if (name == "send") {
        const auto value = resolver.optional_attr(child, "value");
        task.send_data = value.has_value() ? value->text : resolver.element_text(child);
      } else if (name != "expect") {
        resolver.fail(child, "unsupported process child element: " + name);
      }
    }
  }

  for (pugi::xml_node child = node.first_child(); child;
       child = child.next_sibling()) {
    if (child.type() != pugi::node_element || std::string(child.name()) != "expect") {
      continue;
    }
    ExpectTask expect;
    expect.regex = require_nonempty(
        resolver, child, "regex", resolver.string_attr(child, "regex", true));
    expect.stream = lowercase(resolver.string_attr(child, "stream", false, "stdout"));
    expect.timeout_ms = resolver.duration_attr(child, "timeout").value_or(task.timeout_ms);
    if (expect.stream != "stdout" && expect.stream != "stderr" &&
        expect.stream != "both") {
      resolver.fail(child, "expect stream must be stdout, stderr, or both");
    }
    expect.matcher = resolver.compile_regex(child, expect.regex);
    task.expects.push_back(std::move(expect));
  }

  return task;
}

}  // namespace

int parse_duration_ms(const std::string& value) {
  std::string text = value;
  text.erase(std::remove_if(text.begin(), text.end(),
                            [](unsigned char ch) { return std::isspace(ch) != 0; }),
             text.end());
  if (text.empty()) {
    throw ConfigError("empty duration");
  }

  int multiplier = 1;
  if (text.size() >= 2 && text.compare(text.size() - 2, 2, "ms") == 0) {
    text.resize(text.size() - 2);
    multiplier = 1;
  } else if (!text.empty() && text.back() == 's') {
    text.pop_back();
    multiplier = 1000;
  } else if (!text.empty() && text.back() == 'm') {
    text.pop_back();
    multiplier = 60 * 1000;
  }

  if (text.empty()) {
    throw ConfigError("invalid duration: " + value);
  }

  errno = 0;
  char* end = nullptr;
  const long long parsed = std::strtoll(text.c_str(), &end, 10);
  if (errno != 0 || end == text.c_str() || *end != '\0' || parsed < 0) {
    throw ConfigError("invalid duration: " + value);
  }
  // Guard before multiplying: parsed can be up to LLONG_MAX.
  if (parsed > 2147483647LL / multiplier) {
    throw ConfigError("duration is too large: " + value);
  }
  return static_cast<int>(parsed * multiplier);
}

Config parse_config(const std::string& xml, const TokenMap& tokens) {
  pugi::xml_document document;
  const pugi::xml_parse_result result = document.load_string(
      xml.c_str(), pugi::parse_default | pugi::parse_ws_pcdata);
  if (!result) {
    throw ConfigError("XML parse error at " + location(xml, result.offset) + ": " +
                      result.description());
  }

  const pugi::xml_node root = document.child("config");
  if (!root) {
    throw ConfigError("XML root element must be <config>");
  }

  Config config;
  const Resolver resolver(xml, tokens);
  if (const auto stop = resolver.bool_attr(root, "stop_on_error")) {
    config.stop_on_error = *stop;
  } else if (const auto on_error = resolver.optional_string(root, "on_error")) {
    const std::string mode = lowercase(*on_error);
    if (mode == "stop") {
      config.stop_on_error = true;
    } else if (mode == "continue") {
      config.stop_on_error = false;
    } else {
      resolver.fail(root, "on_error must be 'stop' or 'continue'");
    }
  }

  int counter = 0;
  for (pugi::xml_node node = root.first_child(); node; node = node.next_sibling()) {
    if (node.type() != pugi::node_element) {
      continue;
    }
    const std::string name = node.name();
    if (name == "file") {
      config.tasks.emplace_back(parse_file(node, resolver, counter));
    } else if (name == "process") {
      config.tasks.emplace_back(parse_process(node, resolver, counter));
    } else {
      resolver.fail(node, "unsupported task element: " + name);
    }
  }

  return config;
}

}  // namespace pyinframe
