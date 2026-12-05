# pyInframe

[![CI](https://github.com/ioperations/pyInframe/actions/workflows/ci.yml/badge.svg)](https://github.com/ioperations/pyInframe/actions/workflows/ci.yml)

Declarative XML checks with Python expressions and a native C++ engine.

pyInframe lets you describe checks for files, processes, TCP sockets, and Unix
domain sockets in XML, while using normal Python expressions for values:

```xml
<config>
  <file id="log"
        path="$$log_dir$$/app.log"
        exists="true"
        hash="sha256"
        expected="$$expected_hash$$"
        content_regex="^ERROR\s+\d+$"/>

  <process id="echo" program="/bin/echo">
    <arg value="ACK:42"/>
    <expect regex="ACK:\d+"/>
  </process>
</config>
```

`$$...$$` blocks are evaluated in Python before the XML is parsed. The result
is a typed token stream, so paths, numbers, booleans, regexes, and nested
objects keep their types and are not flattened into strings prematurely. The
native C++ core then parses the tokenized XML, compiles RE2 patterns, and runs
the checks.

> Status: early scaffold (`0.1.0`). The API and config format may still change.

## Features

- XML configuration with Python-evaluated values.
- File checks: existence, file type, size limits, SHA-256/MD5 hashes, and
  content regexes.
- Process checks over stdio, TCP, and Unix domain sockets.
- Hierarchical Python references: attribute chains, dict/list indexing, and
  method calls.
- Type-preserving value tokens with no XML-escape/round-trip loss.
- RE2-based regular expressions with Python flag mapping.
- Native C++ engine exposed through pybind11; the GIL is released while
  executing checks.
- Dependencies fetched by CMake (`FetchContent`); no system
  RE2/pugixml/OpenSSL/Abseil libraries are required.

## Requirements

- Python 3.9 or newer.
- CMake 3.22 or newer.
- A C++17 compiler.
- macOS or Linux. The IPC layer uses POSIX `fork`, pipes, and Unix sockets.
- Network access on the first CMake configure, because C++ dependencies are
  downloaded from GitHub.

## Installation

Install from a checkout:

```bash
python3 -m pip install -e .
```

The first build downloads Abseil, RE2, pugixml, and digestpp with CMake
`FetchContent`, so it takes longer than later builds.

For tests and development tools:

```bash
python3 -m pip install -e ".[test]"
python3 -m pytest -q
```

## Quick start

```python
import tempfile
from pathlib import Path

import pyinframe

with tempfile.TemporaryDirectory() as directory:
    log = Path(directory) / "app.log"
    log.write_text("started\nERROR 42\n", encoding="utf-8")

    xml = r"""
    <config>
      <file id="log" path="$$log_path$$" exists="true"
            content_regex="^ERROR\s+\d+$"/>

      <process id="echo" program="/bin/echo">
        <arg value="ACK:42"/>
        <expect regex="ACK:\d+"/>
      </process>
    </config>
    """

    report = pyinframe.run(xml, {"log_path": log})
    print(report.ok)

    for result in report.results:
        print(f"{result.id} [{result.type}] ok={result.ok}: {result.message}")
```

Output:

```text
True
log [file] ok=True: content matched at line 2
echo [process] ok=True: process completed
```

`run()` accepts either XML text or a path to an XML file. If the `globals`
mapping is omitted, pyInframe collects the caller's globals automatically; pass
`locals()` inside a function or `globals()` at module scope when you want to be
explicit.

## Configuration

The root element must be `<config>`. It can control error handling:

```xml
<config stop_on_error="true">
  ...
</config>
```

- `stop_on_error="true|false"`
- `on_error="stop|continue"` is an alternative spelling.

`run(..., stop_on_error=...)` overrides the value for one execution.

### `<file>`

| Attribute | Default | Description |
| --- | --- | --- |
| `id` / `name` | `file#N` | Identifier used in the report. |
| `path` | required | Path to inspect. |
| `exists` | presence required | `true` asserts the path exists; `false` asserts it is absent. |
| `is_file` | unset | `true`/`false` asserts regular-file status. |
| `min_size` | unset | Minimum size in bytes. |
| `max_size` | unset | Maximum size in bytes. |
| `hash` | unset | `sha256` or `md5`. |
| `expected` | required with `hash` | Expected hex digest; comparison is case-insensitive. |
| `content_regex` | unset | RE2 pattern for file content. |
| `mode` | `lines` | `lines` or `whole`. `whole` requires `max_bytes`. |
| `encoding` | `utf8` | `utf8` or `latin1`. UTF-8 is validated. |
| `max_bytes` | `0` | Byte cap for whole-file matching and line scanning. |

Examples:

```xml
<file id="present" path="$$log_path$$" exists="true"/>
<file id="absent" path="$$cache_path$$" exists="false"/>
<file id="small" path="$$log_path$$" min_size="10" max_size="1048576"/>
<file id="checksum" path="$$log_path$$" hash="sha256" expected="$$digest$$"/>
<file id="content" path="$$log_path$$" content_regex="^ERROR\s+\d+$"/>
<file id="whole" path="$$log_path$$" mode="whole" max_bytes="65536"
      content_regex="ERROR\s+\d+"/>
```

In `lines` mode the file is split on newlines and a trailing `\r` is removed;
matching is unanchored, so use `^...$` when the whole line must match. In
`whole` mode the entire file is matched as one string, and `max_bytes` is
mandatory.

### `<process>`

| Attribute | Default | Description |
| --- | --- | --- |
| `id` / `name` | `process#N` | Identifier used in the report. |
| `transport` | `stdio` | `stdio`, `tcp`, or `uds`. |
| `timeout` | `5000ms` | `ms`, `s`, `m`, or a bare number of milliseconds. |
| `program` | — | Executable for stdio transports. |
| `command` | — | Command string for stdio; parsed with shlex-like quoting. |
| `host` | — | TCP host. |
| `port` | — | TCP port. |
| `path` | — | Unix domain socket path for `uds`. |

`program` and `command` are mutually exclusive. Use one or the other.

Children:

| Element | Transport | Description |
| --- | --- | --- |
| `<arg value="..."/>` | stdio | Append an argument. |
| `<stdin>...</stdin>` / `<stdin value="..."/>` | stdio | Provide stdin data. |
| `<send value="..."/>` | tcp, uds | Send data after connecting. |
| `<expect regex="..." stream="..."/>` | all | Assert that output matches an RE2 pattern. `stream` is `stdout`, `stderr`, or `both`. |

`stream` defaults to `stdout`. For TCP/UDS, the received data is available as
stdout. A process check reports `exit_code`, `timed_out`, `stdout`, `stderr`,
and every matched expectation in `matches`.

Examples:

```xml
<process id="echo" program="/bin/echo">
  <arg value="ACK:42"/>
  <expect regex="ACK:\d+"/>
</process>

<process id="stdin" program="/bin/cat">
  <stdin>hello</stdin>
  <expect regex="hello"/>
</process>

<process id="shell" command="/bin/echo 'HELLO WORLD'">
  <expect regex="HELLO WORLD"/>
</process>

<process id="tcp" transport="tcp" host="127.0.0.1" port="$$port$$" timeout="5s">
  <send value="PING"/>
  <expect regex="PONG"/>
</process>

<process id="uds" transport="uds" path="$$socket_path$$">
  <send value="PING"/>
  <expect regex="PONG"/>
</process>
```

### Reports

`pyinframe.run()` returns a `Report`:

- `report.ok`: `True` when every task passed.
- `report.results`: one `Result` per task, in config order.

Each `Result` exposes:

- `id`, `type` (`"file"` or `"process"`)
- `ok`, `message`
- `exit_code`, `timed_out`
- `stdout`, `stderr`
- `matches` (matched expectation text)

## Expressions

Blocks are delimited by `$$...$$`. For example, with `base` a `pathlib.Path`:

```xml
<file path="$$base / 'app.log'$$"/>
<file path="$$config.logs['app']$$"/>
<file path="$$base$$/app.log"/>
```

A block may contain a full expression or a simple statement block. The last
expression is the block's value:

```xml
<file path="$$name = 'app.log'; '/var/log/' + name$$"/>
```

Statement blocks share a namespace seeded from a copy of the user's globals, so
blocks can define temporary variables, but user globals are never mutated.

### Types

Whole-value tokens preserve scalar types (PathLike and `re.Pattern` become their string forms); embedded tokens use `str()`:

```xml
<file path="$$path$$"/>               <!-- PathLike becomes its string path -->
<file path="$$base$$/app.log"/>       <!-- embedded: str(base) -->
<file min_size="$$min_size$$"/>       <!-- whole: int preserved -->
<file path="min=$$min_size$$"/>       <!-- embedded: "min=42" -->
```

Supported leaf types are `str`, `bool`, `int`, `float`, `None`, `os.PathLike`,
and `re.Pattern`. Lists, dicts, and custom objects become strings: `str()`
when embedded and `repr()` when used as a whole value. `None` embeds as an
empty string.

### Hierarchical references

References are ordinary Python expressions, so attribute chains, indexing, and
method calls all work:

```python
class Service:
    def __init__(self, host, port):
        self.host = host
        self.port = port

    def endpoint(self):
        return f"{self.host}:{self.port}"


class App:
    def __init__(self, log_dir):
        self.config = {"log_dir": log_dir}
        self.services = {"api": Service("127.0.0.1", 8080)}

    def service(self, name):
        return self.services[name]


app = App("/tmp")
```

```xml
<config>
  <file path="$$app.config['log_dir']$$/app.log" exists="true"/>

  <process program="/bin/echo">
    <arg value="$$app.services['api'].endpoint()$$"/>
    <expect regex="127\.0\.0\.1:8080"/>
  </process>

  <process program="/bin/echo">
    <arg value="$$app.service('api').host$$"/>
    <expect regex="127\.0\.0\.1"/>
  </process>
</config>
```

### Escaping and scanning

- `\$\$` produces a literal `$$`.
- Comments (`<!-- ... -->`), CDATA, and processing instructions (`<?...?>`) are
  copied through without evaluating blocks inside them.
- A block ends at the first unescaped `$$`; nesting is not supported.
- Template errors include the config filename and line/column when available.

## Regular expressions

All patterns use RE2, not Python's `re` engine. This keeps matching linear-time
and bounded, but RE2 does not support backreferences, lookaround, atomic
groups, or `re.VERBOSE`.

- `re.Pattern` values contribute their pattern, with `re.IGNORECASE`,
  `re.MULTILINE`, and `re.DOTALL` mapped to RE2 options.
- `re.VERBOSE`, `re.LOCALE`, and `re.DEBUG` are rejected, as are bytes
  patterns.
- Patterns are compiled eagerly when the config is loaded, so invalid patterns
  fail with an XML location instead of failing later during execution.
- RE2 Perl character classes are ASCII-oriented. Use `\p{...}` for Unicode
  properties.

## API

```python
pyinframe.run(config, globals=None, stop_on_error=None) -> Report
pyinframe.load_config(config, globals=None) -> Config
pyinframe.render_config(config, globals=None) -> (tokenized_xml, values)
pyinframe.render(xml_text, globals=None, filename="<config>") -> (tokenized_xml, values)
```

- `run()` renders, parses, and executes a config.
- `load_config()` renders and parses without executing; use
  `pyinframe.Engine(config).run()` to execute later.
- `render_config()` stops after the Python render pass.
- `render()` is the low-level template renderer.

The package exports `TemplateError`, `ConfigError`, `RegexError`, and
`FileCheckError`.

## Building and testing

```bash
# Editable install; builds the native extension.
python3 -m pip install -e .

# Python tests.
python3 -m pytest -q

# Native C++ tests (install the build tools first).
python3 -m pip install pybind11 ninja
cmake -S . -B build/native -G Ninja \
  -DPYINFRAME_BUILD_TESTS=ON \
  -Dpybind11_DIR="$(python3 -m pybind11 --cmakedir)"
cmake --build build/native
ctest --test-dir build/native --output-on-failure

# Example.
python3 examples/basic.py
```

Pinned dependencies fetched by CMake:

- Abseil `20250814.2`
- RE2 `2025-11-05`
- pugixml `v1.16`
- digestpp commit `4beae75`
- pybind11 `v3.1.0` (fetched only if not already found)

Hashing uses digestpp; no system OpenSSL is required. On macOS the built
extension links only system `libSystem`, `libc++`, and `CoreFoundation`. To
verify that Homebrew libraries are not picked up:

```bash
cmake -S . -B build/clean -G Ninja \
  -Dpybind11_DIR="$(python3 -m pybind11 --cmakedir)" \
  -DCMAKE_IGNORE_PATH="/opt/homebrew;/usr/local"
```

CI is defined in `.github/workflows/ci.yml`: it builds wheels and runs pytest on
Ubuntu/macOS, and runs the native ctest suite.

### VS Code

Install the Pyrefly (`meta.pyrefly`) and Python (`ms-python.python`)
extensions. `.vscode/settings.json` enables Pyrefly with `pyrefly.toml` and
pytest discovery. `.vscode/launch.json` provides "Pytest: all tests" and
"Pytest: current file" debug configurations.

## Project layout

- `python/pyinframe/` — Python template renderer, globals collection, and API.
- `src/core/` — native config parser, engine, file checker, IPC, RE2 wrapper.
- `src/bindings/module.cpp` — pybind11 module; releases the GIL during execution.
- `tests/` — pytest suite and `tests/cpp/test_core.cpp`.
- `examples/` — runnable sample configuration.

## How it works

1. The Python layer scans the XML and evaluates each `$$...$$` block.
2. Each block is replaced by a unique token; its typed value is kept aside.
3. The C++ core parses the tokenized XML with pugixml, then resolves tokens
   into typed values. This avoids splicing values into XML text and preserves
   types and escaping.
4. File and process tasks are executed, with RE2 patterns compiled at load time.
5. A structured `Report` is returned.

## Limitations

- POSIX platforms only; the IPC layer uses `fork`, pipes, and Unix sockets.
- Configuration is trusted code: blocks are evaluated with Python `eval/exec`.
  Do not run untrusted configurations without an external sandbox.
- `whole` file-regex mode requires `max_bytes`.
- RE2 syntax and Unicode semantics differ from Python's `re` module.
- Per-`<expect>` timeouts are parsed but not yet enforced; use the process-level
  `timeout`.
