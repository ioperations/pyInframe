from __future__ import annotations

import os
import re

import pytest

import pyinframe
from pyinframe.template import TemplateError, render


class Settings:
    def __init__(self) -> None:
        self.name = "worker"
        self.nested = type("Nested", (), {"value": 7})()


def test_basic_interpolation() -> None:
    rendered, values = render(
        '<config><file path="$$base + \"/app.log\"$$"/></config>',
        {"base": "/var/log"},
    )
    (record,) = values.values()
    assert record["kind"] == "str"
    assert record["value"] == "/var/log/app.log"
    assert "__PYINF_" in rendered


def test_statement_block_uses_last_expression() -> None:
    rendered, values = render(
        '<config><file path="$$ token = 41\ntoken + 1 $$"/></config>',
        {},
    )
    (record,) = values.values()
    assert record["kind"] == "int"
    assert record["value"] == 42


def test_shared_namespace_across_blocks() -> None:
    rendered, values = render(
        '<config><file a="$$x = 5$$" b="$$x + 1$$"/></config>',
        {},
    )
    records = list(values.values())
    assert records[0]["kind"] == "null"
    assert records[1]["kind"] == "int"
    assert records[1]["value"] == 6


def test_user_globals_are_not_mutated() -> None:
    globals_dict = {"value": 1}
    render("<config><file path=\"$$value = 2$$\"/></config>", globals_dict)
    assert globals_dict == {"value": 1}


def test_escape_literal_dollar_pair() -> None:
    rendered, values = render(r'<config><file path="\$\$"/></config>', {})
    assert 'path="$$"' in rendered
    assert values == {}


def test_comments_cdata_and_pi_are_not_evaluated() -> None:
    rendered, values = render(
        '<config><!-- $$no$$ --><file path="$$yes$$"/></config>',
        {"yes": "ok", "no": "bad"},
    )
    assert "$$no$$" in rendered
    assert values and next(iter(values.values()))["value"] == "ok"


def test_hierarchical_reference() -> None:
    settings = Settings()
    rendered, values = render(
        '<config><file path="$$settings.nested.value$$"/></config>',
        {"settings": settings},
    )
    (record,) = values.values()
    assert record["kind"] == "int"
    assert record["value"] == 7


def test_pathlike_and_pattern_classification(tmp_path) -> None:
    path = tmp_path / "a.txt"
    rendered, values = render(
        '<config><file a="$$path$$" b="$$pattern$$"/></config>',
        {"path": path, "pattern": re.compile("^x$", re.IGNORECASE)},
    )
    records = list(values.values())
    assert records[0]["kind"] == "path"
    assert records[0]["value"] == str(path)
    assert records[1]["kind"] == "regex"
    assert records[1]["value"] == "(?i)^x$"


def test_none_embedded_is_empty_and_whole_is_null() -> None:
    _, values = render(
        '<config><file a="pre$$value$$post" b="$$value$$"/></config>',
        {"value": None},
    )
    records = list(values.values())
    assert records[0]["kind"] == "null"
    assert records[0]["text"] == ""
    assert records[1]["kind"] == "null"


def test_containers_stringify() -> None:
    _, values = render(
        '<config><file a="$$items$$" b="pre$$items$$"/></config>',
        {"items": [1, 2]},
    )
    records = list(values.values())
    assert records[0]["kind"] == "object"
    assert records[0]["value"] == "[1, 2]"
    assert records[1]["text"] == "[1, 2]"


def test_unterminated_block_reports_location() -> None:
    with pytest.raises(TemplateError) as captured:
        render('<config>\n<file path="$$oops"/>\n</config>', {"oops": 1}, filename="x.xml")
    message = str(captured.value)
    assert "x.xml" in message
    assert "unterminated" in message


def test_syntax_error_reports_location() -> None:
    with pytest.raises(TemplateError) as captured:
        render('<config>\n<file path="$$if$$"/>\n</config>', {}, filename="x.xml")
    message = str(captured.value)
    assert "x.xml:2:" in message
    assert "syntax error" in message


def test_attribute_error_includes_chain() -> None:
    class Root:
        pass

    root = Root()
    with pytest.raises(TemplateError) as captured:
        render('<config><file path="$$root.missing.value$$"/></config>', {"root": root})
    assert "root.missing.value" in str(captured.value)


def test_unsupported_python_regex_flags_rejected() -> None:
    with pytest.raises(TemplateError):
        render(
            '<config><file path="$$pattern$$"/></config>',
            {"pattern": re.compile("x", re.VERBOSE)},
        )


def test_cdata_and_processing_instructions_are_not_evaluated() -> None:
    xml = (
        '<config>'
        '<!-- $$secret$$ -->'
        '<file path="$$yes$$"/>'
        '<?pi $$secret$$?>'
        '</config>'
    )
    rendered, values = render(xml, {"yes": "ok", "secret": "bad"})
    assert rendered.count("$$secret$$") == 2
    (record,) = values.values()
    assert record["value"] == "ok"
