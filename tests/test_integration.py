from __future__ import annotations

import hashlib
import os
import socket
import subprocess
import sys
import tempfile
import threading
from pathlib import Path

import pytest

import pyinframe

REPO_ROOT = Path(__file__).resolve().parents[1]


def test_file_checks_with_hash_and_regex(tmp_path) -> None:
    log = tmp_path / "app.log"
    log.write_text("ok\nERROR 42\n", encoding="utf-8")
    digest = hashlib.sha256(log.read_bytes()).hexdigest()

    xml = """
    <config>
      <file id="log" path="$$log_path$$" exists="true" hash="sha256"
            expected="$$digest$$" content_regex="^ERROR\\s+\\d+$"/>
    </config>
    """
    report = pyinframe.run(xml, {"log_path": log, "digest": digest})
    assert report.ok
    assert report.results[0].id == "log"
    assert "line 2" in report.results[0].message


def test_file_checks_with_md5_hash(tmp_path) -> None:
    log = tmp_path / "app.log"
    log.write_bytes(b"binary\x00payload")
    digest = hashlib.md5(log.read_bytes(), usedforsecurity=False).hexdigest()

    xml = """
    <config>
      <file id="log" path="$$log_path$$" exists="true" hash="md5"
            expected="$$digest$$"/>
    </config>
    """
    report = pyinframe.run(xml, {"log_path": log, "digest": digest})
    assert report.ok


def test_multilevel_object_references(tmp_path) -> None:
    class Logs:
        def __init__(self, directory):
            self.directory = directory

    class Config:
        def __init__(self, directory):
            self.logs = Logs(directory)
            self.limits = {"max_bytes": 1024}

    class Service:
        def __init__(self, name, host, port):
            self.name = name
            self.host = host
            self.port = port

        def endpoint(self):
            return f"{self.host}:{self.port}"

    class App:
        def __init__(self, directory):
            self.config = Config(directory)
            self.services = {"api": Service("api", "127.0.0.1", 8080)}

        def service(self, name):
            return self.services[name]

    log = tmp_path / "app.log"
    log.write_text("ok\n", encoding="utf-8")
    app = App(tmp_path)

    xml = r"""
    <config>
      <file id="log" path="$$app.config.logs.directory$$/app.log" exists="true"/>
      <process id="endpoint" program="/bin/echo">
        <arg value="$$app.services['api'].endpoint()$$"/>
        <expect regex="127\.0\.0\.1:8080"/>
      </process>
      <process id="service" program="/bin/echo">
        <arg value="$$app.service('api').name$$"/>
        <expect regex="api"/>
      </process>
      <process id="limit" program="/bin/echo">
        <arg value="limit=$$app.config.limits['max_bytes']$$"/>
        <expect regex="limit=1024"/>
      </process>
    </config>
    """
    report = pyinframe.run(xml, {"app": app})
    assert report.ok
    assert [result.id for result in report.results] == [
        "log",
        "endpoint",
        "service",
        "limit",
    ]
    assert report.results[1].stdout.strip() == "127.0.0.1:8080"
    assert report.results[2].stdout.strip() == "api"
    assert report.results[3].stdout.strip() == "limit=1024"


def test_whole_file_regex_requires_max_bytes(tmp_path) -> None:
    log = tmp_path / "app.log"
    log.write_text("hello\nERROR 42\n", encoding="utf-8")

    xml = """
    <config>
      <file path="$$path$$" content_regex="ERROR\\s+\\d+" mode="whole"/>
    </config>
    """
    report = pyinframe.run(xml, {"path": log})
    assert not report.ok
    assert "max_bytes" in report.results[0].message

    xml = """
    <config>
      <file path="$$path$$" content_regex="ERROR\\s+\\d+" mode="whole" max_bytes="1024"/>
    </config>
    """
    report = pyinframe.run(xml, {"path": log})
    assert report.ok


def test_missing_file_fails() -> None:
    report = pyinframe.run(
        '<config><file path="/definitely/not/here.txt" exists="true"/></config>', {}
    )
    assert not report.ok
    assert "does not exist" in report.results[0].message


def test_process_stdio_expectation() -> None:
    xml = """
    <config>
      <process id="echo" program="/bin/echo">
        <arg value="ACK:7"/>
        <expect regex="ACK:\\d+"/>
      </process>
    </config>
    """
    report = pyinframe.run(xml, {})
    assert report.ok
    result = report.results[0]
    assert result.matches == ["ACK:7"]
    assert "ACK:7" in result.stdout


def test_process_timeout() -> None:
    xml = """
    <config>
      <process id="slow" program="/bin/sleep" timeout="100ms">
        <arg value="5"/>
      </process>
    </config>
    """
    report = pyinframe.run(xml, {})
    assert not report.ok
    assert report.results[0].timed_out


def test_tcp_expectation() -> None:
    server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    server.bind(("127.0.0.1", 0))
    server.listen(1)
    port = server.getsockname()[1]

    def serve() -> None:
        connection, _ = server.accept()
        try:
            connection.recv(1024)
            connection.sendall(b"PONG")
        finally:
            connection.close()
            server.close()

    thread = threading.Thread(target=serve, daemon=True)
    thread.start()

    xml = """
    <config>
      <process id="tcp" transport="tcp" host="127.0.0.1" port="$$port$$" timeout="5s">
        <send value="PING"/>
        <expect regex="PONG"/>
      </process>
    </config>
    """
    report = pyinframe.run(xml, {"port": port})
    thread.join(timeout=5)
    assert report.ok
    assert report.results[0].stdout == "PONG"


def test_unsupported_re2_syntax_is_a_config_error() -> None:
    with pytest.raises(pyinframe.ConfigError) as captured:
        pyinframe.load_config(
            '<config><file path="/tmp/x" content_regex="(?=lookahead)"/></config>', {}
        )
    assert "RE2" in str(captured.value)


def test_stop_on_error() -> None:
    xml = """
    <config stop_on_error="true">
      <file id="missing" path="/definitely/not/here.txt"/>
      <file id="other" path="/definitely/not/here.txt"/>
    </config>
    """
    report = pyinframe.run(xml, {})
    assert not report.ok
    assert len(report.results) == 1


AUTO_PATH = "/bin/echo"


def test_run_uses_caller_globals_when_omitted() -> None:
    report = pyinframe.run('<config><file path="$$AUTO_PATH$$" exists="true"/></config>')
    assert report.ok


def test_command_string_uses_shlex_rules() -> None:
    xml = """
    <config>
      <process command="/bin/echo 'HELLO WORLD'">
        <expect regex="HELLO WORLD"/>
      </process>
    </config>
    """
    report = pyinframe.run(xml, {})
    assert report.ok
    assert report.results[0].stdout.strip() == "HELLO WORLD"


def test_missing_path_is_not_treated_as_xml() -> None:
    with pytest.raises(FileNotFoundError):
        pyinframe.run("definitely-missing-config.xml", {})


def test_python_regex_flags_are_mapped(tmp_path) -> None:
    import re as _re

    log = tmp_path / "case.log"
    log.write_text("hello\n", encoding="utf-8")
    report = pyinframe.run(
        '<config><file path="$$path$$" content_regex="$$pattern$$"/></config>',
        {"path": log, "pattern": _re.compile("^HELLO$", _re.IGNORECASE)},
    )
    assert report.ok


def test_latin1_allows_non_utf8_bytes(tmp_path) -> None:
    log = tmp_path / "binary.log"
    log.write_bytes(b"\xffERROR 42\n")

    report = pyinframe.run(
        '<config><file path="$$path$$" content_regex="ERROR\\s+\\d+"/></config>',
        {"path": log},
    )
    assert not report.ok
    assert "UTF-8" in report.results[0].message

    report = pyinframe.run(
        '<config><file path="$$path$$" content_regex="ERROR\\s+\\d+" '
        'encoding="latin1"/></config>',
        {"path": log},
    )
    assert report.ok


def test_process_stdin() -> None:
    report = pyinframe.run(
        '<config><process program="/bin/cat"><stdin>hello</stdin>'
        '<expect regex="hello"/></process></config>',
        {},
    )
    assert report.ok
    assert report.results[0].stdout == "hello"


# --- config input plumbing ------------------------------------------------------


def test_config_from_path_object(tmp_path) -> None:
    log = tmp_path / "cfg.log"
    log.write_text("data\n", encoding="utf-8")
    xml_file = tmp_path / "cfg.xml"
    xml_file.write_text('<config><file id="c" path="$$log$$" exists="true"/></config>')
    report = pyinframe.run(xml_file, {"log": log})
    assert report.ok
    assert report.results[0].id == "c"

    report = pyinframe.run(str(xml_file), {"log": log})
    assert report.ok


def test_config_text_with_bom_and_whitespace() -> None:
    report = pyinframe.run('﻿\n  <config><file path="/definitely/not/x"/></config>', {})
    assert not report.ok
    assert "does not exist" in report.results[0].message


def test_run_rejects_non_string_non_path() -> None:
    with pytest.raises(TypeError):
        pyinframe.run(123, {})  # type: ignore[arg-type]


MODULE_LEVEL_NAME = "module-level"


def test_render_config_auto_globals() -> None:
    _, values = pyinframe.render_config('<config><file a="$$MODULE_LEVEL_NAME$$"/></config>')
    (record,) = values.values()
    assert record["value"] == "module-level"
    assert "__PYINF_" in list(values)[0]


def test_render_config_from_file(tmp_path) -> None:
    xml_file = tmp_path / "r.xml"
    xml_file.write_text('<config><file path="$$x$$"/></config>', encoding="utf-8")
    rendered, values = pyinframe.render_config(xml_file, {"x": "/a/b"})
    (record,) = values.values()
    assert record["value"] == "/a/b"


def test_engine_api_with_config_object(tmp_path) -> None:
    parsed = pyinframe.load_config(
        '<config><file path="/definitely/not/a"/><file path="/definitely/not/b"/></config>', {}
    )
    assert parsed.task_count == 2
    parsed.stop_on_error = True
    report = pyinframe.Engine(parsed).run()
    assert not report.ok
    assert len(report.results) == 1


def test_report_repr() -> None:
    report = pyinframe.run("<config/>", {})
    assert "<Report ok=true results=0>" == repr(report)


# --- file check coverage --------------------------------------------------------


def test_exists_false_absent_ok(tmp_path) -> None:
    report = pyinframe.run(
        '<config><file path="$$missing$$" exists="false"/></config>',
        {"missing": tmp_path / "nope.log"},
    )
    assert report.ok
    assert "absent as expected" in report.results[0].message


def test_exists_false_present_fails(tmp_path) -> None:
    log = tmp_path / "here.log"
    log.write_text("x", encoding="utf-8")
    report = pyinframe.run(
        '<config><file path="$$log$$" exists="false"/></config>', {"log": log}
    )
    assert not report.ok
    assert "expected to be absent" in report.results[0].message


@pytest.mark.parametrize("flag", [True, False])
def test_directory_is_file_checks(tmp_path, flag: bool) -> None:
    report = pyinframe.run(
        '<config><file path="$$directory$$" exists="true" is_file="$$is_file$$"/></config>',
        {"directory": tmp_path, "is_file": flag},
    )
    if flag:
        assert not report.ok
        assert "not a regular file" in report.results[0].message
    else:
        assert report.ok
        assert "path exists" in report.results[0].message


def test_min_size_failure(tmp_path) -> None:
    log = tmp_path / "s.log"
    log.write_text("tiny", encoding="utf-8")
    report = pyinframe.run(
        '<config><file path="$$log$$" exists="true" min_size="1000"/></config>', {"log": log}
    )
    assert not report.ok
    assert "too small" in report.results[0].message


def test_max_size_failure(tmp_path) -> None:
    log = tmp_path / "s.log"
    log.write_bytes(b"x" * 200)
    report = pyinframe.run(
        '<config><file path="$$log$$" max_size="100"/></config>', {"log": log}
    )
    assert not report.ok
    assert "too large" in report.results[0].message


def test_hash_mismatch_message(tmp_path) -> None:
    log = tmp_path / "h.log"
    log.write_text("payload", encoding="utf-8")
    report = pyinframe.run(
        '<config><file path="$$log$$" hash="sha256" expected="$$bad$$"/></config>',
        {"log": log, "bad": "0" * 64},
    )
    assert not report.ok
    assert "hash mismatch" in report.results[0].message


def test_hash_expected_is_case_insensitive(tmp_path) -> None:
    log = tmp_path / "h.log"
    log.write_text("payload", encoding="utf-8")
    digest = hashlib.sha256(log.read_bytes()).hexdigest().upper()
    report = pyinframe.run(
        '<config><file path="$$log$$" hash="sha256" expected="$$digest$$"/></config>',
        {"log": log, "digest": digest},
    )
    assert report.ok


def test_lines_mode_max_bytes_exceeded(tmp_path) -> None:
    log = tmp_path / "big.log"
    log.write_text("ERROR " + "x" * 400 + "\n", encoding="utf-8")
    report = pyinframe.run(
        '<config><file path="$$log$$" content_regex="NEVER" max_bytes="16"/></config>',
        {"log": log},
    )
    assert not report.ok
    assert "exceeds max_bytes while matching" in report.results[0].message


def test_crlf_line_matching(tmp_path) -> None:
    log = tmp_path / "crlf.log"
    log.write_bytes(b"a\r\nERROR 9\r\n")
    report = pyinframe.run(
        '<config><file path="$$log$$" content_regex="^ERROR\\s+\\d+$"/></config>', {"log": log}
    )
    assert report.ok
    assert "line 2" in report.results[0].message


def test_whole_mode_reports_offset(tmp_path) -> None:
    log = tmp_path / "w.log"
    log.write_text("ok\nERROR 42\n", encoding="utf-8")
    report = pyinframe.run(
        '<config><file path="$$log$$" content_regex="ERROR" mode="whole" max_bytes="1024"/></config>',
        {"log": log},
    )
    assert report.ok
    assert "content matched at offset 3" in report.results[0].message


def test_invalid_utf8_reports_line_number(tmp_path) -> None:
    log = tmp_path / "u.log"
    log.write_bytes(b"ok\n\xffX\nERROR 1\n")
    report = pyinframe.run(
        '<config><file path="$$log$$" content_regex="ERROR"/></config>', {"log": log}
    )
    assert not report.ok
    assert "invalid UTF-8 at line 2" in report.results[0].message


def test_unicode_file_content_matches(tmp_path) -> None:
    log = tmp_path / "unicode.log"
    log.write_text("héllo wörld\n", encoding="utf-8")

    # RE2 dot matches a full UTF-8 codepoint, not a byte.
    report = pyinframe.run(
        '<config><file path="$$log$$" content_regex="w.rld"/></config>', {"log": log}
    )
    assert report.ok
    assert "line 1" in report.results[0].message

    report = pyinframe.run(
        '<config><file path="$$log$$" content_regex="\\p{L}+"/></config>', {"log": log}
    )
    assert report.ok

    # ASCII-only classes do not cover accented codepoints.
    report = pyinframe.run(
        '<config><file path="$$log$$" content_regex="w[a-z]rld"/></config>', {"log": log}
    )
    assert not report.ok


def test_multiline_pattern_token(tmp_path) -> None:
    import re

    log = tmp_path / "m.log"
    log.write_text("ok\nERROR\n", encoding="utf-8")

    pattern = re.compile("^ERROR$", re.MULTILINE)
    report = pyinframe.run(
        '<config><file path="$$log$$" content_regex="$$pattern$$" mode="whole" max_bytes="1024"/></config>',
        {"log": log, "pattern": pattern},
    )
    assert report.ok

    strict = re.compile("^ERROR$")
    report = pyinframe.run(
        '<config><file path="$$log$$" content_regex="$$strict$$" mode="whole" max_bytes="1024"/></config>',
        {"log": log, "strict": strict},
    )
    assert not report.ok


def test_name_attribute_is_the_result_id(tmp_path) -> None:
    log = tmp_path / "n.log"
    log.write_text("x", encoding="utf-8")
    report = pyinframe.run(
        '<config><file name="friendly" path="$$log$$" exists="true"/></config>', {"log": log}
    )
    assert report.results[0].id == "friendly"


def test_auto_generated_ids_use_shared_counter() -> None:
    report = pyinframe.run(
        '<config><file path="/definitely/not/a"/><process program="/bin/true"/></config>', {}
    )
    assert [result.id for result in report.results] == ["file#0", "process#1"]


def test_path_with_special_characters_via_token(tmp_path) -> None:
    log = tmp_path / "a & b <c>.log"
    log.write_text("x", encoding="utf-8")
    report = pyinframe.run(
        '<config><file path="$$log$$" exists="true"/></config>', {"log": log}
    )
    assert report.ok


# --- process coverage -----------------------------------------------------------


def test_process_nonzero_exit_code() -> None:
    report = pyinframe.run(
        '<config><process program="/bin/sh"><arg value="-c"/><arg value="exit 7"/></process></config>',
        {},
    )
    assert not report.ok
    result = report.results[0]
    assert result.exit_code == 7
    assert "exited with code 7" in result.message


def test_expect_matches_stderr() -> None:
    report = pyinframe.run(
        '<config><process id="err" program="/bin/sh">'
        '<arg value="-c"/><arg value="echo E 1>&amp;2"/>'
        '<expect regex="E" stream="stderr"/></process></config>',
        {},
    )
    assert report.ok
    assert report.results[0].matches == ["E"]


def test_expect_both_streams() -> None:
    report = pyinframe.run(
        '<config><process program="/bin/sh">'
        '<arg value="-c"/><arg value="echo OUT; echo ERR 1>&amp;2"/>'
        '<expect regex="OUT" stream="both"/><expect regex="ERR" stream="both"/>'
        "</process></config>",
        {},
    )
    assert report.ok
    assert report.results[0].matches == ["OUT", "ERR"]


def test_expect_unmatched_reports_stream_and_pattern() -> None:
    report = pyinframe.run(
        '<config><process program="/bin/echo"><arg value="hello"/>'
        '<expect regex="NOPE"/></process></config>',
        {},
    )
    assert not report.ok
    result = report.results[0]
    assert result.matches == []
    assert "expectation did not match (stdout): NOPE" in result.message


def test_multiple_expects_all_match() -> None:
    report = pyinframe.run(
        '<config><process program="/bin/echo"><arg value="alpha bravo"/>'
        '<expect regex="alpha"/><expect regex="bravo"/></process></config>',
        {},
    )
    assert report.ok
    assert report.results[0].matches == ["alpha", "bravo"]


def test_arg_element_text() -> None:
    report = pyinframe.run(
        '<config><process program="/bin/echo"><arg>-n</arg><arg value="hi"/></process></config>',
        {},
    )
    assert report.ok
    assert report.results[0].stdout == "hi"


def test_stdin_value_attribute() -> None:
    report = pyinframe.run(
        '<config><process program="/bin/cat"><stdin value="piped"/>'
        '<expect regex="piped"/></process></config>',
        {},
    )
    assert report.ok
    assert report.results[0].stdout == "piped"


def test_command_with_quoted_token() -> None:
    report = pyinframe.run(
        '<config><process command="/bin/echo \'$$msg$$\'">'
        '<expect regex="one two"/></process></config>',
        {"msg": "one two"},
    )
    assert report.ok
    assert report.results[0].stdout.strip() == "one two"


def test_timeout_from_int_token() -> None:
    report = pyinframe.run(
        '<config><process program="/bin/sleep" timeout="$$ms$$"><arg value="30"/></process></config>',
        {"ms": 100},
    )
    assert not report.ok
    assert report.results[0].timed_out


def test_missing_program_binary() -> None:
    report = pyinframe.run(
        '<config><process program="/definitely/not/a/binary"/></config>', {}
    )
    assert not report.ok
    assert report.results[0].exit_code == 127


def test_stop_on_error_parameter_overrides_xml() -> None:
    xml = (
        '<config stop_on_error="true">'
        '<file path="/definitely/not/a"/><file path="/definitely/not/b"/>'
        "</config>"
    )
    report = pyinframe.run(xml, {}, stop_on_error=False)
    assert len(report.results) == 2

    report = pyinframe.run(
        '<config><file path="/definitely/not/a"/><file path="/definitely/not/b"/></config>',
        {},
        stop_on_error=True,
    )
    assert len(report.results) == 1


def test_mixed_tasks_report_partial_failure(tmp_path) -> None:
    log = tmp_path / "ok.log"
    log.write_text("fine\n", encoding="utf-8")
    report = pyinframe.run(
        '<config><file id="missing" path="/definitely/not/c"/>'
        '<file id="present" path="$$log$$" exists="true"/></config>',
        {"log": log},
    )
    assert not report.ok
    assert [result.ok for result in report.results] == [False, True]


def test_statement_block_drives_file_check(tmp_path) -> None:
    log = tmp_path / "app.log"
    log.write_text("ready\n", encoding="utf-8")
    xml = '<config><file path="$$str(d) + "/app.log"$$" exists="true"/></config>'
    report = pyinframe.run(xml, {"d": str(tmp_path)})
    assert report.ok


# --- socket coverage ------------------------------------------------------------


def test_uds_roundtrip() -> None:
    with tempfile.TemporaryDirectory(dir="/tmp") as directory:
        sock_path = os.path.join(directory, "echo.sock")
        assert len(sock_path.encode("utf-8")) < 100

        server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        server.bind(sock_path)
        server.listen(1)

        def serve() -> None:
            connection, _ = server.accept()
            try:
                connection.recv(1024)
                connection.sendall(b"UDSPONG")
            finally:
                connection.close()
                server.close()

        thread = threading.Thread(target=serve, daemon=True)
        thread.start()

        report = pyinframe.run(
            '<config><process id="uds" transport="uds" path="$$sock_path$$" timeout="5s">'
            '<send value="UDSPING"/><expect regex="UDSPONG"/></process></config>',
            {"sock_path": sock_path},
        )
        thread.join(timeout=5)
        assert report.ok
        assert report.results[0].stdout == "UDSPONG"


def test_uds_path_too_long() -> None:
    long_path = "/tmp/" + "x" * 120
    report = pyinframe.run(
        '<config><process transport="uds" path="$$p$$" timeout="1s"/></config>',
        {"p": long_path},
    )
    assert not report.ok
    assert "too long" in report.results[0].message


def test_uds_connection_refused() -> None:
    # Keep the socket path under the sun_path limit.
    sock_path = os.path.join(tempfile.mkdtemp(prefix="pyinf_", dir="/tmp"), "none.sock")
    report = pyinframe.run(
        '<config><process transport="uds" path="$$p$$" timeout="2s"/></config>',
        {"p": sock_path},
    )
    assert not report.ok
    assert "connect failed" in report.results[0].message


def test_tcp_connection_refused() -> None:
    probe = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    probe.bind(("127.0.0.1", 0))
    port = probe.getsockname()[1]
    probe.close()

    report = pyinframe.run(
        '<config><process transport="tcp" host="127.0.0.1" port="$$port$$" timeout="2s"/></config>',
        {"port": port},
    )
    assert not report.ok
    assert "tcp connect failed" in report.results[0].message


def test_tcp_no_expect_message(tmp_path) -> None:
    server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    server.bind(("127.0.0.1", 0))
    server.listen(1)
    port = server.getsockname()[1]

    def serve() -> None:
        connection, _ = server.accept()
        try:
            connection.recv(1024)
            connection.sendall(b"DONE")
        finally:
            connection.close()
            server.close()

    thread = threading.Thread(target=serve, daemon=True)
    thread.start()
    report = pyinframe.run(
        '<config><process transport="tcp" host="127.0.0.1" port="$$port$$" timeout="5s">'
        "<send value=\"go\"/></process></config>",
        {"port": port},
    )
    thread.join(timeout=5)
    assert report.ok
    assert report.results[0].message == "socket exchange completed"


# --- repository smoke ------------------------------------------------------------


def test_example_runs_cleanly() -> None:
    completed = subprocess.run(
        [sys.executable, str(REPO_ROOT / "examples" / "basic.py")],
        capture_output=True,
        text=True,
        timeout=60,
    )
    assert completed.returncode == 0, completed.stderr
    assert "ok=True" in completed.stdout
