"""Exercise the differential harness with tiny x64 functions and no original images."""
import unittest

from unicorn.x86_const import UC_X86_REG_RIP

from differential.harness import Machine, STACK, STACK_SIZE, TEB, TLS_BLOCK


CODE = 0x700000


class CallIsolation(unittest.TestCase):
    def setUp(self):
        self.machine = Machine()
        self.machine.mu.mem_map(CODE, 0x1000)
        self.machine.poke(CODE, b"\x48\x89\x11\xc3")  # mov [rcx], rdx / ret
        self.machine.poke(CODE + 16, b"\x48\x8b\x01\xc3")  # mov rax, [rcx] / ret

    def test_thread_pointer_survives_success_and_instruction_limit(self):
        slot = TEB + 0x30  # NT_TIB.Self
        for limit in (10, 1):
            with self.subTest(limit=limit):
                result = self.machine.call(CODE, [slot, 123], limit=limit)
                if limit == 1:
                    self.assertIn("instruction limit", result[0])
                else:
                    self.assertEqual(result[0], 0)
                self.assertEqual(self.machine.call(CODE + 16, [slot])[0], TEB)

    def test_thread_pointer_survives_fault(self):
        self.machine.poke(CODE + 32, b"\x48\x89\x11\x8b\x00")  # mov [rcx], rdx / mov eax, [rax] (null)
        slot = TEB + 0x30
        result = self.machine.call(CODE + 32, [slot, 123])
        self.assertTrue(result[0].startswith("fault:"))
        self.assertEqual(self.machine.call(CODE + 16, [slot])[0], TEB)

    def test_fault_does_not_leave_string_instructions_running_backwards(self):
        self.machine.poke(CODE + 32, b"\xfd\x8b\x00")  # std / mov eax, [rax] (null)
        self.machine.poke(CODE + 48, b"\x9c\x58\xc3")  # pushfq / pop rax / ret
        result = self.machine.call(CODE + 32, [])
        self.assertTrue(result[0].startswith("fault:"))
        flags = self.machine.call(CODE + 48, [])[0]
        self.assertEqual(flags & (1 << 10), 0)  # direction flag

    def test_stack_starts_clear_before_each_setup(self):
        # One call writes a home slot. Its counterpart reads the same slot without initializing it.
        self.machine.poke(CODE + 32, b"\x48\x89\x4c\x24\x08\xc3")  # mov [rsp + 8], rcx / ret
        self.machine.poke(CODE + 48, b"\x48\x8b\x44\x24\x08\xc3")  # mov rax, [rsp + 8] / ret

        def seed(w):
            w.m.mu.mem_write(STACK + STACK_SIZE - 512, b"\x11" * 512)

        self.machine.call(CODE + 32, [123])
        self.assertEqual(self.machine.call(CODE + 48, [])[0], 0)
        self.assertEqual(self.machine.call(CODE + 48, [], setup=seed)[0], 0x11111111)
        self.assertEqual(self.machine.call(CODE + 48, [])[0], 0)

    def test_cpu_context_restores_the_thread_base(self):
        def change_thread(mu):
            mu.msr_write(0xC0000101, TLS_BLOCK)  # IA32_GS_BASE

        # mov rax, gs:[0x30] / ret
        self.machine.poke(CODE + 32, b"\x65\x48\x8b\x04\x25\x30\0\0\0\xc3")
        self.machine.call(CODE, [], fakes={CODE: change_thread})
        self.assertEqual(self.machine.call(CODE + 32, [], ret="int64")[0], TEB)

    def test_fake_can_transfer_control_to_an_observed_callback(self):
        def redirect(mu):
            mu.reg_write(UC_X86_REG_RIP, CODE + 16)

        slot = TEB + 0x30
        value, _, writes, calls = self.machine.call(CODE, [slot], fakes={CODE: redirect}, observe={CODE + 16: "q"})
        self.assertEqual(value, TEB)
        self.assertEqual(writes, {})
        self.assertEqual(calls, [(CODE + 16, slot)])

    def test_intentional_stop_does_not_mask_the_next_instruction_limit(self):
        def stop(mu):
            mu.emu_stop()
            return 7

        self.assertEqual(self.machine.call(CODE, [], fakes={CODE: stop})[0], 7)
        self.assertIn("instruction limit", self.machine.call(CODE + 16, [TLS_BLOCK], limit=1)[0])

    def test_hooks_can_be_removed_and_reinstalled(self):
        target = CODE + 16
        for value in (7, 11):
            result = self.machine.call(target, [TLS_BLOCK], fakes={target: lambda mu: value}, observe={target: "q"})
            self.assertEqual(result[0], value)
            self.assertEqual(result[3], [(target, TLS_BLOCK)])
            self.assertEqual(self.machine.call(target, [TLS_BLOCK]), (0, [], {}, []))
            self.assertNotIn(target, self.machine._hooked)

    def test_overlapping_setup_writes_restore_the_original_bytes(self):
        data = CODE + 128
        self.machine.poke(data, b"original")

        def setup(w):
            w.write(data, b"first!!!")
            w.write(data + 3, b"last")
            w.write(data + 1, b"in")

        value, _, writes, _ = self.machine.call(CODE + 16, [data], ret="int64", setup=setup)
        self.assertEqual(value.to_bytes(8, "little"), b"finlast!")
        self.assertEqual(writes, {})
        self.assertEqual(self.machine.mu.mem_read(data, 8), b"original")

    def test_tls_writes_are_compared_before_rollback(self):
        result = self.machine.call(CODE, [TLS_BLOCK, 123], setup=lambda w: w.u64(TLS_BLOCK, 42))
        self.assertEqual(result[2][TLS_BLOCK], bytes([123]))
        self.assertEqual(self.machine.call(CODE + 16, [TLS_BLOCK])[0], 0)


if __name__ == "__main__":
    unittest.main()
