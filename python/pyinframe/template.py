from __future__ import annotations

import ast
import os
import re
import secrets
import textwrap
from typing import Any, Dict, Iterator, List, Mapping, Optional, Tuple


class TemplateError(RuntimeError):
    """Raised when a ``$$...$$`` block cannot be rendered."""

    def __init__(
        self,
        message: str,
        *,
        filename: str = "<config>",
        line: Optional[int] = None,
        column: Optional[int] = None,
        block: Optional[str] = None,
    ) -> None:
        self.filename = filename
        self.line = line
        self.column = column
        self.block = block
        if line is not None:
            location = f"{filename}:{line}:{column or 1}: "
        else:
            location = f"{filename}: "
        super().__init__(location + message)


def _line_column(text: str, offset: int) -> Tuple[int, int]:
    line = text.count("\n", 0, offset) + 1
    last_newline = text.rfind("\n", 0, offset)
    column = offset - last_newline
    return line, column


def _scan(text: str, filename: str) -> Iterator[Tuple[str, str, int]]:
    literal: List[str] = []
    index = 0
    length = len(text)

    while index < length:
        if text.startswith("<!--", index):
            end = text.find("-->", index + 4)
            end = length if end < 0 else end + 3
            literal.append(text[index:end])
            index = end
            continue

        if text.startswith("<![CDATA[", index):
            end = text.find("]]>", index + 9)
            end = length if end < 0 else end + 3
            literal.append(text[index:end])
            index = end
            continue

        if text.startswith("<?", index):
            end = text.find("?>", index + 2)
            end = length if end < 0 else end + 2
            literal.append(text[index:end])
            index = end
            continue

        if text.startswith("\\$\\$", index):
            literal.append("$$")
            index += 4
            continue

        if text.startswith("$$", index):
            end = text.find("$$", index + 2)
            if end < 0:
                line, column = _line_column(text, index)
                raise TemplateError(
                    "unterminated $$ block",
                    filename=filename,
                    line=line,
                    column=column,
                )
            if literal:
                yield "literal", "".join(literal), 0
                literal.clear()
            yield "code", text[index + 2 : end], index + 2
            index = end + 2
            continue

        literal.append(text[index])
        index += 1

    if literal:
        yield "literal", "".join(literal), 0


def _attribute_chain(node: ast.AST) -> Optional[str]:
    parts: List[str] = []
    current = node
    while isinstance(current, ast.Attribute):
        parts.append(current.attr)
        current = current.value
    if isinstance(current, ast.Name):
        parts.append(current.id)
        return ".".join(reversed(parts))
    return None


def _eval_block(
    code: str,
    namespace: Dict[str, Any],
    filename: str,
    line: int,
    column: int,
) -> Any:
    code = textwrap.dedent(code).strip()
    try:
        tree = ast.parse(code, filename=filename, mode="exec")
    except SyntaxError as error:
        raise TemplateError(
            f"syntax error: {error.msg}",
            filename=filename,
            line=line,
            column=column,
            block=code,
        ) from error

    if not tree.body:
        return None

    last = tree.body[-1]
    prefix = tree.body[:-1]

    try:
        if prefix:
            module = ast.Module(body=prefix, type_ignores=[])
            ast.fix_missing_locations(module)
            exec(compile(module, filename, "exec"), namespace, namespace)

        if isinstance(last, ast.Expr):
            expression = ast.Expression(last.value)
            ast.fix_missing_locations(expression)
            return eval(compile(expression, filename, "eval"), namespace, namespace)

        module = ast.Module(body=[last], type_ignores=[])
        ast.fix_missing_locations(module)
        exec(compile(module, filename, "exec"), namespace, namespace)
        return None
    except Exception as error:
        detail = str(error)
        if isinstance(error, AttributeError) and isinstance(last, ast.Expr):
            chain = _attribute_chain(last.value)
            if chain:
                detail = f"{detail} (while resolving {chain})"
        raise TemplateError(
            f"failed to evaluate block: {detail}",
            filename=filename,
            line=line,
            column=column,
            block=code,
        ) from error


def _regex_pattern(value: re.Pattern) -> str:
    unsupported = value.flags & (re.VERBOSE | re.LOCALE | re.DEBUG)
    if unsupported:
        raise ValueError(
            "unsupported Python regex flags for RE2 "
            "(VERBOSE/LOCALE/DEBUG are not supported)"
        )

    pattern = value.pattern
    if isinstance(pattern, bytes):
        raise ValueError("bytes regular expressions are not supported")

    prefix = ""
    if value.flags & re.IGNORECASE:
        prefix += "(?i)"
    if value.flags & re.MULTILINE:
        prefix += "(?m)"
    if value.flags & re.DOTALL:
        prefix += "(?s)"
    return prefix + pattern


def _classify(value: Any) -> Tuple[str, Any, str]:
    if value is None:
        return "null", None, ""
    if isinstance(value, bool):
        return "bool", value, "true" if value else "false"
    if isinstance(value, int):
        return "int", int(value), str(value)
    if isinstance(value, float):
        return "float", float(value), repr(value)
    if isinstance(value, str):
        return "str", value, value
    if isinstance(value, os.PathLike):
        path = os.fsdecode(os.fspath(value))
        return "path", path, path
    if isinstance(value, re.Pattern):
        pattern = _regex_pattern(value)
        return "regex", pattern, pattern
    return "object", repr(value), str(value)


def _new_nonce(text: str) -> str:
    while True:
        nonce = secrets.token_hex(6)
        if nonce not in text and f"__PYINF_{nonce}_" not in text:
            return nonce


def render(
    xml_text: str,
    globals: Optional[Mapping[str, Any]] = None,
    filename: str = "<config>",
) -> Tuple[str, Dict[str, Dict[str, Any]]]:
    """Render ``$$...$$`` blocks into typed tokens.

    Returns ``(tokenized_xml, values)`` where ``values`` maps each token to a
    record consumed by the native config loader.
    """

    if not isinstance(xml_text, str):
        raise TypeError("xml_text must be a string")

    namespace: Dict[str, Any] = dict(globals or {})
    nonce = _new_nonce(xml_text)
    output: List[str] = []
    values: Dict[str, Dict[str, Any]] = {}
    block_index = 0

    for kind, content, offset in _scan(xml_text, filename):
        if kind == "literal":
            output.append(content)
            continue

        line, column = _line_column(xml_text, offset)
        try:
            value = _eval_block(content, namespace, filename, line, column)
            tag, payload, text = _classify(value)
        except TemplateError:
            raise
        except Exception as error:
            raise TemplateError(
                f"failed to classify block result: {error}",
                filename=filename,
                line=line,
                column=column,
                block=content,
            ) from error

        token = f"__PYINF_{nonce}_{block_index}__"
        values[token] = {"kind": tag, "value": payload, "text": text}
        output.append(token)
        block_index += 1

    return "".join(output), values
