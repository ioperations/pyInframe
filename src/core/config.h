#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

#include "core/file_checker.h"
#include "core/value.h"

namespace pyinframe {

class RegexMatcher;

class ConfigError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

struct TokenValue {
  Value whole;
  std::string embedded;
};

using TokenMap = std::map<std::string, TokenValue>;

struct ExpectTask {
  std::string regex;
  std::string stream = "stdout";
  int timeout_ms = 5000;
  std::shared_ptr<RegexMatcher> matcher;
};

struct FileTask {
  std::string id;
  FileCheckOptions options;
  std::shared_ptr<RegexMatcher> content_matcher;
};

struct ProcessTask {
  std::string id;
  std::string transport = "stdio";
  std::string program;
  std::vector<std::string> args;
  std::string stdin_data;
  std::string host;
  int port = 0;
  std::string socket_path;
  std::string send_data;
  int timeout_ms = 5000;
  std::vector<ExpectTask> expects;
};

using Task = std::variant<FileTask, ProcessTask>;

struct Config {
  bool stop_on_error = false;
  std::vector<Task> tasks;
};

Config parse_config(const std::string& xml, const TokenMap& tokens);
int parse_duration_ms(const std::string& value);

}  // namespace pyinframe
