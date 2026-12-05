from __future__ import annotations

import inspect
from typing import Any, Dict


def caller_globals() -> Dict[str, Any]:
    """Return a copy of the caller's module-level globals."""

    frame = inspect.currentframe()
    try:
        caller = frame.f_back.f_back if frame and frame.f_back else None
        return dict(caller.f_globals) if caller is not None else {}
    finally:
        del frame
