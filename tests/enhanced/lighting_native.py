"""Run native P0125 differential and timing checks. Pass sanitizer flags as arguments."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    root = Path(__file__).resolve().parents[2]
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        # Preserve the actual update functions. The harness supplies image and writer fakes.
        units = []
        for path, name in (("src/gfx_d3d", "stock"), ("enhanced/gfx_d3d", "d3d"), ("enhanced/gfx_vk", "vk")):
            source = (root / path / "r_model_lighting.cpp").read_text()
            start = source.index("void sub_14063DCB0(")
            end = source.index("\n}", start) + 2
            units.append(source[start:end].replace("sub_14063DCB0", name, 1))
        (work / "lighting.inl").write_text("\n".join(units))
        exe = work / "lighting"
        subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-O2", "-Ienhanced/include",
                        "-I" + tmp, *sys.argv[1:], "tests/enhanced/lighting_native.cpp", "-o", exe],
                       cwd=root, check=True)
        return subprocess.run([exe]).returncode


if __name__ == "__main__":
    sys.exit(main())
