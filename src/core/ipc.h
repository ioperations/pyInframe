#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace pyinframe {

struct ProcessOptions {
  std::string program;
  std::vector<std::string> args;
  std::string stdin_data;
  int timeout_ms = 5000;
  std::size_t max_output = 8 * 1024 * 1024;
};

struct SocketOptions {
  std::string transport;
  std::string host;
  int port = 0;
  std::string path;
  std::string send_data;
  int timeout_ms = 5000;
  std::size_t max_receive = 8 * 1024 * 1024;
};

struct IoResult {
  bool ok = true;
  bool timed_out = false;
  int exit_code = -1;
  std::string stdout_data;
  std::string stderr_data;
  std::string error;
};

IoResult run_process(const ProcessOptions& options);
IoResult run_socket(const SocketOptions& options);

}  // namespace pyinframe
