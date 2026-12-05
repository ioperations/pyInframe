#pragma once

#include <string>
#include <vector>

#include "core/config.h"

namespace pyinframe {

struct Result {
  std::string id;
  std::string type;
  bool ok = false;
  std::string message;
  int exit_code = -1;
  bool timed_out = false;
  std::string stdout_data;
  std::string stderr_data;
  std::vector<std::string> matches;
};

struct Report {
  bool ok = true;
  std::vector<Result> results;
};

Report run_config(const Config& config);

}  // namespace pyinframe
