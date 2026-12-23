"""P0063: the Store build's own fastfile loader with the enhanced DLL's zlib 1.4 inside.

Synthetic zones as in test_store.py (the same comparison: strings, assets, every byte of every block and pool); real
zones, when $IW6_FASTFILES names a folder of them, against the same load with the exe's own zlib. With
build/iw6mp64_MSStore_ship/enhanced/recon.dll mapped and the package's jumps at the three db_zlib functions. Needs
that DLL too: python3 tools/build_recon.py --build iw6mp64_MSStore_ship --enhanced.
"""
import random
import struct
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_store  # noqa: E402
from test_store import FASTFILES, HAVE_EXE, compare, iw6ff, zg  # noqa: E402

DLL = ROOT / "build" / "iw6mp64_MSStore_ship" / "enhanced" / "recon.dll"
REPLACED = {0x140695CC0: "db_inflateInit2_", 0x140695810: "db_inflate", 0x140695C60: "db_inflateEnd"}


def enhanced_loader(entered):
    """test_store.loader, always fresh, with the DLL's functions behind the exe's; `entered` counts their calls."""
    def loader(arena, fresh):
        import store_emu
        from unicorn import UC_HOOK_CODE
        L = store_emu.StoreLoader(arena)
        dll = store_emu.Image(DLL)
        L.mu.mem_map(dll.base, dll.size)
        L.mu.mem_write(dll.base, dll.data[:dll.size])
        for va, name in REPLACED.items():
            L.mu.mem_write(va, b"\xe9" + struct.pack("<i", dll.exports[name] - va - 5))
            L.mu.hook_add(UC_HOOK_CODE, lambda mu, at, size, n: entered.__setitem__(n, entered.get(n, 0) + 1), name,
                          dll.exports[name], dll.exports[name])
        return L
    return loader


@unittest.skipUnless(HAVE_EXE and DLL.exists(), "needs the Store exe and the enhanced DLL")
class EnhancedZlib(unittest.TestCase):
    def setUp(self):
        self.entered, self.saved = {}, test_store.loader
        test_store.loader = enhanced_loader(self.entered)

    def tearDown(self):
        test_store.loader = self.saved

    def check(self, ff, name):
        self.entered.clear()
        self.assertEqual(compare(ff, name, True), [])
        self.assertEqual(set(self.entered) - {"db_inflateEnd"}, {"db_inflateInit2_", "db_inflate"}, "the exe's zlib ran")

    def test_synthetic_zones(self):
        r = random.Random(0x63)
        for k in range(6):
            z = zg.with_references(zg.random_zone(r), r)
            self.check(zg.unsigned(z.xfile(zg.BIG)), f"synthetic{k}")

    @unittest.skipUnless(FASTFILES, "needs $IW6_FASTFILES")
    def test_real_zones(self):
        """The whole zone loaded by the game twice, with its own zlib and with the enhanced one: everything the same."""
        for p in sorted(Path(FASTFILES).glob("*.ff")):
            data, name = p.read_bytes(), p.name.split(".")[0]
            sizes = iw6ff.read_fastfile(data, name, max_assets=0).block_sizes
            arena = max(0x4000000, (sum(sizes) + 7 * 0x1000 + 0xFFFFFF) & ~0xFFFFFF)
            with self.subTest(zone=p.name):
                self.entered.clear()
                want = self.saved(arena, True).load(data, name)
                self.assertFalse(self.entered)
                got = test_store.loader(arena, True).load(data, name)
                self.assertGreater(self.entered["db_inflate"], 10)
                self.assertEqual(sorted(got), sorted(want))
                for key in want:
                    self.assertTrue(got[key] == want[key], key)
                self.assertGreater(len(want["linked"]), 10)


if __name__ == "__main__":
    unittest.main()
