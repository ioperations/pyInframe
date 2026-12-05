#include <pybind11/pybind11.h>
#include <pybind11/stl.h>

#include <cstdint>
#include <string>

#include "core/config.h"
#include "core/engine.h"
#include "core/file_checker.h"
#include "core/regex_matcher.h"

namespace py = pybind11;
using namespace pyinframe;

namespace {

class Engine {
 public:
  explicit Engine(Config config) : config_(std::move(config)) {}

  Report run() const { return run_config(config_); }

 private:
  Config config_;
};

TokenMap token_map_from_python(const py::dict& values) {
  TokenMap tokens;
  for (const auto& item : values) {
    const std::string token = py::str(item.first).cast<std::string>();
    const py::dict record = py::reinterpret_borrow<py::dict>(item.second);
    const std::string kind = record["kind"].cast<std::string>();
    const std::string text = record["text"].cast<std::string>();
    const py::object payload = record["value"];

    Value whole = std::string();
    if (kind == "null") {
      whole = nullptr;
    } else if (kind == "bool") {
      whole = payload.cast<bool>();
    } else if (kind == "int") {
      whole = payload.cast<int64_t>();
    } else if (kind == "float") {
      whole = payload.cast<double>();
    } else if (kind == "str" || kind == "path" || kind == "regex" || kind == "object") {
      whole = payload.cast<std::string>();
    } else {
      throw py::value_error("unsupported token kind: " + kind);
    }

    tokens.emplace(token, TokenValue{std::move(whole), text});
  }
  return tokens;
}

}  // namespace

PYBIND11_MODULE(_pyinframe, m) {
  m.doc() = "Native core for pyinframe: XML config, RE2 matching, file checks, and IPC.";

  py::register_exception<ConfigError>(m, "ConfigError");
  py::register_exception<RegexError>(m, "RegexError");
  py::register_exception<FileCheckError>(m, "FileCheckError");

  py::class_<Config>(m, "Config")
      .def(py::init<>())
      .def_readwrite("stop_on_error", &Config::stop_on_error)
      .def_property_readonly("task_count",
                             [](const Config& config) { return config.tasks.size(); });

  py::class_<Result>(m, "Result")
      .def_readonly("id", &Result::id)
      .def_readonly("type", &Result::type)
      .def_readonly("ok", &Result::ok)
      .def_readonly("message", &Result::message)
      .def_readonly("exit_code", &Result::exit_code)
      .def_readonly("timed_out", &Result::timed_out)
      .def_readonly("stdout", &Result::stdout_data)
      .def_readonly("stderr", &Result::stderr_data)
      .def_readonly("matches", &Result::matches);

  py::class_<Report>(m, "Report")
      .def_readonly("ok", &Report::ok)
      .def_readonly("results", &Report::results)
      .def("__repr__", [](const Report& report) {
        return "<Report ok=" + std::string(report.ok ? "true" : "false") +
               " results=" + std::to_string(report.results.size()) + ">";
      });

  py::class_<Engine>(m, "Engine")
      .def(py::init<Config>())
      .def("run", [](Engine& engine) {
        py::gil_scoped_release release;
        return engine.run();
      });

  m.def("load_config",
        [](const std::string& xml, const py::dict& values) {
          return parse_config(xml, token_map_from_python(values));
        },
        py::arg("xml"), py::arg("values"));

  m.def("parse_duration_ms", &parse_duration_ms, py::arg("value"));

  m.attr("__version__") = "0.1.0";
}
