"""P0130. Compile the CPU parts of the actual water workers on an AVX2 host."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    root = Path(__file__).resolve().parents[2]
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        units = []
        for path, name in (("src/gfx_d3d", "stock"), ("enhanced/gfx_d3d", "d3d"), ("enhanced/gfx_vk", "vk")):
            source = (root / path / "r_water.cpp").read_text()
            start = source.index("void R_UploadWaterTextureInternal(")
            end = source.index("R_LockImmediateContext();", start)
            body = source[start:end].replace("R_UploadWaterTextureInternal", name, 1) + "}"
            if name == "stock":
                pixels = source[source.index("static inline void WaterPixelsFromAmplitudes"):start]
                body = (pixels + body).replace("WaterPixelsFromAmplitudes", "stockPixels")
            units.append(body)
            if name != "stock":
                checks = source[source.index("if (!width", end):source.index("ID3D11Resource *texture;", end)]
                units.append("static void upload_" + name + "(unsigned width, unsigned height, int count) {"
                             "ID3D11Resource *staging = nullptr; " + checks + " R_UnlockImmediateContext(); }")
        (work / "workers.inl").write_text("\n".join(units))
        exe = work / "water"
        subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-O2", "-ffp-contract=off",
                        "-Ienhanced/include", "-I" + tmp, *sys.argv[1:], "tests/enhanced/water_native.cpp",
                        "-o", exe], cwd=root, check=True)
        return subprocess.run([exe] + (["--check"] if os.environ.get("CHECK_ONLY") else [])).returncode


if __name__ == "__main__":
    sys.exit(main())
