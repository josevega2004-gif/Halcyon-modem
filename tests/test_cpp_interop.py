"""The transmitter-identity interop check runs on every pytest invocation.

``cpp/tests/interop.py`` proves that for the same text and rung the Python and
C++ transmitters emit the same samples to float32 rounding, and that each
receiver decodes the other's frames.  TX identity is what makes the one-air-
interface claim hold for every rung rather than the ones spot-checked
elsewhere, so it must not depend on someone remembering to run the script.
This wraps the script and fails if any check fails (~14 s).
"""

import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
CPP = ROOT / "cpp"
BIN = CPP / "build" / "halcyon-modem"


def _build() -> None:
    """Compile the core, or skip on a machine with no toolchain."""
    if BIN.is_file():
        return
    if shutil.which("make") is None or shutil.which("g++") is None:
        pytest.skip("no make/g++ here, cannot exercise the C++ binary")
    built = subprocess.run(["make", "-s", "-C", str(CPP)], capture_output=True, text=True)
    assert built.returncode == 0, built.stderr


def test_cpp_python_interop():
    _build()
    r = subprocess.run(
        ["python3", str(CPP / "tests" / "interop.py")],
        cwd=str(ROOT),
        capture_output=True,
        text=True,
        timeout=600,
    )
    assert r.returncode == 0, f"interop failed:\n{r.stdout[-2000:]}\n{r.stderr[-800:]}"
    assert "all interop checks passed" in r.stdout, r.stdout[-2000:]
