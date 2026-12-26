"""P0096, P0097, P0098 (B0180): CPU skinning's bone matrices with SSE give the original's bits.

The matrix product takes 12 multiplications instead of 36, and leaves alone the registers its callers go on using; the
two skinning functions take less than half of the original's. (Multiplications, not instructions: this test runs the SSE fallback.
The native suite checks the AVX2 path separately.)"""
import random

from unicorn import UC_HOOK_CODE
from unicorn.x86_const import UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_R10, UC_X86_REG_R11

from test_model_skin import GPU_SKIN, SKIN_CMD, SYMBOL, matrix, skin_command, skin_for_gpu  # tests/differential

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


def _skin(env, address, case, ret):
    """What one model's skinning hands on, what it returns, and how many multiplications it took."""
    count, mu = [0], env.machine.mu

    def step(mu, at, size, _):
        code = bytes(mu.mem_read(at, min(size, 4)))
        code = code.replace(b"\x44", b"").replace(b"\x41", b"").replace(b"\x45", b"")
        count[0] += code.startswith((MULPS, MULSS))
    fakes = {a: fn for s, fn in case["fakes"].items() for a in (env.table.get(s), env.dll.exports.get(s)) if a}
    def setup(w):
        case["setup"](w)
        # Unicorn doesn't execute the AVX2 kernel. Start with the feature
        # cache populated, so any subsequent global write remains a failure.
        w.u32(env.data("iw6Avx2State"), -1)

    hook = mu.hook_add(UC_HOOK_CODE, step)
    try:
        value, _, written, calls = env.machine.call(address, case["args"], ret, setup, fakes)
    finally:
        mu.hook_del(hook)
    assert not written and not isinstance(value, str), (value, written)
    return (calls, value), count[0]


def _compare(env, symbol, make, ret, cases, seed):
    r = random.Random(seed)
    totals, handed_on = [0, 0], 0
    for _ in range(cases):
        case = make(r)
        want, slow = _skin(env, env.table[symbol], case, ret)
        got, fast = _skin(env, env.va(symbol), case, ret)
        assert got == want
        handed_on += len(want[0])
        totals[0], totals[1] = totals[0] + slow, totals[1] + fast
    assert handed_on > cases / 2 and totals[1] * 2 < totals[0], (handed_on, totals)


def test_skinning_on_the_processor(env):
    _compare(env, SKIN_CMD, skin_command, "void", 60, 5)


def test_skinning_for_the_gpu(env):
    _compare(env, GPU_SKIN, skin_for_gpu, "char", 60, 6)
