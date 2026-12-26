"""Benchmark an experimental item filter against the faithful Store reconstruction.

Run with Python 3 and GCC or Clang on x86-64 Linux. Exit 77 skips timing
when AVX2 is unavailable. The synthetic snapshots cover sparse and dense
item loads, with a fixed set and a rotation through 32 sets. No game data
or DLL is required. This experiment does not install an enhanced override.
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    root = Path(__file__).resolve().parents[2]
    source = (root / "src/cgame_mp/cg_predict_mp.cpp").read_text()
    start = source.index("void CG_BuildItemList(")
    end = source.index("\n}", start) + 2
    with tempfile.TemporaryDirectory() as tmp:
        directory = Path(tmp)
        (directory / "reference.inl").write_text(
            source[start:end].replace("CG_BuildItemList", "OriginalBuildItemList") + "\n")
        exe = directory / "items"
        subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-O2", "-fno-strict-aliasing",
                        "-Iinclude", "-I" + tmp, *sys.argv[1:],
                        "tests/enhanced/item_filter_native.cpp", "-o", exe], cwd=root, check=True)
        return subprocess.run([exe]).returncode


if __name__ == "__main__":
    sys.exit(main())
