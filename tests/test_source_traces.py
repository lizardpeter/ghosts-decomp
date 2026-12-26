"""Small, synthetic Ghidra exports for the external library trace lookup."""
import tempfile
import unittest
from pathlib import Path

from tools.external import source_traces as traces


class ReferenceTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)
        (self.folder / "ghidra").mkdir()
        (self.folder / "disasm").mkdir()
        (self.folder / "functions.tsv").write_text("va\tinstructions\n140001000\t2\n140002000\t1\n")
        (self.folder / "ghidra/strings.tsv").write_text(
            "va\tvalue\n140001020\tShared\n140001030\tUnique\n140001040\tShared\n")
        self.asm = self.folder / "disasm/sample.asm"
        self.asm.write_text(
            "; 140001000  first\n"
            "  140001000  488D0D19000000       LEA RCX,[0x140001020]\n"
            "  140001007  4C8D0D22000000       LEA R9,[0x140001030]\n"
            "; 140002000  second\n"
            "  140002000  488D1539F0FFFF       LEA RDX,[0x140001040]\n")

    def test_duplicate_strings_and_negative_displacement(self):
        refs = traces.references(self.folder)
        self.assertEqual([r.string for r in refs["Shared"]], ["140001020", "140001040"])
        self.assertIsNone(traces.unique_owner(refs, ["Shared"]))
        self.assertEqual(traces.unique_owner(refs, ["Shared", "Unique"]), "140001000")
        self.assertIsNone(traces.unique_owner(refs, ["Unique", "Missing"]))
        self.assertIsNone(traces.unique_owner(refs, []))

    def test_string_width_comes_from_the_referenced_address(self):
        (self.folder / "ghidra/strings.tsv").write_text(
            "va\ttype\tvalue\n140001020\tunicode\tShared\n140001040\tstring\tShared\n")
        refs = traces.references(self.folder)
        self.assertEqual([r.string_type for r in refs["Shared"]], ["unicode", "string"])

    def test_disagreement_between_bytes_and_printed_address(self):
        self.asm.write_text(self.asm.read_text().replace("1539F0", "1538F0"))
        with self.assertRaisesRegex(ValueError, "140002000"):
            traces.references(self.folder)

    def test_register_must_agree_with_rex_and_modrm(self):
        self.asm.write_text(self.asm.read_text().replace("LEA R9", "LEA RCX"))
        with self.assertRaisesRegex(ValueError, "140001007"):
            traces.references(self.folder)

    def test_only_byte_checked_direct_calls_are_indexed(self):
        lines = self.asm.read_text().splitlines()
        lines[2] = "  140001007  E8F40F0000           CALL 0x140002000"
        lines[4] = "  140002000  E8FBEFFFFF           CALL 0x140001000"
        self.asm.write_text("\n".join(lines) + "\n")
        direct = {}
        traces.references(self.folder, direct)
        self.assertEqual(direct, {("140001000", "140001007"): "140002000",
                                  ("140002000", "140002000"): "140001000"})
        self.asm.write_text(self.asm.read_text().replace("E8F4", "E8F5").replace("E8FB", "E9FB"))
        direct.clear()
        traces.references(self.folder, direct)
        self.assertEqual(direct, {})

    def test_missing_file_cannot_make_a_string_unique(self):
        self.asm.write_text(self.asm.read_text().split("; 140002000")[0])
        with self.assertRaisesRegex(ValueError, "1 missing"):
            traces.references(self.folder)

    def test_truncated_body_with_both_headers_cannot_make_a_string_unique(self):
        self.asm.write_text(self.asm.read_text().split("  140002000  ")[0])
        with self.assertRaisesRegex(ValueError, "140002000 has 0 instructions, expected 1"):
            traces.references(self.folder)

    def test_count_includes_non_loads_and_rejects_truncated_instructions(self):
        lines = self.asm.read_text().splitlines()
        lines[-1] = "  140002000  C3                   RET"
        self.asm.write_text("\n".join(lines) + "\n")
        self.assertEqual(traces.unique_owner(traces.references(self.folder), ["Shared"]), "140001000")
        lines[-1] = "  140002000  488D15"
        self.asm.write_text("\n".join(lines) + "\n")
        with self.assertRaisesRegex(ValueError, "malformed instruction"):
            traces.references(self.folder)


class SourceTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)
        (self.folder / "client.cpp").write_text(
            'void Thing::Perform() {\n    log(__FUNCTION__);\n}\n'
            'void Failure() {\n    log("Error\\n  in job %u", n);\n}\n')

    def spec(self, name="ns::Thing::Perform", definition=1, trace="2"):
        return traces.anchor(dict(source="client.cpp", name=name, definition=definition, trace=trace),
                             self.folder)

    def test_qualified_name_and_export_whitespace(self):
        self.assertEqual(self.spec().literals, ("ns::Thing::Perform",))
        self.assertEqual(self.spec("Failure", 4, "5").literals, ("Error   in job %u",))

    def test_exact_literal_in_a_stream_expression(self):
        (self.folder / "client.cpp").write_text(
            'void Thing::Perform() {\n    log(__FUNCTION__) << "/users/" /* "skip" */ << x << "/state";\n}\n')
        self.assertEqual(self.spec(trace="2,2:1,2:2").literals,
                         ("ns::Thing::Perform", "/users/", "/state"))
        self.assertEqual(self.spec(trace="2,2:2").method, "function")
        for trace in ("2:0", "2:3", "2:", "2:-1", "2:1:2"):
            with self.subTest(trace=trace), self.assertRaisesRegex(ValueError, "trace"):
                self.spec(trace=trace)

    def test_namespace_scoped_http_helper(self):
        (self.folder / "client.cpp").write_text(
            'void Headers() {\n    add(L"User-Agent:client\\r\\n");\n}\n')
        spec = self.spec("xbox::httpclient::Headers")
        self.assertEqual(spec.literals, ("User-Agent:client  ",))
        self.assertEqual(spec.method, "literal")
        self.assertEqual(spec.string_types, ("unicode",))
        with self.assertRaisesRegex(ValueError, "missing definition"):
            self.spec("xbox::httpclient::Thing::Headers")

    def test_wrong_literal_width_is_rejected_after_owner_resolution(self):
        (self.folder / "client.cpp").write_text('void Thing::Perform() {\n    log(L"Failure");\n}\n')
        spec = self.spec()
        refs = {"Failure": [traces.Reference("A", "X", "1", "RDX")]}
        with self.assertRaisesRegex(ValueError, "expected unicode"):
            traces.identify(refs, [spec])
        refs["Failure"].append(traces.Reference("B", "Y", "2", "RDX", "unicode"))
        with self.assertRaisesRegex(ValueError, "ambiguous"):
            traces.identify(refs, [spec])
        refs["Failure"].pop(0)
        self.assertEqual(traces.identify(refs, [spec]), {"B": spec})

    def test_multiline_trace_macro_is_reported_as_a_message(self):
        (self.folder / "client.cpp").write_text(
            'void Thing::Perform() {\n    HC_TRACE_INFORMATION(CLIENT,\n        "Failed");\n}\n')
        self.assertEqual(self.spec(trace="3").method, "message")

    def test_only_the_literal_key_is_a_member_name(self):
        (self.folder / "client.cpp").write_text(
            'void Thing::Perform() {\n    root.AddMember("state", val.AddMember("id", "text"));\n'
            '    log("ignore"); // root.AddMember("ignore", value);\n    root.HasMember("name");\n}\n')
        self.assertEqual(self.spec(trace="2,2:2,2:3,3,4").json_keys, (0, 1, 4))

    def test_source_drift(self):
        with self.assertRaisesRegex(ValueError, "missing definition"):
            self.spec("ns::Thing::Stop")
        with self.assertRaisesRegex(ValueError, "trace literal"):
            self.spec(trace="3")

    def test_trace_cannot_come_from_the_next_function_or_a_comment(self):
        with self.assertRaisesRegex(ValueError, "inside ns::Thing::Perform"):
            self.spec(trace="2,5")
        (self.folder / "client.cpp").write_text(
            'void Thing::Perform() {\n    // log(__FUNCTION__);\n    /* log("Comment"); */\n}\n')
        for line in ("2", "3"):
            with self.subTest(line=line), self.assertRaisesRegex(ValueError, "trace literal"):
                self.spec(trace=line)

    def test_declaration_without_body_cannot_claim_following_trace(self):
        (self.folder / "client.cpp").write_text(
            'void Thing::Perform();\nvoid Other() {\n    log("Different");\n}\n')
        with self.assertRaisesRegex(ValueError, "trace literal"):
            self.spec(trace="3")

    def test_constructor_initializers_nested_blocks_and_quoted_braces(self):
        (self.folder / "client.cpp").write_text(
            'Thing::Thing(int x)\n    : m_value{ x },\n    m_next{ nullptr }\n{\n'
            '    if (x) { /* } */\n        log("}");\n    }\n    log(__FUNCTION__);\n}\n')
        self.assertEqual(self.spec("ns::Thing::Thing", trace="6,8").literals, ("}", "ns::Thing::Thing"))

    def test_constructor_initializer_colon_on_signature_line(self):
        (self.folder / "client.cpp").write_text(
            'Thing::Thing() noexcept :\n    m_name{ "init" },\n    m_count(0)\n{\n    log("body");\n}\n')
        self.assertEqual(self.spec("ns::Thing::Thing", trace="5").literals, ("body",))
        with self.assertRaisesRegex(ValueError, "trace literal"):
            self.spec("ns::Thing::Thing", trace="2")

    def test_mixed_owners_are_rejected(self):
        a, b = self.spec(), self.spec("Failure", 4, "5")
        refs = {a.name: [traces.Reference("F", "A", "X", "RCX")],
                b.literals[0]: [traces.Reference("F", "B", "Y", "RDX")]}
        with self.assertRaisesRegex(ValueError, "competing traces"):
            traces.identify(refs, [a, b])
        with self.assertRaisesRegex(ValueError, "missing or ambiguous"):
            traces.identify({}, [a])

    def test_extent_preserves_existing_names_and_is_idempotent(self):
        a = self.spec()
        rows = ["header", "mp\tA\tclient.cpp\titem\t\t\t\tyes",
                "mp\tB\tother\tcontent\tOther\tFile\t0.99\tyes"]
        found = {("mp", "A"): a}
        merged = traces.overlay(rows, found)
        self.assertEqual(merged[2], rows[2])
        self.assertEqual(traces.overlay(merged, found), merged)
        with self.assertRaisesRegex(ValueError, "stale"):
            traces.overlay(merged, {})
        with self.assertRaisesRegex(ValueError, "conflicts"):
            traces.overlay(rows, {("mp", "B"): a})


class KeyStoreTests(unittest.TestCase):
    def test_scanned_key_requires_a_complete_terminator_loop(self):
        body = {107: "488BCE", 110: "0F1F00", 113: "48FFC1", 116: "803900", 119: "75F8"}
        body = {site: bytes.fromhex(raw) for site, raw in body.items()}
        spec = traces.Anchor("lib/api.cpp", 1, "Read", (2, 3), ("id", "extra"), "literal", json_keys=(0,))
        refs = {"id": [traces.Reference("A", "64", "1", "RSI")],
                "extra": [traces.Reference("A", "84", "2", "RDX")]}
        evidence = traces.load_evidence({"A": body}, {"A": spec}, refs)
        self.assertEqual(evidence["Read", 0, "RSI/length"], 1)
        body[119] = bytes.fromhex("75F9")
        with self.assertRaisesRegex(ValueError, "length scan"):
            traces.load_evidence({"A": body}, {"A": spec}, refs)

    def test_pointer_and_size_at_adjacent_rbp_offsets(self):
        for raw, size in (("488945DF", "C745E706000000"), ("488985D0000000", "C785D800000006000000")):
            body = {107: bytes.fromhex(raw), 107 + len(raw) // 2: bytes.fromhex(size)}
            self.assertEqual(traces.key_store(body, 100, "params"), "RBP")
            with self.assertRaisesRegex(ValueError, "length stores"):
                traces.key_store(body, 100, "short")
        for bad in ("48894DDF", "488945E0", "488945DF00"):
            with self.subTest(bad=bad), self.assertRaisesRegex(ValueError, "length stores"):
                traces.key_store({107: bytes.fromhex(bad), 111: bytes.fromhex("C745E706000000")}, 100, "params")

    def test_packed_pointer_requires_contiguous_mask_store_and_length(self):
        body = {82: "488B4C2468", 87: "48B8000000000000FFFF", 97: "4823C8",
                107: "480BC8", 110: "48894C2468", 115: "C744246009000000"}
        body = {site: bytes.fromhex(raw) for site, raw in body.items()}
        self.assertEqual(traces.key_store(body, 100, "timestamp"), "RSP")
        for site in body:
            broken = dict(body)
            broken[site] = broken[site][:-1] + b"\x0b"
            with self.subTest(site=site), self.assertRaisesRegex(ValueError, "length stores"):
                traces.key_store(broken, 100, "timestamp")

    def test_stored_key_is_supplementary_and_never_replaces_a_trace(self):
        from dataclasses import replace

        ref = traces.Reference("A", "140001000", "B", "RAX")
        spec = traces.Anchor("lib/api.cpp", 1, "Send", (2,), ("params",), "literal", json_keys=(0,))
        with self.assertRaisesRegex(ValueError, "no argument-register"):
            traces.load_evidence(None, {"A": spec}, {"params": [ref]})
        for invalid in (replace(spec, method="message"), replace(spec, json_keys=())):
            with self.assertRaisesRegex(ValueError, "outside Win64"):
                traces.load_evidence(None, {"A": invalid}, {"params": [ref]})


class CallTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)
        self.source = self.folder / "client.cpp"
        self.source.write_text(
            'void A::Send() {\n    log("start");\n    CHECK(self->Next());\n'
            '    if (busy) Next();\n    // Next();\n    log("Next()");\n}\n'
            'void A::Next() {\n    log("progress");\n    Next();\n}\n')
        self.graph = [dict(caller="A", callee="B", site=s, kind="call") for s in ("1", "2")]
        self.direct = {("A", "1"): "B", ("A", "2"): "B"}

    def functions(self, calls="3,4"):
        sender = dict(source="client.cpp", name="A::Send", definition=1, trace="2", calls=calls)
        callee = dict(source="client.cpp", name="A::Next", definition=8, trace="9")
        return {"A": traces.anchor(sender, self.folder), "B": traces.anchor(callee, self.folder)}

    def test_one_row_per_pair_and_order_independent_sites(self):
        result = list(traces.call_evidence(self.functions(), reversed(self.graph), self.direct))
        self.assertEqual(result, [("A", "B", [3, 4], ["1", "2"])])

    def test_comment_literal_or_later_function_cannot_supply_call(self):
        for calls in ("5", "6", "10"):
            with self.subTest(calls=calls), self.assertRaisesRegex(ValueError, "callee"):
                list(traces.call_evidence(self.functions(calls), self.graph, self.direct))
        with self.assertRaisesRegex(ValueError, "duplicate call"):
            self.functions("3,3")
        for calls in ("", None, "3,", "0"):
            with self.subTest(calls=calls), self.assertRaisesRegex(ValueError, "invalid call"):
                self.functions(calls)

    def test_source_call_must_have_one_reviewed_target_in_same_file(self):
        from dataclasses import replace

        fns = self.functions()
        fns["C"] = replace(fns["B"], name="Another::Next")
        with self.assertRaisesRegex(ValueError, "callee"):
            list(traces.call_evidence(fns, self.graph, self.direct))
        del fns["C"]
        fns["B"] = replace(fns["B"], source="other.cpp")
        with self.assertRaisesRegex(ValueError, "callee"):
            list(traces.call_evidence(fns, self.graph, self.direct))

    def test_call_graph_and_listing_must_independently_support_the_calls(self):
        first, second = self.graph
        for graph in ([first], [first, first], [first, dict(second, kind="tailcall")]):
            with self.subTest(graph=graph), self.assertRaisesRegex(ValueError, "distinct direct calls"):
                list(traces.call_evidence(self.functions(), graph, self.direct))
        with self.assertRaisesRegex(ValueError, "omitted direct calls"):
            list(traces.call_evidence(self.functions("3"), [first], self.direct))
        self.direct["A", "1"] = "C"
        with self.assertRaisesRegex(ValueError, "no matching direct call"):
            list(traces.call_evidence(self.functions(), self.graph, self.direct))

    def test_shared_trace_needs_a_unique_direct_target_inside_the_library(self):
        from dataclasses import replace

        caller, child = self.functions().values()
        sender = replace(caller, source="lib/send.cpp")
        child = replace(child, source="lib/callback.cpp", method="callee")
        refs = {"progress": [traces.Reference(va, "site", "str", "R8") for va in "BC"]}
        fns = {"A": sender}
        traces.identify_callees([sender, child], refs, fns, self.direct)
        self.assertEqual(fns["B"], child)
        self.assertEqual(list(traces.call_evidence(fns, self.graph, self.direct)), [("A", "B", [3, 4], ["1", "2"])])
        with self.assertRaisesRegex(ValueError, "ambiguous"):
            traces.identify_callees([sender, child], refs, {"A": sender}, {**self.direct, ("A", "3"): "C"})
        existing = replace(sender, name="AlreadyKnown", calls=())
        with self.assertRaisesRegex(ValueError, "conflicting"):
            traces.identify_callees([sender, child], refs, {"A": sender, "B": existing}, self.direct)
        with self.assertRaisesRegex(ValueError, "callee"):
            traces.identify_callees([sender, replace(child, source="other/file.cpp")], refs, {"A": sender}, self.direct)

    def test_callee_cannot_be_supported_by_another_inference(self):
        from dataclasses import replace

        caller, child = self.functions().values()
        with self.assertRaisesRegex(ValueError, "independently identified"):
            traces.identify_callees([caller, replace(child, method="callee")], {}, {}, self.direct)


class AsyncTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        (self.root / "external/lib").mkdir(parents=True)
        (self.root / "records").mkdir()
        self.source = self.root / "external/lib/work.cpp"
        self.source.write_text(
            'HRESULT Client::Send() {\n    return XAsyncBegin(async, this, SendMessage, "SendMessage", Client::OnSend);\n}\n'
            'HRESULT CALLBACK Client::OnSend() { return SendMessage(); }\n')
        (self.root / "external/lib/api.cpp").write_text("STDAPI SendMessage() { return S_OK; }\n")
        (self.root / "records/library_traces.tsv").write_text(
            "source\tdefinition\tname\ttrace\tcalls\n"
            "lib/work.cpp\t1\tClient::Send\t2\t-\n"
            "lib/work.cpp\t4\tClient::OnSend\tprovider:2\t-\n"
            "lib/api.cpp\t1\tSendMessage\tidentity:2\t-\n")
        for build in traces.BUILDS:
            folder = self.root / "analysis" / build
            (folder / "ghidra").mkdir(parents=True)
            (folder / "disasm").mkdir()
            (folder / "functions.tsv").write_text(
                "va\tsize\tinstructions\n140001000\t37\t7\n140002000\t5\t1\n140003000\t1\t1\n140005000\t1\t1\n")
            (folder / "ghidra/strings.tsv").write_text("va\tvalue\n140004000\tSendMessage\n")
            self.graph = folder / "ghidra/callgraph.tsv"
            self.graph.write_text("caller\tcallee\tkind\tsite\n140001000\t140005000\tcall\t140001020\n"
                                  "140002000\t140003000\tcall\t140002000\n")
            self.asm = folder / "disasm/lib.asm"
            self.asm.write_text(
                "; 140001000  caller\n"
                "  140001000  488D05F90F0000       LEA RAX,[0x140002000]\n"
                "  140001007  4889442420           MOV qword ptr [RSP + 0x20],RAX\n"
                "  14000100C  4C8D0DED2F0000       LEA R9,[0x140004000]\n"
                "  140001013  4C8D05E61F0000       LEA R8,[0x140003000]\n"
                "  14000101A  488BD3               MOV RDX,RBX\n"
                "  14000101D  488BCF               MOV RCX,RDI\n"
                "  140001020  E8DB3F0000           CALL 0x140005000\n"
                "; 140002000  callback\n  140002000  E8FB0F0000           CALL 0x140003000\n"
                "; 140003000  identity\n  140003000  C3                   RET\n"
                "; 140005000  begin\n  140005000  C3                   RET\n")

    def test_name_owner_and_two_function_pointers_are_distinct(self):
        import io

        report = io.StringIO()
        found = traces.scan(self.root, report)
        self.assertEqual(len(found), 6)
        for build in traces.BUILDS:
            self.assertEqual(found[build, "140001000"].name, "Client::Send")
            self.assertEqual(found[build, "140002000"].name, "Client::OnSend")
            self.assertEqual(found[build, "140003000"].name, "SendMessage")
        self.assertIn("140001000\tlib/work.cpp\t140001013\t140001020", report.getvalue())
        self.assertIn("140001000\tlib/work.cpp\t140001000\t140001020", report.getvalue())

    def test_xasync_source_arguments_must_match_the_definitions(self):
        original = self.source.read_text()
        for old, new in (("this, SendMessage", "this, Other"), ("Client::OnSend);", "Other::OnSend);"),
                         ("XAsyncBegin", "AnotherCall"), ("OnSend() { return SendMessage(); }", "OnSend();")):
            self.source.write_text(original.replace(old, new))
            with self.subTest(old=old), self.assertRaises(ValueError):
                traces.scan(self.root)

    def test_reject_a_clobber_bad_slot_wrong_pointer_or_missing_edge(self):
        original = self.asm.read_text()
        for old, new in (("488BD3", "4C8BD3"), ("4889442420", "4889442428"),
                         ("F90F0000", "FA0F0000"), ("140003000]", "140003001]"),
                         ("E8DB3F", "E8DA3F"), ("14000101D", "14000101E")):
            self.asm.write_text(original.replace(old, new))
            with self.subTest(old=old), self.assertRaises(ValueError):
                traces.scan(self.root)
        self.asm.write_text(original)
        self.graph.write_text(self.graph.read_text().replace("140001020", "140001021"))
        with self.assertRaisesRegex(ValueError, "missing XAsyncBegin edge"):
            traces.scan(self.root)

    def test_unnamed_operation_requires_the_caller_api_and_shared_async_target(self):
        (self.root / "external/lib/api.cpp").write_text(
            "STDAPI SendMessage() {\n    return queue->Run();\n}\n")
        (self.root / "external/lib/queue.cpp").write_text(
            "HRESULT Queue::Run() {\n"
            "    RETURN_IF_FAILED(XAsyncBegin(async, ctx.get(), (void*)SendMessage, nullptr, Task));\n"
            "}\nHRESULT CALLBACK Queue::Task() { return S_OK; }\n")
        table = self.root / "records/library_traces.tsv"
        table.write_text(table.read_text().replace("identity:2\t-", "identity:2\t2")
                         + "lib/queue.cpp\t1\tQueue::Run\tforward:2\t-\n"
                           "lib/queue.cpp\t4\tQueue::Task\tprovider:2\t-\n")
        for build in traces.BUILDS:
            folder = self.root / "analysis" / build
            inventory = folder / "functions.tsv"
            inventory.write_text(inventory.read_text().replace("140003000\t1", "140003000\t5")
                                 + "140006000\t27\t5\n140007000\t1\t1\n")
            asm = folder / "disasm/lib.asm"
            asm.write_text(asm.read_text().replace("140003000  C3                   RET",
                                                   "140003000  E8FB2F0000           CALL 0x140006000")
                           + "; 140006000  queue\n"
                             "  140006000  488D05F90F0000       LEA RAX,[0x140007000]\n"
                             "  140006007  4889442420           MOV qword ptr [RSP + 0x20],RAX\n"
                             "  14000600C  4533C9               XOR R9D,R9D\n"
                             "  14000600F  4C8D05EACFFFFF       LEA R8,[0x140003000]\n"
                             "  140006016  E8E5EFFFFF           CALL 0x140005000\n"
                             "; 140007000  task\n  140007000  C3                   RET\n")
            graph = folder / "ghidra/callgraph.tsv"
            graph.write_text(graph.read_text() + "140003000\t140006000\tcall\t140003000\n"
                             "140006000\t140005000\tcall\t140006016\n")
        matches = traces.scan(self.root)
        self.assertEqual(matches[build, "140006000"].name, "Queue::Run")
        self.assertEqual(matches[build, "140007000"].name, "Queue::Task")
        original = asm.read_text()
        for old, new in (("4533C9", "4533C0"), ("E8FB2F", "E8FA2F"), ("EACFFF", "E9CFFF"),
                         ("E8E5EFFFFF           CALL 0x140005000", "E8E5DFFFFF           CALL 0x140004000")):
            asm.write_text(original.replace(old, new))
            with self.subTest(old=old), self.assertRaises(ValueError):
                traces.scan(self.root)


class CrossBuildTests(unittest.TestCase):
    def test_repeated_calls_or_loads_cannot_disappear_from_one_build(self):
        from unittest.mock import patch

        spec = traces.Anchor("lib/file.cpp", 1, "Use", (2,), ("Use",), "log")
        ref = traces.Reference("140001000", "140001000", "140002000", "RCX")
        edge = "140001000\t140001000\tcall\n"
        with tempfile.TemporaryDirectory() as tmp, patch.object(traces, "anchors", return_value=[spec]):
            root = Path(tmp)
            for build in traces.BUILDS:
                directory = root / "analysis" / build
                (directory / "ghidra").mkdir(parents=True)
                functions = directory / "functions.tsv"
                functions.write_text("va\tsize\tinstructions\n140001000\t42\t10\n")
                calls = directory / "ghidra/callgraph.tsv"
                calls.write_text("caller\tcallee\tkind\n" + edge * 2)
            with patch.object(traces, "references", return_value={"Use": [ref]}):
                self.assertEqual(len(traces.scan(root)), 2)
                original = calls.read_text()
                calls.write_text("caller\tcallee\tkind\n" + edge)
                with self.assertRaisesRegex(ValueError, "edges"):
                    traces.scan(root)
                calls.write_text(original)
                functions.write_text("va\tsize\tinstructions\n140001000\t45\t10\n")
                with self.assertRaisesRegex(ValueError, "sizes"):
                    traces.scan(root)
                functions.write_text("va\tsize\tinstructions\n140001000\t42\t10\n")
            with patch.object(traces, "references", side_effect=[{"Use": [ref, ref]}, {"Use": [ref]}]):
                with self.assertRaisesRegex(ValueError, "arguments"):
                    traces.scan(root)
