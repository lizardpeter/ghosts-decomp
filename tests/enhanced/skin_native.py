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
        flags = [os.environ.get("CXX", "g++"), "-std=c++17", "-O2", "-ffp-contract=off",
                 "-Ienhanced/include", "-Iinclude", "-Ienhanced/gfx_d3d", "-I" + tmp]
        extra = list(sys.argv[1:])
        driver = "tests/enhanced/skin_native.cpp"
        if "--guard" in extra:
            extra.remove("--guard")
            driver = "tests/enhanced/skin_guard.cpp"
        if "--ms-abi" in extra:
            extra.remove("--ms-abi")
            obj = directory / "skin.o"
            subprocess.run([*flags, "-nostdinc++", "-mabi=ms", "-ffreestanding", "-fno-exceptions",
                            "-fno-builtin", "-mno-red-zone", "-fno-strict-aliasing", "-fwrapv",
                            "-c", "tests/enhanced/skin_msabi.cpp", "-o", obj], cwd=root, check=True)
            extra.extend(["-DIW6_TEST_MS_ABI", obj])
        subprocess.run([*flags, *extra, driver, "-o", exe], cwd=root, check=True)
        return subprocess.run([exe]).returncode


if __name__ == "__main__":
    sys.exit(main())
