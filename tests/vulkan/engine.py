#!/usr/bin/env python3
"""The Vulkan build's engine-side functions (enhanced/gfx_vk/r_*.cpp, rb_*.cpp), in the differential tests' emulator.

The Vulkan build (tools/build_recon.py --build iw6mp64_MSStore_ship --enhanced --vulkan) replaces the device-layer
functions with versions that call the Vulkan renderer. What those versions keep of the engine's own state (the dx
fields, dvars, the engine's structures) is checked here, with the renderer's own entry points (GfxVk_*, GfxDevice)
faked and logged: the emulator has no Vulkan. The renderer itself runs on a real Vulkan driver in tests/vulkan/run.py.

    python3 tools/build_recon.py --build iw6mp64_MSStore_ship --enhanced --vulkan
    python3 tests/vulkan/engine.py [-k name]

Each tests/vulkan/engine_*.py defines test_<name>(env), with env as in tests/enhanced/run.py.
"""
import importlib.util
import sys
import traceback
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / "tests" / "differential"))
sys.path.insert(0, str(ROOT / "tools"))

from harness import Image, Machine, original_exe  # noqa: E402
import symbols  # noqa: E402
import syms  # noqa: E402

_spec = importlib.util.spec_from_file_location("enhanced_run", ROOT / "tests" / "enhanced" / "run.py")
enhanced_run = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(enhanced_run)

BUILD = "iw6mp64_MSStore_ship"
OUT = ROOT / "build" / BUILD / "enhanced-vulkan"


class Env(enhanced_run.Env):
    """tests/enhanced's Env on the Vulkan build's DLL."""

    def __init__(self):
        self.dll = Image(OUT / "recon.dll")
        self.machine = Machine(Image(original_exe(BUILD)), self.dll)
        self.table = {name: va for name, (va, kind) in symbols.table(BUILD).items()}
        syms.BUILD = BUILD

    def data(self, name):
        if not hasattr(self, "_map"):
            self._map = {}
            for line in (OUT / "recon.map").read_text().splitlines():
                parts = line.split()
                if len(parts) >= 4 and ":" in parts[0] and len(parts[2]) == 16:
                    self._map.setdefault(parts[1], int(parts[2], 16))
        if name in self._map:
            return self._map[name]
        return next(va for sym, va in self._map.items() if sym.startswith(f"?{name}@@"))


def main():
    only = sys.argv[sys.argv.index("-k") + 1] if "-k" in sys.argv else None
    env = Env()
    passed = failed = 0
    for path in sorted(HERE.glob("engine_*.py")):
        spec = importlib.util.spec_from_file_location(path.stem, path)
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        for name in sorted(n for n in dir(mod) if n.startswith("test_")):
            if only and only not in name:
                continue
            try:
                getattr(mod, name)(env)
                print(f"ok   {path.stem}.{name}")
                passed += 1
            except Exception:
                print(f"FAIL {path.stem}.{name}")
                traceback.print_exc(limit=3)
                failed += 1
    print(f"{passed}/{passed + failed} passed")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
