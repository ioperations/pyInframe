#include "core/engine.h"

#include <algorithm>
#include <variant>

#include "core/file_checker.h"
#include "core/ipc.h"
#include "core/regex_matcher.h"

namespace pyinframe {
namespace {

Result run_file_task(const FileTask& task) {
  Result result;
  result.id = task.id;
  result.type = "file";

  try {
    const FileCheckResult check = check_file(task.options, task.content_matcher.get());
    result.ok = check.ok;
    result.message = check.message;
  } catch (const std::exception& error) {
    result.ok = false;
    result.message = error.what();
  }
  return result;
}

std::string error_text(const IoResult& io) {
  if (!io.error.empty()) {
    return io.error;
  }
  return "process failed";
}

Result run_process_task(const ProcessTask& task) {
  Result result;
  result.id = task.id;
  result.type = "process";

  IoResult io;
  if (task.transport == "stdio") {
    ProcessOptions options;
    options.program = task.program;
    options.args = task.args;
    options.stdin_data = task.stdin_data;
    options.timeout_ms = task.timeout_ms;
    io = run_process(options);
  } else {
    SocketOptions options;
    options.transport = task.transport;
    options.host = task.host;
    options.port = task.port;
    options.path = task.socket_path;
    options.send_data = task.send_data;
    options.timeout_ms = task.timeout_ms;
    io = run_socket(options);
  }

  result.exit_code = io.exit_code;
  result.timed_out = io.timed_out;
  result.stdout_data = io.stdout_data;
  result.stderr_data = io.stderr_data;
  result.ok = io.ok;

  if (!io.ok) {
    result.message = error_text(io);
  }

  for (const ExpectTask& expect : task.expects) {
    if (expect.matcher == nullptr) {
      result.ok = false;
      result.message = "expectation was not compiled";
      continue;
    }

    std::string haystack;
    if (expect.stream == "stdout") {
      haystack = io.stdout_data;
    } else if (expect.stream == "stderr") {
      haystack = io.stderr_data;
    } else {
      haystack = io.stdout_data;
      if (!haystack.empty() && !io.stderr_data.empty()) {
        haystack.push_back('\n');
      }
      haystack += io.stderr_data;
    }

    const MatchResult match = expect.matcher->match(haystack);
    if (!match.matched) {
      result.ok = false;
      if (!result.message.empty()) {
        result.message += "; ";
      }
      result.message += "expectation did not match (" + expect.stream + "): " + expect.regex;
    } else {
      result.matches.push_back(match.text);
    }
  }

  if (result.ok && result.message.empty()) {
    result.message = task.transport == "stdio" ? "process completed" : "socket exchange completed";
  }
  return result;
}

}  // namespace

Report run_config(const Config& config) {
  Report report;
  report.ok = true;

  for (const Task& task : config.tasks) {
    Result result = std::visit(
        [](const auto& value) -> Result {
          using T = std::decay_t<decltype(value)>;
          if constexpr (std::is_same_v<T, FileTask>) {
            return run_file_task(value);
          } else {
            return run_process_task(value);
          }
        },
        task);

    if (!result.ok) {
      report.ok = false;
    }
    report.results.push_back(std::move(result));
    if (!report.results.back().ok && config.stop_on_error) {
      break;
    }
  }

  return report;
}

}  // namespace pyinframe
