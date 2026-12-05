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


# --- additional render coverage -----------------------------------------------


def test_empty_block_is_null() -> None:
    _, values = render('<config><file a="$$$$"/></config>', {})
    (record,) = values.values()
    assert record["kind"] == "null"


def test_whitespace_only_block_is_null() -> None:
    _, values = render('<config><file a="$$   $$"/></config>', {})
    (record,) = values.values()
    assert record["kind"] == "null"


def test_indented_multiline_block_dedents() -> None:
    xml = '<config><file a="$$\n    x = 2\n    y = x * 3\n    y\n$$"/></config>'
    _, values = render(xml, {})
    (record,) = values.values()
    assert record["kind"] == "int"
    assert record["value"] == 6


def test_multiline_loop_block_uses_last_expression() -> None:
    xml = (
        '<config><file a="$$\n'
        "total = 0\n"
        "for i in range(4):\n"
        "    total += i\n"
        "total\n"
        '$$"/></config>'
    )
    _, values = render(xml, {})
    (record,) = values.values()
    assert record["value"] == 6


def test_def_block_returns_last_expression() -> None:
    _, values = render(
        '<config><file a="$$def f(x): return x * 2\nf(21)$$"/></config>', {}
    )
    (record,) = values.values()
    assert record["value"] == 42


def test_lambda_block() -> None:
    _, values = render('<config><file a="$$(lambda: 5)()$$"/></config>', {})
    (record,) = values.values()
    assert record["value"] == 5


def test_import_statement_in_block() -> None:
    _, values = render(
        '<config><file a="$$import string\nstring.digits$$"/></config>', {}
    )
    (record,) = values.values()
    assert record["value"] == "0123456789"


def test_block_ending_in_statement_returns_null() -> None:
    _, values = render('<config><file a="$$x = 1\nif x: pass$$"/></config>', {})
    (record,) = values.values()
    assert record["kind"] == "null"


def test_namespaces_are_isolated_between_renders() -> None:
    render('<config><file a="$$x = 3$$"/></config>', {})
    with pytest.raises(TemplateError):
        render('<config><file a="$$x$$"/></config>', {})


@pytest.mark.parametrize(
    ("expression", "kind", "value", "text"),
    [
        ("True", "bool", True, "true"),
        ("False", "bool", False, "false"),
        ("-3", "int", -3, "-3"),
        ("2**10", "int", 1024, "1024"),
        ("2.5", "float", 2.5, "2.5"),
        ("None", "null", None, ""),
        ("'plain'", "str", "plain", "plain"),
    ],
)
def test_scalar_classification(expression: str, kind: str, value: object, text: str) -> None:
    _, values = render(f'<config><file a="$${expression}$$"/></config>', {})
    (record,) = values.values()
    assert record["kind"] == kind
    assert record["value"] == value
    assert record["text"] == text


def test_bytes_value_is_an_object() -> None:
    _, values = render("<config><file a=\"$$b'x'$$\"/></config>", {})
    (record,) = values.values()
    assert record["kind"] == "object"
    assert record["value"] == "b'x'"


def test_dict_classification() -> None:
    _, values = render('<config><file a="$$d$$"/></config>', {"d": {"k": 1}})
    (record,) = values.values()
    assert record["kind"] == "object"
    assert record["value"] == "{'k': 1}"
    assert record["text"] == "{'k': 1}"


@pytest.mark.parametrize(
    ("flags", "prefix"),
    [
        (re.IGNORECASE, "(?i)"),
        (re.MULTILINE, "(?m)"),
        (re.DOTALL, "(?s)"),
        (re.IGNORECASE | re.MULTILINE, "(?i)(?m)"),
        (re.IGNORECASE | re.MULTILINE | re.DOTALL, "(?i)(?m)(?s)"),
        (0, ""),
    ],
)
def test_regex_flag_prefixes(flags: int, prefix: str) -> None:
    _, values = render(
        '<config><file a="$$pattern$$"/></config>', {"pattern": re.compile("x", flags)}
    )
    (record,) = values.values()
    assert record["kind"] == "regex"
    assert record["value"] == prefix + "x"


def test_bytes_pattern_rejected() -> None:
    with pytest.raises(TemplateError) as captured:
        render(
            '<config><file a="$$pattern$$"/></config>', {"pattern": re.compile(b"x")}
        )
    assert "bytes" in str(captured.value)


def test_division_by_zero_is_wrapped_with_location() -> None:
    with pytest.raises(TemplateError) as captured:
        render('<config>\n<file a="$$1 / 0$$"/></config>', {}, filename="c.xml")
    message = str(captured.value)
    assert "c.xml:2:" in message
    assert "division by zero" in message


def test_name_error_is_wrapped() -> None:
    with pytest.raises(TemplateError) as captured:
        render('<config><file a="$$nope$$"/></config>', {})
    assert "nope" in str(captured.value)
    assert "failed to evaluate block" in str(captured.value)


def test_type_error_expression_is_wrapped() -> None:
    with pytest.raises(TemplateError) as captured:
        render("<config><file a=\"$$1 + 'x'$$\"/></config>", {})
    assert "unsupported operand type" in str(captured.value)


def test_failing_repr_becomes_classify_error() -> None:
    class Boom:
        def __repr__(self) -> str:
            raise RuntimeError("boom")

    with pytest.raises(TemplateError) as captured:
        render('<config><file a="$$boom$$"/></config>', {"boom": Boom()})
    assert "failed to classify block result" in str(captured.value)


def test_non_string_xml_text_is_rejected() -> None:
    with pytest.raises(TypeError):
        render(123, {})


def test_blocks_get_sequential_unique_tokens() -> None:
    rendered, values = render(
        '<config><file a="$$x$$" b="$$x$$" c="$$x$$"/></config>', {"x": 1}
    )
    tokens = list(values)
    assert len(tokens) == 3
    assert len(set(tokens)) == 3
    assert tokens[-1].endswith("_2__")
    assert rendered.count("__PYINF_") == 3


def test_block_in_element_text_position() -> None:
    rendered, values = render("<config><file>$$x$$</file></config>", {"x": None})
    (record,) = values.values()
    assert record["kind"] == "null"
    assert list(values)[0] in rendered


def test_comment_with_bare_dollars_is_literal() -> None:
    rendered, values = render(
        '<config><!-- $$ --> <file path="$$p$$"/></config>', {"p": "ok"}
    )
    assert "<!-- $$ -->" in rendered
    assert len(values) == 1


def test_cdata_content_is_literal() -> None:
    rendered, values = render(
        '<config><![CDATA[$$secret$$]]><file path="$$p$$"/></config>', {"p": "ok"}
    )
    assert "$$secret$$" in rendered
    assert len(values) == 1


def test_unterminated_comment_swallows_rest() -> None:
    rendered, values = render('<config><!-- $$p$$', {"p": "ok"})
    assert values == {}
    assert "$$p$$" in rendered


def test_escape_sequence_in_text_node() -> None:
    rendered, values = render(r"<config><file>a\$\$b</file></config>", {})
    assert "a$$b" in rendered
    assert values == {}


def test_fstring_block() -> None:
    _, values = render("<config><file a=\"$$f'{base}/x'$$\"/></config>", {"base": "/log"})
    (record,) = values.values()
    assert record["value"] == "/log/x"


def test_method_call_and_subscript_blocks() -> None:
    _, values = render('<config><file a="$$obj.upper()$$"/></config>', {"obj": "abc"})
    (record,) = values.values()
    assert record["value"] == "ABC"

    _, values = render("<config><file a=\"$$d['k']$$\"/></config>", {"d": {"k": 7}})
    (record,) = values.values()
    assert record["value"] == 7


def test_builtin_functions_available() -> None:
    _, values = render('<config><file a="$$sum(range(3))$$"/></config>', {})
    (record,) = values.values()
    assert record["value"] == 3


def test_default_filename_in_errors() -> None:
    with pytest.raises(TemplateError) as captured:
        render('<config><file a="$$if$$"/></config>', {})
    assert str(captured.value).startswith("<config>:")


def test_error_object_exposes_fields() -> None:
    with pytest.raises(TemplateError) as captured:
        render('<config>\n<file a="$$oops$$"/></config>', {}, filename="x.xml")
    error = captured.value
    assert error.filename == "x.xml"
    assert error.line == 2
    assert error.column is not None
    assert error.block == "oops"
