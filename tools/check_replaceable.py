#!/usr/bin/env python3
"""Fails when optimisation bound a call to a function the build replaces.

    python3 tools/build_recon.py --build iw6mp64_MSStore_ship --enhanced --vulkan
    python3 tools/check_replaceable.py

enhanced/ replaces a src/ function by linking first, which only works on calls the linker sees. For every function that
two objects define, each function that calls it at -O0 (the calls written in the source) must still refer to its symbol
in the optimised object: a missing one was inlined or worked out from the wrong version (compile_replaceable in
tools/build_recon.py prevents that). Files whose own version is the one linked are free to inline it.
"""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import build_recon  # noqa: E402
import trap_calls  # noqa: E402

VULKAN = trap_calls.BUILD / "enhanced-vulkan"


def main():
    objects = trap_calls.load(VULKAN)
    first, replaced = {}, {}
    for source, o in objects:
        for name in o.external:
            if not name.startswith(("??$", "??_C@", "__real@", "__xmm@")):  # templates and constants: all copies alike
                if first.setdefault(name, source) != source:
                    replaced.setdefault(source, set()).add(name)
    calls = bad = 0
    with tempfile.TemporaryDirectory() as temp:
        for source, o in objects:
            names = replaced.get(source)
            if not names:
                continue
            path = ROOT / (source if source.startswith("enhanced/") else f"src/{source}")
            plain = Path(temp) / "plain.obj"
            include = [f"-I{ROOT / 'enhanced' / 'include'}", "-DIW6_VULKAN"] if source.startswith("enhanced/") else []
            subprocess.run([str(c) for c in ("clang++", "-std=c++17", *include, *build_recon.CFLAGS, "-c", path, "-o", plain)],
                           check=True)
            p = trap_calls.Object(plain)
            for caller, i in p.external.items():
                if caller not in o.external or caller in names:
                    continue
                now = {o.names[s] for s in o.refs.get(o.external[caller], ())}
                for callee in {p.names[s] for s in p.refs.get(i, ())} & names:
                    calls += 1
                    if callee not in now:
                        bad += 1
                        print(f"{source}: {caller} no longer calls the linked {callee} ({first[callee]})")
    print(f"{sum(map(len, replaced.values()))} replaced functions, {calls} calls to them in their own files, {bad} bound early")
    sys.exit(1 if bad or not calls else 0)


if __name__ == "__main__":
    main()
