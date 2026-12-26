"""P0133. Compare the enhanced subdivision load with the faithful buffer loop and mocked uploads."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    root = Path(__file__).resolve().parents[2]
    source = (root / "src/gfx_d3d/r_subdiv.cpp").read_text()
    start = source.index("void sub_1401B4100(XSurface *surf)")
    end = source.index("\n}", start) + 2
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        (work / "loader.inl").write_text(source[start:end] + "\n")
        exe = work / "subdiv"
        subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-O2", "-fno-strict-aliasing",
                        "-Ienhanced/include", "-Iinclude", "-I" + tmp, *sys.argv[1:],
                        "tests/enhanced/subdiv_native.cpp", "-o", exe], cwd=root, check=True)
        return subprocess.run([exe]).returncode


if __name__ == "__main__":
    sys.exit(main())
