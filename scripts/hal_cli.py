"""Locate the native CLI for a selected JaszczurHAL checkout."""

import os
from pathlib import Path


def hal_launcher(hal_root: Path) -> list[str]:
    """Reuse a prepared executable of this checkout or call its bootstrap."""
    executable = os.environ.get("JH_EXECUTABLE")
    executable_root = os.environ.get("JH_EXECUTABLE_ROOT")
    if (executable and Path(executable).is_file() and executable_root and
            Path(executable_root).resolve() == hal_root):
        return [executable]
    if os.name == "nt":
        return ["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass",
                "-File", str(hal_root / "scripts" / "jh.ps1")]
    return [str(hal_root / "scripts" / "jh")]
