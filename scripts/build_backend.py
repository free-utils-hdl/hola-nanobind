"""PEP 517 backend wrapper.

Wraps scikit-build-core's backend and makes ``delvewheel repair`` mandatory
for Windows wheel builds, so MSVC-built wheels always vendor external runtime
DLLs such as ``MSVCP140.dll``. Optional linked builds are skipped.
"""

from __future__ import annotations

import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

from scikit_build_core.build import (
    build_editable,
    build_sdist,
    get_requires_for_build_editable,
    get_requires_for_build_sdist,
    get_requires_for_build_wheel,
    prepare_metadata_for_build_editable,
    prepare_metadata_for_build_wheel,
)
from scikit_build_core.build import build_wheel as _build_wheel

__all__ = [
    "build_editable",
    "build_sdist",
    "build_wheel",
    "get_requires_for_build_editable",
    "get_requires_for_build_sdist",
    "get_requires_for_build_wheel",
    "prepare_metadata_for_build_editable",
    "prepare_metadata_for_build_wheel",
]


_ALLOWED_IMPORT_PREFIXES = ("api-ms-win-", "ext-ms-win-", "python3", "vcruntime140")
_ALLOWED_IMPORTS = frozenset(
    {
        "advapi32.dll",
        "bcrypt.dll",
        "combase.dll",
        "crypt32.dll",
        "dbghelp.dll",
        "gdi32.dll",
        "iphlpapi.dll",
        "kernel32.dll",
        "kernelbase.dll",
        "msvcrt.dll",
        "ncrypt.dll",
        "ntdll.dll",
        "ole32.dll",
        "oleaut32.dll",
        "psapi.dll",
        "rpcrt4.dll",
        "secur32.dll",
        "shell32.dll",
        "shlwapi.dll",
        "user32.dll",
        "userenv.dll",
        "uuid.dll",
        "version.dll",
        "winmm.dll",
        "winspool.drv",
        "ws2_32.dll",
    }
)


def _wheel_needs_delvewheel(wheel: Path) -> bool:
    """Return True if a Windows extension imports non-system/non-CPython DLLs."""
    try:
        import pefile
    except ImportError:
        return True
    try:
        with zipfile.ZipFile(wheel) as zf:
            names = zf.namelist()
            if any(name.endswith("dist-info/DELVEWHEEL") for name in names):
                return False
            pyd_files = [name for name in names if name.lower().endswith(".pyd")]
            if not pyd_files:
                return False
            for name in pyd_files:
                pe = pefile.PE(data=zf.read(name), fast_load=True)
                pe.parse_data_directories(
                    directories=[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_IMPORT"]]
                )
                for entry in getattr(pe, "DIRECTORY_ENTRY_IMPORT", []):
                    dll = entry.dll.decode("ascii", "ignore").lower()
                    if dll in _ALLOWED_IMPORTS or dll.startswith(
                        _ALLOWED_IMPORT_PREFIXES
                    ):
                        continue
                    return True
    except Exception:
        return True
    return False


def _repair_windows_wheel(wheel_directory: str, wheel_name: str) -> None:
    wheel = Path(wheel_directory) / wheel_name
    with tempfile.TemporaryDirectory(prefix="hola_nano_delvewheel_") as tmp_dir:
        result = subprocess.run(
            [sys.executable, "-m", "delvewheel", "repair", "-w", tmp_dir, str(wheel)],
            capture_output=True,
            text=True,
            check=False,
        )
        if result.returncode != 0:
            raise RuntimeError(
                f"delvewheel repair failed for {wheel_name}:\n"
                f"{result.stdout}{result.stderr}"
            )
        repaired = Path(tmp_dir) / wheel_name
        if not repaired.is_file():
            raise RuntimeError(f"delvewheel repair did not produce {wheel_name}")
        shutil.move(str(repaired), str(wheel))


def build_wheel(
    wheel_directory: str,
    config_settings: dict[str, str | list[str]] | None = None,
    metadata_directory: str | None = None,
) -> str:
    wheel_name = _build_wheel(wheel_directory, config_settings, metadata_directory)
    wheel = Path(wheel_directory) / wheel_name
    if sys.platform == "win32" and _wheel_needs_delvewheel(wheel):
        _repair_windows_wheel(wheel_directory, wheel_name)
    return wheel_name
