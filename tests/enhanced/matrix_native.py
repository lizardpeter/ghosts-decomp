"""Native differential test and microbenchmark for enhanced matrix arithmetic."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    root = Path(__file__).resolve().parents[2]
    source = (root / "src/universal/com_math.cpp").read_text()
    with tempfile.TemporaryDirectory() as tmp:
        directory = Path(tmp)
        with (directory / "reference.inl").open("w") as f:
            for name in ("MatrixMultiply44", "MatrixTranspose44"):
                start = source.index("void " + name + "(")
                end = source.index("\n}", start) + 2
                f.write(source[start:end].replace(name, "Original" + name) + "\n")
        exe = directory / "matrix"
        subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-O2", "-ffp-contract=off",
                        "-Ienhanced/include", "-Iinclude", "-I" + tmp, *sys.argv[1:],
                        "tests/enhanced/matrix_native.cpp", "-o", exe], cwd=root, check=True)
        return subprocess.run([exe]).returncode


if __name__ == "__main__":
    sys.exit(main())
