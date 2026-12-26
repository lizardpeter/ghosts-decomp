"""Check the enhanced CPU kernels on a native host. No game executable required."""
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
CXX = os.environ.get("CXX", "g++")


@unittest.skipUnless(sys.platform == "linux" and platform.machine() == "x86_64" and shutil.which(CXX),
                     "requires a native x86-64 Linux compiler")
class NativeSIMD(unittest.TestCase):
    def check_program(self, command):
        result = subprocess.run(command, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if result.returncode == 77:
            self.skipTest("host lacks AVX2")
        self.assertEqual(result.returncode, 0, result.stdout)

    def test_skinning(self):
        self.check_program([sys.executable, "tests/enhanced/skin_native.py", "-DIW6_VERIFY_ONLY"])

    @unittest.skipUnless(CXX == "g++", "requires GCC -mabi=ms")
    def test_skinning_ms_abi(self):
        self.check_program([sys.executable, "tests/enhanced/skin_native.py", "--ms-abi", "-DIW6_VERIFY_ONLY"])

    def test_skinning_guard_pages(self):
        self.check_program([sys.executable, "tests/enhanced/skin_native.py", "--guard"])

    def test_skeleton(self):
        self.check_program([sys.executable, "tests/enhanced/skel_native.py", "-DIW6_VERIFY_ONLY"])

    def test_lighting(self):
        self.check_program([sys.executable, "tests/enhanced/lighting_native.py", "-DIW6_VERIFY_ONLY"])

    def test_lighting_prefetch(self):
        self.check_program([sys.executable, "tests/enhanced/lighting_native.py",
                            "-DIW6_VERIFY_ONLY", "-DIW6_CHECK_PREFETCH"])

    def test_subdivision(self):
        self.check_program([sys.executable, "tests/enhanced/subdiv_native.py", "-DIW6_VERIFY_ONLY"])

    def test_water(self):
        self.check_program([sys.executable, "tests/enhanced/water_native.py", "-DIW6_VERIFY_ONLY"])

    def test_matrix(self):
        self.check_program([sys.executable, "tests/enhanced/matrix_native.py", "-DIW6_VERIFY_ONLY"])

    def check_instances(self, *extra):
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "smodel"
            subprocess.run([CXX, "-std=c++17", "-O2", "-ffp-contract=off", "-frounding-math", "-fno-strict-aliasing",
                            "-Ienhanced/include", "-Iinclude", "-DIW6_VERIFY_ONLY",
                            *extra, "tests/enhanced/smodel_native.cpp", "-o", exe], check=True, cwd=ROOT)
            self.check_program([exe])

    def test_instances(self):
        self.check_instances()

    def test_instances_vulkan(self):
        self.check_instances("-DIW6_VULKAN", "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections")


if __name__ == "__main__":
    unittest.main()
