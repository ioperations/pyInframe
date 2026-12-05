from __future__ import annotations

import pytest

import pyinframe
from pyinframe import _pyinframe


# --- parse_duration_ms binding -------------------------------------------------


@pytest.mark.parametrize(
    ("text", "expected"),
    [
        ("500", 500),
        ("0", 0),
        ("100ms", 100),
        ("5s", 5000),
        ("2m", 120000),
        (" 1 s ", 1000),
        ("2147483s", 2147483000),
    ],
)
def test_parse_duration_ms_valid(text: str, expected: int) -> None:
    assert _pyinframe.parse_duration_ms(text) == expected


@pytest.mark.parametrize(
    ("text", "fragment"),
    [
        ("", "empty duration"),
        ("abc", "invalid duration"),
        ("-5", "invalid duration"),
        ("1.5", "invalid duration"),
        ("10MB", "invalid duration"),
        ("1S", "invalid duration"),
        ("ms", "invalid duration"),
        ("25d", "invalid duration"),
        ("99999999s", "too large"),
        ("9223372036854775807s", "too large"),
    ],
)
def test_parse_duration_ms_invalid(text: str, fragment: str) -> None:
    with pytest.raises(pyinframe.ConfigError) as captured:
        _pyinframe.parse_duration_ms(text)
    assert fragment in str(captured.value)


# --- config validation errors --------------------------------------------------


@pytest.mark.parametrize(
    ("xml", "fragment"),
    [
        ("<other/>", "root element must be <config>"),
        ('<config><file path="/x"', "XML parse error"),
        ("<config>\n  <task/>\n</config>", "unsupported task element: task"),
        ("<config>\n  <task/>\n</config>", "line 2, column"),
        ("<config><file/></config>", "missing required attribute 'path'"),
        ('<config><file path=""/></config>', "must not be empty"),
        ('<config><file path="/x" mode="bogus"/></config>', "mode must be 'lines' or 'whole'"),
        (
            '<config><file path="/x" encoding="utf16"/></config>',
            "encoding must be 'utf8' or 'latin1'",
        ),
        ('<config><file path="/x" hash="sha256"/></config>', "hash requires an expected value"),
        (
            '<config><file path="/x" exists="maybe"/></config>',
            "attribute 'exists' is not a boolean: maybe",
        ),
        (
            '<config><file path="/x" min_size="abc"/></config>',
            "attribute 'min_size' is not an integer: abc",
        ),
        (
            '<config><process program="/x" timeout="bogus"/></config>',
            "invalid duration: bogus",
        ),
        ('<config><file path="/x" content_regex="(?="/></config>', "RE2"),
        ('<config><process program="/x" command="/y"/></config>', "not both"),
        ("<config><process/></config>", "stdio process requires 'program' or 'command'"),
        (
            '<config><process command="/bin/echo \'unterminated"/></config>',
            "unterminated quote in command",
        ),
        ('<config><process command="   "/></config>', "command is empty"),
        (
            '<config><process program="/x"><bogus/></process></config>',
            "unsupported process child element: bogus",
        ),
        ('<config><process transport="tcp" host="h"/></config>', "requires a valid 'port'"),
        (
            '<config><process transport="tcp" host="h" port="70000"/></config>',
            "requires a valid 'port'",
        ),
        ('<config><process transport="tcp" host="" port="1"/></config>', "must not be empty"),
        ('<config><process transport="uds"/></config>', "missing required attribute 'path'"),
        ('<config><process transport="udp" host="h"/></config>', "unsupported transport: udp"),
        (
            '<config><process transport="uds" path="/x"><arg value="no"/></process></config>',
            "unsupported process child element: arg",
        ),
        (
            '<config><process program="/x"><expect/></process></config>',
            "missing required attribute 'regex'",
        ),
        (
            '<config><process program="/x"><expect regex=""/></process></config>',
            "must not be empty",
        ),
        (
            '<config><process program="/x"><expect regex="a" stream="fd"/></process></config>',
            "expect stream must be stdout, stderr, or both",
        ),
        ('<config><process program="/x"><expect regex="(?="/></process></config>', "RE2"),
        ('<config on_error="halt"><file path="/x"/></config>', "on_error must be"),
        ('<config><process transport="tcp" host="h" port="abc"/></config>', "is not an integer"),
    ],
)
def test_config_validation_errors(xml: str, fragment: str) -> None:
    with pytest.raises(pyinframe.ConfigError) as captured:
        pyinframe.load_config(xml, {})
    assert fragment in str(captured.value)


# --- successful parses ---------------------------------------------------------


def test_load_config_returns_config_with_task_count() -> None:
    parsed = pyinframe.load_config(
        '<config><file path="/a"/><process program="/bin/true"/><file path="/b"/></config>', {}
    )
    assert isinstance(parsed, pyinframe.Config)
    assert parsed.task_count == 3
    assert not parsed.stop_on_error


def test_default_config_is_empty() -> None:
    parsed = pyinframe.Config()
    assert parsed.task_count == 0
    report = pyinframe.Engine(parsed).run()
    assert report.ok
    assert report.results == []


def test_stop_on_error_attribute() -> None:
    parsed = pyinframe.load_config(
        '<config stop_on_error="true"><file path="/a"/></config>', {}
    )
    assert parsed.stop_on_error


@pytest.mark.parametrize(
    ("on_error", "expected"),
    [("stop", True), ("continue", False), ("STOP", True), ("Continue", False)],
)
def test_on_error_attribute(on_error: str, expected: bool) -> None:
    parsed = pyinframe.load_config(
        f'<config on_error="{on_error}"><file path="/a"/></config>', {}
    )
    assert parsed.stop_on_error is expected


def test_stop_on_error_beats_on_error() -> None:
    parsed = pyinframe.load_config(
        '<config stop_on_error="false" on_error="stop"><file path="/a"/></config>', {}
    )
    assert not parsed.stop_on_error


@pytest.mark.parametrize(
    ("literal", "expected"),
    [
        ("true", True),
        ("yes", True),
        ("on", True),
        ("1", True),
        ("false", False),
        ("no", False),
        ("off", False),
        ("0", False),
        ("TRUE", True),
        ("No", False),
    ],
)
def test_boolean_text_forms(literal: str, expected: bool) -> None:
    # A file that does not exist with exists=<literal> reveals the parsed bool:
    # exists true -> "does not exist"; exists false -> "absent as expected".
    report = pyinframe.run(
        f'<config><file path="/definitely/not/boolean-test" exists="{literal}"/></config>', {}
    )
    assert report.ok is (not expected)


# --- token typing through the native boundary ----------------------------------


def test_bool_token_keeps_type() -> None:
    report = pyinframe.run(
        '<config><file path="/definitely/not/x" exists="$$flag$$"/></config>',
        {"flag": True},
    )
    assert not report.ok
    assert "does not exist" in report.results[0].message


def test_str_token_yes_is_true() -> None:
    report = pyinframe.run(
        '<config><file path="/definitely/not/x" exists="$$flag$$"/></config>',
        {"flag": "yes"},
    )
    assert not report.ok
    assert "does not exist" in report.results[0].message


def test_int_token_for_size_attribute() -> None:
    report = pyinframe.run(
        '<config><file path="/definitely/not/x" exists="true" min_size="$$n$$"/></config>',
        {"n": 10},
    )
    # Missing file short-circuits before size checks; the int token must parse.
    assert "does not exist" in report.results[0].message


def test_null_token_in_bool_attribute_is_rejected() -> None:
    with pytest.raises(pyinframe.ConfigError) as captured:
        pyinframe.load_config(
            '<config><file path="/x" exists="$$nothing$$"/></config>', {"nothing": None}
        )
    assert "is not a boolean" in str(captured.value)


def test_null_token_in_int_attribute_is_rejected() -> None:
    with pytest.raises(pyinframe.ConfigError) as captured:
        pyinframe.load_config(
            '<config><file path="/x" min_size="$$nothing$$"/></config>', {"nothing": None}
        )
    assert "is not an integer" in str(captured.value)


def test_duration_accepts_int_token() -> None:
    parsed = pyinframe.load_config(
        '<config><process program="/bin/true" timeout="$$ms$$"/></config>', {"ms": 250}
    )
    assert parsed.task_count == 1


def test_duration_rejects_float_token() -> None:
    with pytest.raises(pyinframe.ConfigError):
        pyinframe.load_config(
            '<config><process program="/bin/true" timeout="$$secs$$"/></config>',
            {"secs": 1.5},
        )


def test_unused_tokens_are_ignored() -> None:
    parsed = pyinframe.load_config(
        '<config><file path="/x"/></config>', {"whatever": 1}
    )
    assert parsed.task_count == 1


def test_case_insensitive_mode_and_encoding() -> None:
    parsed = pyinframe.load_config(
        '<config><file path="/x" content_regex="a" mode="WHOLE" '
        'encoding="Latin1" max_bytes="16"/></config>',
        {},
    )
    assert parsed.task_count == 1
