# AGENTS.md

## Status
Scaffolded: Python package, C++ core, pybind11 module, pytest suite, native test, and example all build and pass.

Toolchain: C++17, CMake, scikit-build-core, pybind11, pugixml, RE2 + Abseil, digestpp. CMake fetches all C++ dependencies with FetchContent using pinned tags/commits; no system C++ libraries are required beyond libc/libc++/libSystem.

## Design contracts
- Python is the user layer; C++/pybind11 is the native core. Users declare module globals; config is XML with PHP-style `$$...$$` Python blocks.
- Render first, parse second. `$$...$$` supports full Python expressions and simple statement blocks; the last expression is the value. Blocks share a namespace seeded from a copy of user `globals()`; never mutate user globals.
- Template scanning skips comments, CDATA, and processing instructions. `\$\$` escapes literal `$$`. A block ends at the first unescaped `$$`; nesting is unsupported.
- Never splice evaluated values into XML before parsing. Replace each block with a unique token, parse the tokenized XML with pugixml, then resolve tokens. This preserves types and avoids XML escaping.
- Whole-value tokens keep scalar types; embedded tokens use `str()`. `None` embeds as an empty string. Supported leaves: str, bool, int, float, null, PathLike, `re.Pattern`. list/dict/custom objects stringify (`str` embedded, `repr` whole) and become strings.
- Hierarchical references are pure Python eval: `classA.objectB.attributeC`, `obj['k']`, method calls. Do not implement object traversal in C++.
- Regex is RE2 only; never use `std::regex`. RE2 lacks backrefs, lookaround, atomic groups, and `re.VERBOSE`. Compile eagerly at config load and surface RE2 errors with XML location. Map IGNORECASE/MULTILINE/DOTALL; reject unsupported Python flags. `re.Pattern` contributes only `.pattern`.
- File regex defaults to `lines` mode; `whole` mode requires `max_bytes`. Default UTF-8 with validation; use `latin1` for binary. Cap matches and RE2 memory.
- Process argv is not a Python list (containers stringify); use repeated `<arg>` elements or a `command` string parsed with shlex.
- Config is trusted code (`eval/exec`); no sandbox by default. Blocking IPC must release the GIL; materialize tokens into C++ values so the engine holds no Python objects.

## Layout
- `python/pyinframe/` — template render (`template.py`), globals collection (`context.py`), high-level API (`runner.py`).
- `src/core/` — `value`, `config` (pugixml + token resolution), `regex_matcher` (RE2), `file_checker`, `ipc`, `engine`.
- `src/bindings/module.cpp` — pybind11 module; releases the GIL only around engine execution.
- `tests/` — pytest plus `tests/cpp/test_core.cpp`; `examples/` — runnable sample config.

## Commands
- Install/rebuild native module: `python3 -m pip install -e .`
- Python tests (run after editable install): `python3 -m pytest -q`
- Single test: `python3 -m pytest tests/test_integration.py::test_process_stdio_expectation -q`
- Native build + ctest: `cmake -S . -B build/native -G Ninja -DPYINFRAME_BUILD_TESTS=ON -Dpybind11_DIR="$(python3 -m pybind11 --cmakedir)" && cmake --build build/native && ctest --test-dir build/native --output-on-failure`
- Example: `python3 examples/basic.py`
- CI: `.github/workflows/ci.yml` builds wheels and runs pytest on Ubuntu/macOS, plus native ctest.
- VS Code: `pyrefly.toml` + `.vscode/settings.json` configure Pyrefly; `.vscode/launch.json` debugs pytest.

## Gotchas
- First CMake configure downloads dependencies from GitHub; network access is required. Pinned versions: Abseil `20250814.2`, RE2 `2025-11-05`, pugixml `v1.16`, digestpp commit `4beae75`; pybind11 `v3.1.0` is fetched only if not already found.
- No system RE2/pugixml/OpenSSL/Abseil is used. Hashing uses digestpp (`sha256`/`md5`); do not reintroduce OpenSSL or `find_package` for bundled C++ deps.
- `digestpp` is header-only: CMake fetches it with `SOURCE_SUBDIR __no_cmake__`, exposes `${digestpp_SOURCE_DIR}` via `digestpp::digestpp`, and code includes `<digestpp.hpp>`.
- Wheels statically link bundled C++ deps; on macOS the extension depends only on system `libSystem`, `libc++`, and `CoreFoundation`.
- Verify the build does not pick up Homebrew libs by adding `-DCMAKE_IGNORE_PATH="/opt/homebrew;/usr/local"` to the native configure command.
- Rerun `python3 -m pip install -e .` after C++ changes; Python-only changes are picked up without reinstalling.
- `run(config, globals)` auto-collects caller globals when the mapping is omitted. Inside a function pass `locals()`; at module scope pass `globals()`.
- `whole` file-regex mode requires `max_bytes`; `lines` mode is the default. Process argv must use `<arg>` or a `command` string, never a Python list.
- RE2 Perl classes are ASCII-oriented; use `\p{...}` for Unicode. Python `re` Unicode semantics and `$` behavior differ, so do not assume byte-for-byte compatibility.
- Pyrefly cannot see the native `_pyinframe` extension; `pyrefly.toml` uses `replace-imports-with-any` for it. Add a `.pyi` stub for typed native APIs.
