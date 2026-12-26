"""Exercise the differential harness with tiny x64 functions and no original images."""
import os
import struct
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from unicorn.x86_const import UC_X86_REG_RAX, UC_X86_REG_RIP

from differential.harness import HEAP, Machine, STACK, STACK_SIZE, STUBS, TEB, TLS_BLOCK


CODE = 0x700000


class TranslationCache(unittest.TestCase):
    def test_optional_cache_limit_is_applied_before_mapping_images(self):
        image = SimpleNamespace(base=CODE, size=0x1000, data=b"\xb8\x07\0\0\0\xc3", iat={}, tls=None)
        with patch.dict(os.environ, IW6_UNICORN_CACHE_MIB="8"):
            machine = Machine(image)
        self.assertEqual(machine.mu.ctl_get_tcg_buffer_size(), 8 << 20)
        self.assertEqual(machine.call(CODE, [])[0], 7)

    def test_invalid_cache_limit_reports_the_setting(self):
        for value in ("-1", "0", "1025", "small"):
            with self.subTest(value=value), patch.dict(os.environ, IW6_UNICORN_CACHE_MIB=value):
                with self.assertRaisesRegex(ValueError, "IW6_UNICORN_CACHE_MIB"):
                    Machine()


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

    def test_observe_reads_mixed_registers_and_stack_arguments(self):
        args = [("d", -0.0), 0x101, ("f", 1.0), b"one\0", -1, 1 << 40, 0x102, ("f", -0.0), ("d", 1.0), b"two\0"]
        result = self.machine.call(CODE, args, observe={CODE: "dbfsiqbfds"}, fakes={CODE: lambda mu: 0})
        self.assertEqual(result[3], [(CODE, 1 << 63, 1, 0x3F800000, b"one", 0xFFFFFFFF, 1 << 40, 2,
                                      1 << 31, 0x3FF0000000000000, b"two")])

    def test_observe_catches_a_change_to_only_the_fifth_argument(self):
        target = CODE + 48
        self.machine.poke(target, b"\xc3")
        # inc dword ptr [rsp + 40] / jmp target
        self.machine.poke(CODE + 32, b"\xff\x44\x24\x28\xeb\x0a")
        args = [1, 2, 3, 4, 5]
        observe = {target: "iiiii"}
        before = self.machine.call(target, args, observe=observe)
        after = self.machine.call(CODE + 32, args, observe=observe)
        self.assertEqual(before[:3], after[:3])
        self.assertEqual(before[3], [(target, 1, 2, 3, 4, 5)])
        self.assertEqual(after[3], [(target, 1, 2, 3, 4, 6)])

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

    def test_setup_and_callback_exceptions_still_undo_writes(self):
        data = CODE + 128

        def fail_setup(w):
            w.write(data, b"setup")
            raise ValueError("setup error")

        def fail_callback(mu):
            self.machine._emulated_write(TLS_BLOCK, b"callback")
            raise ValueError("callback error")

        with self.assertRaisesRegex(ValueError, "setup error"):
            self.machine.call(CODE, [], setup=fail_setup)
        self.assertEqual(self.machine.mu.mem_read(data, 5), bytes(5))
        with self.assertRaisesRegex(ValueError, "callback error"):
            self.machine.call(CODE, [], fakes={CODE: fail_callback}, setup=lambda w: w.write(data, b"setup"))
        self.assertEqual(self.machine.mu.mem_read(data, 5), bytes(5))
        self.assertEqual(self.machine.mu.mem_read(TLS_BLOCK, 8), bytes(8))

    def test_buffer_result_is_read_before_undoing_setup(self):
        _, buffers, _, _ = self.machine.call(CODE, [bytes(8), 123], setup=lambda w: w.u64(HEAP, 5))
        self.assertEqual(buffers, [(123).to_bytes(8, "little")])

    def test_tls_writes_are_compared_before_rollback(self):
        result = self.machine.call(CODE, [TLS_BLOCK, 123], setup=lambda w: w.u64(TLS_BLOCK, 42))
        self.assertEqual(result[2][TLS_BLOCK], bytes([123]))
        self.assertEqual(self.machine.call(CODE + 16, [TLS_BLOCK])[0], 0)


class ImportIsolation(unittest.TestCase):
    def setUp(self):
        imports = {CODE: "sample!Counter", CODE + 8: "sample!__intrinsic_setjmp", CODE + 16: "sample!longjmp"}
        self.machine = Machine(SimpleNamespace(base=CODE, size=0x1000, data=b"", iat=imports, tls=None))

    def test_longjmp_cannot_resume_an_earlier_call(self):
        entry = CODE + 0x100
        # Save a continuation, then jump back into it once. The two import calls
        # use RIP-relative addressing into the image's import table.
        self.machine.poke(entry, b"\x48\x83\xec\x28"  # sub rsp, 40
                          + b"\xff\x15" + struct.pack("<i", CODE + 8 - (entry + 10))  # call setjmp
                          + b"\x85\xc0\x75\x06"  # test eax, eax / jnz done
                          + b"\xff\x15" + struct.pack("<i", CODE + 16 - (entry + 20))  # call longjmp
                          + b"\x48\x83\xc4\x28\xc3")  # done: add rsp, 40 / ret
        self.assertEqual(self.machine.call(entry, [HEAP, 42])[0], 42)
        self.assertEqual(self.machine.call(entry, [HEAP, 0])[0], 1)
        stale = self.machine.call(STUBS + 32, [HEAP, 7])[0]
        self.assertTrue(isinstance(stale, str) and stale.startswith("fault: longjmp"), stale)

    def test_setup_override_does_not_replace_machine_default(self):
        self.machine.on_import("sample!Counter", lambda mu: mu.reg_write(UC_X86_REG_RAX, 17))

        def override(w):
            w.m.on_import("sample!Counter", lambda mu: mu.reg_write(UC_X86_REG_RAX, 99))

        self.assertEqual(self.machine.call(STUBS, [], setup=override)[0], 99)
        self.assertEqual(self.machine.call(STUBS, [])[0], 17)


if __name__ == "__main__":
    unittest.main()
