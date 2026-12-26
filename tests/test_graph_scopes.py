"""A MAP name may be local to one translation unit, even when decorated."""
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from tools import model
from tools.graph import sync


class GraphScopeTests(unittest.TestCase):
    def setUp(self):
        root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.enterContext(patch.object(model, "ROOT", root))
        self.enterContext(patch.object(sync, "ROOT", root))
        self.builds = [{"id": "a"}, {"id": "b"}]

    def write_map(self, build, rows):
        path = model.ROOT / "analysis" / build / "map" / "publics.tsv"
        path.parent.mkdir(parents=True)
        path.write_text("va\tname\tflags\tlib\tobj\n" + rows)

    def test_aliases_qualify_by_object_across_multiple_builds(self):
        self.write_map("a",
                       "140001000\t?Init@@YAXXZ\tf\tcore\tcommon.obj\n"
                       "140002000\t?Init@@YAXXZ\tf\tui\tcommon.obj\n"
                       "140003000\t?Init@@YAXXZ\tf\tui\tmenu.obj\n")
        self.write_map("b", "140004000\t?Init@@YAXXZ\tf\tui\tcommon.obj\n")
        scopes = sync.map_scopes(self.builds)
        a = model.load("a")
        keys = sync.graph_keys(a, scopes)
        self.assertEqual(len(set(keys.values())), 3)
        self.assertEqual(keys["140002000"], sync.graph_keys(model.load("b"), scopes)["140004000"])
        self.assertEqual(a["140002000"].symbol, "?Init@@YAXXZ")
        self.assertEqual(a["140002000"].key, "?Init@@YAXXZ")

    def test_duplicate_map_rows_and_data_are_not_multiple_functions(self):
        self.write_map("a", "140001000\tRun\tf\t\tcommon.obj\n" * 2 +
                       "140002000\tRun\t\t\tdata.obj\n")
        self.write_map("b", "140003000\tRun\tf\t\tother.obj\n")
        self.assertEqual(sync.map_scopes(self.builds), {})

    def test_ambiguous_missing_and_conflicting_objects_keep_local_keys(self):
        self.write_map("a",
                       "140001000\tRun\tf\t\tcommon.obj\n"
                       "140002000\tRun\tf\t\tcommon.obj\n"
                       "140003000\tRun\tf\t\t\n"
                       "140004000\tRun\tf\t\tfirst.obj\n"
                       "140004000\tRun\tf\t\tsecond.obj\n")
        scopes = sync.map_scopes(self.builds)
        for va, key in sync.graph_keys(model.load("a"), scopes).items():
            self.assertEqual(key, f"a:{va}")
        # An authored symbol in a build without this MAP has no object evidence.
        recorded = model.Fn(build="b", va="140005000", symbol="Run", status="named")
        self.assertEqual(sync.graph_keys({recorded.va: recorded}, scopes)[recorded.va], "b:140005000")

    def test_repeated_plain_names_without_a_map_stay_local(self):
        fns = {va: model.Fn(build="b", va=va, name="Helper", status="named")
               for va in ("140001000", "140002000")}
        self.assertEqual(sync.graph_keys(fns, {}), {va: f"b:{va}" for va in fns})
