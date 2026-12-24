"""P0090 (B0170, B0171): weapon delays take exactly as long as they should, at any length of the movement steps.

A player holds the trigger for seconds of game time. Every command runs Pmove (the enhanced one, or the Store build's own
for comparison); PmoveSingle is cut down to what matters here, a few instructions that take the step's time and run the
Store build's own PM_Weapon with everything under it, whose calls to PM_Weapon_WeaponTimeAdjust are led to the enhanced
function as the package does. The weapon is built in scratch memory and the shots are read from its ammunition. Only what
animates the player's body is faked.
"""
import random
import struct

from harness import SCRATCH
from syms import va

PS, PM, PML = SCRATCH + 0x90000, SCRATCH + 0x95000, SCRATCH + 0x96000
COMPLETE, WEAPDEF = SCRATCH + 0x97000, SCRATCH + 0x98000
PMOVE, SINGLE = "?Pmove@@YAXPEAUpmove_t@@@Z", "?PmoveSingle@@YAXPEAUpmove_t@@@Z"
TIMER = "?PM_Weapon_WeaponTimeAdjust@@YAHPEAUpmove_t@@PEAUpml_t@@W4PlayerHandIndex@@@Z"
PM_WEAPON = 0x14027DA70
ANIM_SCRIPT, CG_ANIM_ARRAYS, BUILD_ANIM_ARRAYS = 0x1402582F0, 0x1402F77A0, 0x14027CBE0
WEAPON = 5
START = 100000
FIRETYPE_AUTO, FIRETYPE_SINGLE, FIRETYPE_BURST3 = 0, 1, 3


def _single():
    """PmoveSingle: pml.msec = cmd.serverTime - ps->commandTime; ps->commandTime = cmd.serverTime; PM_Weapon(pm, &pml)."""
    return (bytes.fromhex("534883ec204889cb488b01448b41084589c1442b0844890048ba") + struct.pack("<Q", PML) + bytes.fromhex("44894a2848b8")
            + struct.pack("<Q", PM_WEAPON) + bytes.fromhex("ffd04883c4205bc3"))


class Player:
    def __init__(self, env, enhanced=True, handler=1, fire_time=63, fire_type=FIRETYPE_AUTO, cooldown=0.0,
                 rate=None, dual=False, clip=2000):
        self.env, self.enhanced, self.handler, self.rate = env, enhanced, handler, rate
        self.time, self.buttons = START, 0
        ps = bytearray(0x3328)
        struct.pack_into("<i", ps, 0, START)
        struct.pack_into("<i", ps, 0x44, 0x7FF)
        struct.pack_into("<i", ps, 0x70, 0x7FE)     # on the ground
        struct.pack_into("<i", ps, 0x1E8, 0x7FF)
        struct.pack_into("<I", ps, 0x2E4, WEAPON)
        struct.pack_into("<I", ps, 0x41C, WEAPON)
        struct.pack_into("<i", ps, 0x43C, int(dual))
        struct.pack_into("<I", ps, 0xE14, 4 if rate is not None else 0)
        struct.pack_into("<Qi", ps, 0x440, WEAPON, 5000)
        struct.pack_into("<Qii", ps, 0x530, WEAPON, clip, clip)
        self.ps = bytes(ps)
        complete, weapdef = bytearray(0x200), bytearray(0xB00)
        struct.pack_into("<ii", complete, 0xA4, fire_time, fire_time)
        struct.pack_into("<iiif", weapdef, 0x94, 1, 0, 0, 0.0)
        struct.pack_into("<if", weapdef, 0xA4, fire_type, cooldown)
        self.complete, self.weapdef = bytes(complete), bytes(weapdef)

    def setup(self, to, buttons):
        def run(w):
            mu = w.m.mu
            mu.mem_write(PS, self.ps)
            mu.mem_write(COMPLETE, self.complete)
            mu.mem_write(WEAPDEF, self.weapdef)
            for i in (0, WEAPON):
                w.u64(va("bg_weaponCompleteDefs") + 8 * i, COMPLETE if i else COMPLETE + 0x400)
                w.u64(va("bg_weaponDefs") + 8 * i, WEAPDEF if i else WEAPDEF + 0x1000)
            pm = bytearray(0x178)
            struct.pack_into("<QII", pm, 0, PS, to, buttons)
            struct.pack_into("<I", pm, 0x1C, WEAPON)
            struct.pack_into("<II", pm, 0x44, self.time, self.buttons)
            struct.pack_into("<I", pm, 0x58, WEAPON)
            pm[0x174] = self.handler
            mu.mem_write(PM, bytes(pm))
            d = w.alloc(bytes(0x60))
            w.write(d + 0x10, struct.pack("<f", self.rate or 0.75))
            for name in ("perk_weapReloadMultiplier", "perk_weapRateMultiplier"):
                w.u64(va(name), d)
            w.write(self.env.table[SINGLE], _single())
            if self.enhanced:  # as the package leads the exe's own calls to the enhanced function
                w.write(self.env.table[TIMER], b"\x48\xB8" + struct.pack("<Q", self.env.dll.exports[TIMER]) + b"\xFF\xE0")
            for at in (self.env.table[SINGLE], self.env.table[TIMER]):  # what an earlier call translated from other bytes
                mu.ctl_remove_cache(at, at + 0x40)
        return run

    def ammo(self):
        return struct.unpack_from("<2i", self.ps, 0x538)

    def command(self, msec, buttons=1):
        """Runs one command; returns the shots of the right and the left gun in it."""
        env, to, before = self.env, self.time + msec, self.ammo()
        fn = env.dll.exports[PMOVE] if self.enhanced else env.table[PMOVE]
        nothing = {a: lambda mu: 0 for a in (ANIM_SCRIPT, CG_ANIM_ARRAYS, BUILD_ANIM_ARRAYS)}
        value = env.machine.call(fn, [PM], "void", self.setup(to, buttons), nothing, {})[0]
        assert value is None, f"the command to {to} failed: {value}"
        self.ps = bytes(env.machine.mu.mem_read(PS, len(self.ps)))
        self.time, self.buttons = to, buttons
        assert struct.unpack_from("<i", self.ps)[0] == to
        return [a - b for a, b in zip(before, self.ammo())]

    def shots(self, steps, buttons=1, hand=0):
        times = []
        for msec in steps:
            n = self.command(msec, buttons)[hand]
            assert n in (0, 1), n
            if n:
                times.append(self.time)
        return times


def _steps(choices, total, seed=3):
    r, out = random.Random(seed), []
    while sum(out) < total:
        out.append(r.choice(choices))
    return out


def _on_time(times, delay, steps, what):
    """Every shot falls in the step its exact time falls in: no step's rounding adds up."""
    ends = [START]
    for n in steps:
        ends.append(ends[-1] + n)
    for n, got in enumerate(times):
        exact = times[0] + n * delay
        due = next(e for e in ends if e >= exact - 1.0)
        late = next((e for e in ends if e >= exact + 1.0), ends[-1])
        assert due <= got <= late, (what, n, got, exact, times)


def _gaps(times):
    return {b - a for a, b in zip(times, times[1:])}


def test_shots_come_on_time(env):
    for delay, choices in ((63, (5,)), (71, (5,)), (63, (1, 2, 3)), (63, (16, 17)), (63, (50,)), (64, (5, 40)), (120, (7,))):
        for handler in (0, 1):
            steps = _steps(choices, 1300)
            times = Player(env, handler=handler, fire_time=delay).shots(steps)
            assert len(times) >= 1300 // max(delay, max(choices)), (delay, choices, times)
            if delay >= max(choices):
                _on_time(times, delay, steps, (delay, choices))


def test_the_original_rounds_up(env):
    # what the patch is for: 65 ms for 63 in 5 ms steps
    times = Player(env, enhanced=False).shots([5] * 100)
    assert _gaps(times) == {65}, times
    times = Player(env, enhanced=False, fire_time=70, rate=0.75).shots([5] * 100)  # 52.5 is right
    assert _gaps(times) == {50}, times


def test_rate_of_fire_is_exact(env):
    delay = 70 * 0.75
    for choices in ((5,), (16, 17), (3, 8)):
        steps = _steps(choices, 1500)
        times = Player(env, fire_time=70, rate=0.75).shots(steps)
        assert len(times) >= 26, times
        _on_time(times, delay, steps, choices)


def test_second_gun(env):
    steps = [5] * 250
    p = Player(env, dual=True)
    right, left = [], []
    for msec in steps:
        r, l = p.command(msec, 0x80001)
        right += [p.time] * r
        left += [p.time] * l
    _on_time(right, 63, steps, "right")
    _on_time(left, 63, steps, "left")


def test_burst(env):
    # three shots 63 apart, then the cooldown: with the trigger pulled again as soon as it can be
    p, times = Player(env, fire_type=FIRETYPE_BURST3, cooldown=203.0), []
    for i in range(400):
        if p.command(5, 1 if i % 2 else 0)[0]:
            times.append(p.time)
    bursts = [times[i:i + 3] for i in range(0, len(times) - 2, 3)]
    assert len(bursts) >= 5, times
    for a, b, c in bursts:
        assert b - a in (60, 65) and 125 <= c - a <= 130, bursts
    q, old = Player(env, enhanced=False, fire_type=FIRETYPE_BURST3, cooldown=203.0), []
    for i in range(400):
        if q.command(5, 1 if i % 2 else 0)[0]:
            old.append(q.time)
    assert len(times) >= len(old), (len(times), len(old))


def test_a_trigger_wait_gives_nothing_away(env):
    # a semi-automatic gun waits for the trigger to be let go a millisecond at a time; that isn't a delay with time left
    p = Player(env, fire_type=FIRETYPE_SINGLE, fire_time=100)
    times, r = [], random.Random(9)
    for _ in range(1500):
        if p.command(5, r.choice([0, 1, 1]))[0]:
            times.append(p.time)
    assert len(times) > 40 and min(_gaps(times)) >= 100, sorted(_gaps(times))[:4]


def test_client_and_server_count_the_same(env):
    steps = _steps((5,), 700)
    a, b = Player(env, handler=0, rate=0.75, fire_time=70), Player(env, handler=1, rate=0.75, fire_time=70)
    for msec in steps:
        a.command(msec)
        b.command(msec)
        assert a.ps[0x2AC:0x2E4] == b.ps[0x2AC:0x2E4]
