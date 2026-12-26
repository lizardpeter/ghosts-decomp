"""Run from any directory with Python 3 and a native x86-64 GCC or Clang."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    root = Path(__file__).resolve().parents[2]
    # Use the current faithful implementation without the game's link dependencies.
    source = (root / "src/universal/com_math.cpp").read_text()
    start = source.index("void Axis4ToQuat(")
    end = source.index("\n}", start) + 2
    with tempfile.TemporaryDirectory() as tmp:
        directory = Path(tmp)
        (directory / "axis.inl").write_text(source[start:end] + "\n")
        exe = directory / "skin"
        subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-O2", "-ffp-contract=off",
                        "-Ienhanced/include", "-Iinclude", "-Ienhanced/gfx_d3d", "-I" + tmp, *sys.argv[1:],
                        "tests/enhanced/skin_native.cpp", "-o", exe], cwd=root, check=True)
        return subprocess.run([exe]).returncode


if __name__ == "__main__":
    sys.exit(main())
