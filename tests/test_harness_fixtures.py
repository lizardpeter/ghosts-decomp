"""Compatibility checks for the existing callback and COM fixtures on synthetic images."""
import math
import struct
from types import SimpleNamespace
import unittest

from unicorn.x86_const import UC_X86_REG_RAX

from differential import com, run
from differential.harness import Machine, SCRATCH
from differential.win32_display import Callbacks


BASE = 0x700000


class FixtureCompatibility(unittest.TestCase):
    def setUp(self):
        names = ["example!Dispatch", "api-ms-win-crt-test!ceilf", "api-ms-win-crt-test!sqrt"]
        slots = {BASE + 128 + i * 8: name for i, name in enumerate(names)}
        image = SimpleNamespace(base=BASE, size=0x1000, iat=slots, tls=None,
                                data=b"\x48\x8b\x44\x24\x28\xc3")  # mov rax, [rsp + 40] / ret
        self.machine = Machine(image)
        self.stubs = {name: int.from_bytes(self.machine.mu.mem_read(slot, 8), "little")
                      for slot, name in slots.items()}

    def test_callback_generator_resumes_with_stack_arguments(self):
        def dispatch():
            first = yield BASE, [1, 2, 3, 4, 5]
            second = yield BASE, [5, 4, 3, 2, first + 1]
            return first + second

        def setup(w):
            callbacks = Callbacks(w.m)
            w.m.on_import("example!Dispatch", lambda mu: callbacks.run(mu, dispatch()))

        for _ in range(2):
            result = self.machine.call(self.stubs["example!Dispatch"], [], setup=setup, observe={BASE: "iiiii"})
            self.assertEqual(result[0], 11)
            self.assertEqual(result[3], [(BASE, 1, 2, 3, 4, 5), (BASE, 5, 4, 3, 2, 6)])

    def test_com_out_parameter_is_journaled_but_model_storage_remains_readable(self):
        kind = com.KINDS[0]
        result_slot = BASE + 256

        def create(call):
            call.out_object(3, "IUnknown")
            return 17

        def setup(w):
            model = com.ComModel({(kind, 0): "ifip"}, {(kind, 0): create})
            model.install(w.m)
            self.assertEqual(model.new(kind), com.OBJECTS)

        args = [com.OBJECTS, 1, ("f", -0.0), 3, result_slot]
        for _ in range(2):
            value, _, writes, observed = self.machine.call(com.STUBS, args, setup=setup)
            self.assertEqual(value, 17)
            self.assertEqual(observed, [("com", kind, 0, 1, 1, 1 << 31, 3, ("ptr",))])
            pointer = int.from_bytes(b"".join(writes[result_slot + i] for i in range(8)), "little")
            self.assertEqual(pointer, com.OBJECTS + com.OBJ_SIZE)
            self.assertEqual(self.machine.mu.mem_read(pointer + 8, 4), struct.pack("<I", 2))
            self.assertEqual(self.machine.mu.mem_read(result_slot, 8), bytes(8))

    def test_scratch_is_readable_until_the_next_call(self):
        def fill(mu):
            mu.mem_write(SCRATCH, b"out")
            mu.reg_write(UC_X86_REG_RAX, 1)

        stub = self.stubs["example!Dispatch"]
        self.machine.on_import("example!Dispatch", fill)
        self.assertEqual(self.machine.call(stub, [])[0], 1)
        self.assertEqual(self.machine.mu.mem_read(SCRATCH, 3), b"out")
        self.machine.call(BASE, [])
        self.assertEqual(self.machine.mu.mem_read(SCRATCH, 3), bytes(3))

    def test_crt_rounding_and_return_comparison_keep_signed_zero_and_nan_rules(self):
        ceil = self.stubs["api-ms-win-crt-test!ceilf"]
        sqrt = self.stubs["api-ms-win-crt-test!sqrt"]
        result = self.machine.call(ceil, [("f", -0.25)], ret="float")[0]
        self.assertTrue(run.same(result, -0.0))
        self.assertFalse(run.same(result, 0.0))
        result = self.machine.call(sqrt, [("d", -1.0)], ret="double")[0]
        self.assertTrue(run.same(result, math.nan))
        self.assertEqual(self.machine.call(sqrt, [("d", 2.25)], ret="double")[0], 1.5)
