"""P0096, P0097 (B0180): CPU skinning's bone matrices with SSE give the original's bits.

The matrix product takes 12 multiplications instead of 36, and leaves alone the registers its callers go on using; the
whole command takes less than half of the original's. (Multiplications, not instructions: the tests' build is not
optimised.)"""
import random

from unicorn import UC_HOOK_CODE
from unicorn.x86_const import UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_R10, UC_X86_REG_R11

from test_model_skin import SKIN_CMD, SYMBOL, matrix, skin_command  # tests/differential

OTHERS = [UC_X86_REG_R9, UC_X86_REG_R10, UC_X86_REG_R11]
KEPT = [UC_X86_REG_R8] + OTHERS
MULPS, MULSS = b"\x0f\x59", b"\xf3\x0f\x59"


def _product(env, address, matrices):
    """The three matrices after the call, how many multiplications it ran, and the registers at its first and last
    instruction."""
    seen, multiplied, mu = [], [], env.machine.mu

    def step(mu, at, size, _):
        if not seen:
            for i, register in enumerate(OTHERS):
                mu.reg_write(register, 0x1111 * (i + 1))
        code = bytes(mu.mem_read(at, size))
        code = code[1:] if code[0] & 0xF0 == 0x40 else code[:1] + code[2:] if code[0] == 0xF3 and code[1] & 0xF0 == 0x40 else code
        multiplied.append(code.startswith((MULPS, MULSS)))
        seen.append([mu.reg_read(r) for r in KEPT])
    hook = mu.hook_add(UC_HOOK_CODE, step, begin=address, end=address + 0x1000)
    try:
        value, buffers, written, _ = env.machine.call(address, matrices, "void")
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
    assert before[1:] == [0x1111, 0x2222, 0x3333]
    assert before == after


def _command(env, address, case):
    """What the vertex loop gets for one model, and how many multiplications it took to get there."""
    count, mu = [0], env.machine.mu

    def step(mu, at, size, _):
        code = bytes(mu.mem_read(at, min(size, 4)))
        code = code.replace(b"\x44", b"").replace(b"\x41", b"").replace(b"\x45", b"")
        count[0] += code.startswith((MULPS, MULSS))
    fakes = {a: fn for s, fn in case["fakes"].items() for a in (env.table.get(s), env.dll.exports.get(s)) if a}
    hook = mu.hook_add(UC_HOOK_CODE, step)
    try:
        value, _, written, calls = env.machine.call(address, case["args"], "void", case["setup"], fakes)
    finally:
        mu.hook_del(hook)
    assert value is None and not written, value
    return calls, count[0]


def test_skinning_command_same_bits_with_half_the_multiplications(env):
    r = random.Random(5)
    totals, skinned = [0, 0], 0
    for _ in range(60):
        case = skin_command(r)
        want, slow = _command(env, env.table[SKIN_CMD], case)
        got, fast = _command(env, env.va(SKIN_CMD), case)
        assert got == want
        skinned += len(want)
        totals[0], totals[1] = totals[0] + slow, totals[1] + fast
    assert skinned > 50 and totals[1] * 2 < totals[0], (skinned, totals)
