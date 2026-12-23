"""P0096 (B0180): the matrix product of CPU skinning gives the original's bits with 12 multiplications instead of
36, and leaves alone the registers its callers go on using. (Multiplications, not instructions: the tests' build is not
optimised.)"""
import random

from unicorn import UC_HOOK_CODE
from unicorn.x86_const import UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_R10, UC_X86_REG_R11

from test_model_skin import SYMBOL, matrix  # tests/differential

OTHERS = [UC_X86_REG_R9, UC_X86_REG_R10, UC_X86_REG_R11]
KEPT = [UC_X86_REG_R8] + OTHERS
MULPS, MULSS = b"\x0f\x59", b"\xf3\x0f\x59"


def _product(env, address, matrices):
    """The three matrices after the call, how many multiplications it ran, and the registers at its first and last
    instruction."""
    seen, multiplied, mu = [], [], env.machine.mu

    def step(mu, at, size, _):
        code = bytes(mu.mem_read(at, size))
        code = code[1:] if code[0] & 0xF0 == 0x40 else code[:1] + code[2:] if code[0] == 0xF3 and code[1] & 0xF0 == 0x40 else code
        multiplied.append(code.startswith((MULPS, MULSS)))
        seen.append([mu.reg_read(r) for r in KEPT])
    hook = mu.hook_add(UC_HOOK_CODE, step, begin=address, end=address + 0x1000)

    def setup(w):
        for i, register in enumerate(OTHERS):
            mu.reg_write(register, 0x1111 * (i + 1))
    try:
        value, buffers, written, _ = env.machine.call(address, matrices, "void", setup)
    finally:
        mu.hook_del(hook)
    assert value is None and not written, value
    return buffers, sum(multiplied), seen[0], seen[-1]


def test_same_bits_with_a_third_of_the_multiplications(env):
    r = random.Random(3)
    for _ in range(300):
        matrices = [matrix(r) for _ in range(3)]
        want, slow, _, _ = _product(env, env.table[SYMBOL], matrices)
        got, fast, _, _ = _product(env, env.va(SYMBOL), matrices)
        assert got == want
        assert (slow, fast) == (36, 12)


def test_registers_the_callers_use_are_kept(env):
    r = random.Random(4)
    _, _, before, after = _product(env, env.va(SYMBOL), [matrix(r) for _ in range(3)])
    assert before[1:] == [0x1111, 0x2222, 0x3333], "the setup reached the call"
    assert before == after
