"""The local validator checks both manifest integrity and coverage of source tables."""
import hashlib
import io
import json
import shutil
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest.mock import patch

from tools import model
from tools.graph import sync, validate


class GraphValidationTests(unittest.TestCase):
    def setUp(self):
        root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.out = root / "analysis" / "graph"
        self.manifest = self.out / "manifest.json"
        self.enterContext(patch.object(model, "ROOT", root))
        self.enterContext(patch.multiple(sync, ROOT=root, OUT=self.out, config=model.config, load=model.load))
        (root / "target.toml").write_text(
            'graph = "fixture"\n[[build]]\nid = "one"\nexe = { sha256 = "abc" }\n'
            '[[build]]\nid = "missing"\nexe = { sha256 = "def" }\n')
        folder = root / "analysis" / "one"
        (folder / "ghidra").mkdir(parents=True)
        (folder / "functions.tsv").write_text(
            "va\tsize\tghidra_name\tpdb_name\tbytes_sha256\tdecompile\n"
            "140001000\t16\tFUN_140001000\t\t\tok\n"
            "140002000\t32\tFUN_140002000\t\t\tok\n")
        (root / "records").mkdir()
        (root / "records" / "names.tsv").write_text(
            "build\tva\tkind\tsymbol\tname\tsource\n"
            "one\t140001000\tfunction\t?Run@@YAXXZ\tRun\tui/example.cpp\n")
        self.callgraph = folder / "ghidra" / "callgraph.tsv"
        self.callgraph.write_text(
            "caller\tcallee\tkind\tsite\n"
            "140001000\t140002000\tcall\t140001002\n"
            "140001000\t140002000\ttailcall\t14000100A\n"
            "140002000\t000000002\tcall\t140002002\n")
        with redirect_stdout(io.StringIO()):
            sync.main()

    def change(self, name, mutate):
        """Make a self-consistent but incorrect import set, including hashes and counts."""
        path = self.out / f"{name}.jsonl"
        rows = [json.loads(line) for line in path.read_text().splitlines()]
        mutate(rows)
        path.write_text("".join(json.dumps(r) + "\n" for r in rows))
        manifest = json.loads(self.manifest.read_text())
        entry = next(e for e in manifest["imports"] if e["file"] == f"iw6/{path.name}")
        entry.update(rows=len(rows), sha256=hashlib.sha256(path.read_bytes()).hexdigest())
        self.manifest.write_text(json.dumps(manifest))

    def test_counts_reconcile_with_inputs(self):
        self.assertEqual(validate.validate(self.out), {
            "keys": 2, "sourcefiles": 1,
            "builds": [{"build": "one", "instances": 2, "calls": 2, "both_kinds": 1, "omitted": 1, "offsets": 1}],
        })

    def test_digest_even_when_json_values_match(self):
        path = self.out / "calls-one.jsonl"
        path.write_bytes(b" " + path.read_bytes())
        with self.assertRaisesRegex(ValueError, "SHA-256"):
            validate.validate(self.out)

    def test_manifest_and_dependencies(self):
        original = self.manifest.read_text()
        for reason, mutate in [
            ("wrong graph", lambda m: m.update(graph="other")),
            ("row count", lambda m: m["imports"][0].update(rows=0)),
            ("wrong import statement", lambda m: m["imports"][0].update(cypher="")),
            ("dependency order", lambda m: m["imports"].reverse()),
            ("missing import", lambda m: m["imports"].pop()),
            ("duplicate import", lambda m: m["imports"].append(m["imports"][0])),
        ]:
            with self.subTest(reason=reason), self.assertRaisesRegex(ValueError, reason):
                manifest = json.loads(original)
                mutate(manifest)
                self.manifest.write_text(json.dumps(manifest))
                validate.validate(self.out)

    def test_unlisted_files(self):
        (self.out / "stale.jsonl").write_text("")
        with self.assertRaisesRegex(ValueError, "stale.jsonl"):
            validate.validate(self.out)

    def test_unidentified_function_cannot_take_a_shared_key(self):
        self.change("functions-one", lambda rows: rows[1].update(key=rows[0]["key"]))
        with self.assertRaisesRegex(ValueError, "functions-one.jsonl:2: key"):
            validate.validate(self.out)

    def test_source_subsystem_must_match(self):
        self.change("sourcefiles", lambda rows: rows[0].update(subsystem="wrong"))
        with self.assertRaisesRegex(ValueError, "subsystem"):
            validate.validate(self.out)

    def test_wrong_build_in_callee(self):
        self.change("calls-one", lambda rows: rows[0].update(callee="two:140002000"))
        with self.assertRaisesRegex(ValueError, "calls-one.jsonl:1: callee"):
            validate.validate(self.out)

    def test_duplicate_call_cannot_replace_a_tailcall(self):
        self.change("calls-one", lambda rows: rows[1].update(kind="call"))
        with self.assertRaisesRegex(ValueError, "calls-one.jsonl:2: kind"):
            validate.validate(self.out)

    def test_calls_must_cover_all_sites_after_deduplication(self):
        self.change("calls-one", lambda rows: rows.pop())
        with self.assertRaisesRegex(ValueError, "calls-one.jsonl:2: missing row"):
            validate.validate(self.out)

    def test_invalid_graph_input_preserves_previous_complete_import(self):
        before = {p.name: p.read_bytes() for p in self.out.iterdir()}
        with self.callgraph.open("a") as f:
            f.write("140001000\t140009000\tcall\t140001005\n")
        with self.assertRaisesRegex(ValueError, "missing callee"):
            sync.main()
        self.assertEqual({p.name: p.read_bytes() for p in self.out.iterdir()}, before)

    def test_regeneration_removes_a_shard_that_no_longer_has_edges(self):
        self.callgraph.write_text("caller\tcallee\tkind\tsite\n")
        with redirect_stdout(io.StringIO()):
            sync.main()
        self.assertFalse((self.out / "calls-one.jsonl").exists())
        self.assertEqual(validate.validate(self.out)["builds"][0]["calls"], 0)

    def test_replay_accepts_additions_and_updated_instance_properties(self):
        current = shutil.copytree(self.out, self.out.parent / "current")
        self.change("calls-one", lambda rows: rows.pop())
        self.change("functions-one", lambda rows: rows[0].update(status="matches", line=82))
        validate.check_replay(self.out, current)

    def test_replay_detects_key_and_edge_changes_even_with_the_same_counts(self):
        current = shutil.copytree(self.out, self.out.parent / "current")
        for reason, shard, changes in [
            ("INSTANCE_OF", "functions-one", {"key": "common.obj::Run", "source": ""}),
            ("DEFINED_IN", "functions-one", {"source": "ui/previous.cpp"}),
            ("Function.name", "functions-one", {"name": "OtherAlias"}),
            ("CALLS", "calls-one", {"caller": "one:140002000"}),
            ("PART_OF", "sourcefiles", {"subsystem": "other"}),
        ]:
            with self.subTest(reason=reason), self.assertRaisesRegex(ValueError, reason):
                shutil.copytree(current, self.out, dirs_exist_ok=True)
                self.change(shard, lambda rows: rows[0].update(changes))
                validate.check_replay(self.out, current)

    def test_replay_rejects_an_older_statement_and_damaged_snapshot(self):
        previous = shutil.copytree(self.out, self.out.parent / "previous")
        old = json.loads(self.manifest.read_text())
        old["imports"][-1]["cypher"] = "older CALLS statement"
        self.manifest.write_text(json.dumps(old))
        with self.assertRaisesRegex(ValueError, "wrong import statement"):
            validate.check_replay(self.out, previous)
        shutil.copy(previous / "manifest.json", self.manifest)
        path = self.out / "calls-one.jsonl"
        path.write_bytes(b" " + path.read_bytes())
        with self.assertRaisesRegex(ValueError, "SHA-256"):
            validate.check_replay(self.out, previous)

    def test_replay_requires_a_complete_previous_inventory(self):
        current = shutil.copytree(self.out, self.out.parent / "current")
        (self.out / "calls-obsolete.jsonl").write_text("")
        with self.assertRaisesRegex(ValueError, "unlisted JSONL"):
            validate.check_replay(self.out, current)

    def test_replay_checks_for_a_function_shard_per_previous_build(self):
        current = shutil.copytree(self.out, self.out.parent / "current")
        self.change("builds", lambda rows: rows.append(dict(rows[0], id="unaccounted")))
        with self.assertRaisesRegex(ValueError, "build list"):
            validate.check_replay(self.out, current)
