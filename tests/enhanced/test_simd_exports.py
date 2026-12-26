"""Check package entries against both Store DLLs before any game launch."""
import csv

from offline.package import ENHANCED
from harness import Image


def test_simd_exports(env):
    shared = (0x1401B3DC0, 0x140640610, 0x1406408A0, 0x14063FB50, 0x1405316F0, 0x140531BD0,
              0x1405561D0, 0x140556990)
    renderer = (0x1406175F0, 0x1406178B0, 0x140617D10, 0x14063DCB0, 0x14066ABE0)
    paths = [env.dll_path]
    vk = env.dll_path.parent.parent / "enhanced-vulkan" / "recon.dll"
    if vk.exists():
        paths.append(vk)
    for path in paths:
        exports = env.dll.exports if path == env.dll_path else Image(path).exports
        with path.with_name("recon.symbols.tsv").open() as f:
            # Enhanced objects come first. A faithful-only export isn't enough.
            sources = {}
            for row in csv.DictReader(f, delimiter="\t"):
                sources.setdefault(row["symbol"], row)
        for address in shared + renderer:
            symbol = ENHANCED[address]
            assert symbol in exports, (path, symbol)
            row = sources[symbol]
            assert row["va"] == f"{address:09X}", row
            assert row["source"].startswith("enhanced/"), row
            if path == vk and address in renderer:
                assert row["source"].startswith("enhanced/gfx_vk/"), row
