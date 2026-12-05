from __future__ import annotations

import hashlib
import os
import socket
import threading

import pytest

import pyinframe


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
