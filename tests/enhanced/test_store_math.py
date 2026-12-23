"""enhanced/universal/com_math.cpp: functions src/ has from the PS4 server and the Store build computes otherwise must
give the Store's own results, bit for bit."""
import math
import random
import struct

VECTOYAW = "?vectoyaw@@YAMQEBM@Z"


def test_vectoyaw_is_the_stores(env):
    rng = random.Random(5)
    vectors = [(0.0, 0.0), (1.0, 0.0), (0.0, 1.0), (-1.0, 0.0), (0.0, -1.0), (-1.0, -0.0), (1e-30, -1e-30)]
    vectors += [(rng.uniform(-1, 1) * 10 ** rng.randint(-3, 4), rng.uniform(-1, 1) * 10 ** rng.randint(-3, 4))
                for _ in range(500)]
    ours, original = env.dll.exports[VECTOYAW], env.table[VECTOYAW]
    assert original == 0x1405341E0
    for v in vectors:
        data = struct.pack("<2f", *v)
        a, b = (env.machine.call(va, [data], "float")[0] for va in (ours, original))
        assert struct.pack("<f", a) == struct.pack("<f", b), (v, a, b)
        assert not math.isnan(a) and 0.0 <= a <= 360.0, (v, a)
