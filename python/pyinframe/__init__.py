from __future__ import annotations

from . import _pyinframe
from .runner import load_config, render_config, run
from .template import TemplateError, render

Config = _pyinframe.Config
Engine = _pyinframe.Engine
Report = _pyinframe.Report
Result = _pyinframe.Result
ConfigError = _pyinframe.ConfigError
RegexError = _pyinframe.RegexError
FileCheckError = _pyinframe.FileCheckError

__version__ = _pyinframe.__version__

__all__ = [
    "Config",
    "ConfigError",
    "Engine",
    "FileCheckError",
    "RegexError",
    "Report",
    "Result",
    "TemplateError",
    "__version__",
    "load_config",
    "render",
    "render_config",
    "run",
]
