from __future__ import annotations

import os
from typing import Any, Mapping, Optional, Tuple, Union

from . import _pyinframe
from .context import caller_globals
from .template import render


def _read_config(config: Union[str, os.PathLike[str]]) -> Tuple[str, str]:
    if isinstance(config, os.PathLike):
        path = os.fspath(config)
        with open(path, "r", encoding="utf-8") as stream:
            return stream.read(), path

    if not isinstance(config, str):
        raise TypeError("config must be a path, an os.PathLike, or XML text")

    try:
        is_file = os.path.exists(config)
    except OSError:
        is_file = False

    if is_file:
        with open(config, "r", encoding="utf-8") as stream:
            return stream.read(), config

    if config.lstrip("\ufeff \t\r\n").startswith("<"):
        return config, "<config>"

    raise FileNotFoundError(config)


def render_config(
    config: Union[str, os.PathLike[str]],
    globals: Optional[Mapping[str, Any]] = None,
) -> Tuple[str, dict]:
    if globals is None:
        globals = caller_globals()
    text, filename = _read_config(config)
    return render(text, globals=globals, filename=filename)


def run(
    config: Union[str, os.PathLike[str]],
    globals: Optional[Mapping[str, Any]] = None,
    stop_on_error: Optional[bool] = None,
):
    if globals is None:
        globals = caller_globals()
    text, filename = _read_config(config)
    rendered, values = render(text, globals=globals, filename=filename)
    parsed = _pyinframe.load_config(rendered, values)
    if stop_on_error is not None:
        parsed.stop_on_error = bool(stop_on_error)
    return _pyinframe.Engine(parsed).run()


def load_config(
    config: Union[str, os.PathLike[str]],
    globals: Optional[Mapping[str, Any]] = None,
):
    if globals is None:
        globals = caller_globals()
    text, filename = _read_config(config)
    rendered, values = render(text, globals=globals, filename=filename)
    return _pyinframe.load_config(rendered, values)
