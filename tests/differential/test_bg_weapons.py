"""Differential cases for the weapon timing (bgame/bg_weapons.cpp), the ammunition keys (bg_weapons_ammo.cpp) and the
weapon queries they use (bg_weapons_util.cpp), against the Store build.

The weapon tables are scratch memory: a weapon and its alternate, each with a WeaponCompleteDef (altWeapon, the scope,
underbarrel and other attachments), a WeaponDef or none, and attachments that override the fire type, the weapon type
and the perk flag. Everything the functions call runs for real on them; only the reload and the end of an off-hand
throw, which PM_Weapon_WeaponTimeAdjust starts, are faked and their arguments compared."""
import random
import struct

from harness import HEAP, _page
from syms import va

STORE = "iw6mp64_MSStore_ship"
COMPLETE = 0x510000  # two WeaponCompleteDefs, 0x1000 apart
WEAPDEF = 0x514000   # two WeaponDefs, 0x1000 apart
ATTACH = 0x520000    # 17 attachments, 0x200 apart
ATTPART = 0x524000   # their AttAmmoGeneral and AttGeneral, 0x40 apart
LISTS = 0x528000     # the three lists of attachments of each weapon
INDEX, ALT = 0x11, 0x22
SCOPES, UNDER, OTHERS = 7, 3, 7

RELOAD = "?PM_BeginWeaponReload@@YAXPEAUplayerState_s@@PEAUpmove_t@@PEAIW4PlayerHandIndex@@@Z"
OFFHAND_END = "?PM_Weapon_OffHandEnd@@YAXPEAUpmove_t@@PEAUplayerState_s@@@Z"


def tables(r, fire_types=(0, 1, 2, 3, 4, 5, 6), cooldown=(0.0, 100.0, 75.4, 75.5, -3.0)):
    """A setup that writes the tables, and the weapons to ask about."""
    writes = []
    for i in range(SCOPES + UNDER + OTHERS):
        att = bytearray(0x118)
        struct.pack_into("<II", att, 0x14, r.choice([0, 0, 0, 1, 2, 3]), r.choice([0, 0, 1, 6]))
        part = ATTPART + 0x40 * i
        struct.pack_into("<Q", att, 0x38, part if r.random() < 0.3 else 0)
        struct.pack_into("<Q", att, 0x58, part + 0x20 if r.random() < 0.3 else 0)
        struct.pack_into("<Q", att, 0x90, r.choice([0, 0, part]))
        struct.pack_into("<f", att, 0xFC, r.choice([0.0, 1.0, 0.5]))
        att[0x115] = r.choice([0, 0, 0, 1])
        writes.append((ATTACH + 0x200 * i, bytes(att)))
        writes.append((part, struct.pack("<IfII", 0, 1.0, 0, r.choice(fire_types)) + bytes(0x10) + bytes([0, r.choice([0, 1])]) + bytes(6)))
    lists = [ATTACH + 0x200 * i for i in range(SCOPES + UNDER + OTHERS)]
    writes.append((LISTS, struct.pack(f"<{len(lists)}Q", *lists)))
    alt_of = r.choice([0, 0, ALT, ALT | 0x4500, 0x300])
    for slot, index in enumerate((INDEX, ALT, 0)):
        complete = bytearray(0x100)
        struct.pack_into("<QQQ", complete, 0x20, LISTS, LISTS + 8 * SCOPES, LISTS + 8 * (SCOPES + UNDER))
        struct.pack_into("<I", complete, 0xC8, alt_of if index == INDEX else 0)
        d = bytearray(0xB00)
        struct.pack_into("<I", d, 0x94, r.choice([1, 1, 1, 2, 2, 3]))
        struct.pack_into("<If", d, 0xA4, r.choice(fire_types), r.choice(cooldown))
        struct.pack_into("<i", d, 0x3B0, r.choice([0, 0, 7, -2]))
        struct.pack_into("<i", d, 0x3C0, r.choice([0, 0, 9, -5]))
        for at in (0xA4F, 0xA5C, 0xA75, 0xA79, 0xA88):
            d[at] = r.choice([0, 1])
        writes.append((COMPLETE + slot * 0x1000, bytes(complete)))
        writes.append((WEAPDEF + slot * 0x1000, bytes(d)))
    no_def = r.random() < 0.05

    def setup(w):
        for at, data in writes:
            w.m.mu.mem_write(at, data)
        for slot, index in enumerate((INDEX, ALT, 0)):
            w.u64(va("bg_weaponCompleteDefs") + 8 * index, COMPLETE + slot * 0x1000)
            w.u64(va("bg_weaponDefs") + 8 * index, 0 if no_def and slot == 0 else WEAPDEF + slot * 0x1000)
    return setup, writes


def weapon(r):
    w = r.choice([INDEX, INDEX, INDEX, INDEX, ALT, 0])
    if r.random() < 0.6:
        w |= r.getrandbits(6) << 8 | r.randrange(SCOPES + 1) << 14 | r.randrange(UNDER + 1) << 17
        w |= r.choice([0, 1, 2, 5, 0x40, r.getrandbits(7)]) << 19
    return w


def query(r):
    setup, _ = tables(r)
    return {"args": [weapon(r), r.choice([0, 1])], "setup": setup}


def one_weapon(r):
    setup, _ = tables(r)
    return {"args": [weapon(r)], "setup": setup}


# The keys a weapon's ammunition can have, so that most lookups find a slot
def keys(r, w):
    out = [w, w | 1 << 32, 7, 9, (1 << 64) - 2, (1 << 64) - 5]
    out += [r.getrandbits(64) for _ in range(15 - len(out))]
    r.shuffle(out)
    return out


def player_state(r, w, states=tuple(range(38))):
    ps = bytearray(0x3328)
    struct.pack_into("<i", ps, 4, r.choice([0, 0, 1, 6, 7, 9]))
    for hand in range(2):
        struct.pack_into("<iiiiiII", ps, 0x2AC + 0x1C * hand,
                         r.choice([0, 0x800, 1, 0x801, 0x23, r.getrandbits(31)]),
                         r.choice([0, 1, 2, 4, 5, 6, 7, 8, 63, 100]),
                         r.choice([0, 0, 1, 4, 5, 6, 7, 40]),
                         r.choice([0, 0, 1, 5, 9, -4]),
                         r.choice(states), r.choice([0, 0, 1, r.getrandbits(32)]),
                         r.choice([0, 1, 2, 3, 4, 5, 0x80000001]))
    struct.pack_into("<I", ps, 0x410, r.choice([0, ALT]))
    struct.pack_into("<I", ps, 0x41C, w)
    struct.pack_into("<I", ps, 0x420, r.choice([0, 0, 0x4000, 0x100, 0x4100, 0x80000, 0x84000, r.getrandbits(32)]))
    struct.pack_into("<i", ps, 0x43C, r.choice([0, 0, 1]))
    for i, key in enumerate(keys(r, w)):
        struct.pack_into("<QiI", ps, 0x440 + 16 * i, key, r.choice([0, 30, 1]), r.getrandbits(32))
    for i, key in enumerate(keys(r, w)):
        struct.pack_into("<Qii", ps, 0x530 + 16 * i, key, r.choice([0, 1, 30]), r.choice([0, 1, 30]))
    struct.pack_into("<I", ps, 0xE14, r.choice([0, 2, 4, 6, r.getrandbits(32)]))
    return ps


def with_state(args):
    """args(r, w): the arguments after the player state."""
    def make(r):
        setup, _ = tables(r)
        w = weapon(r)
        return {"args": [bytes(player_state(r, w)), *args(r, w)], "setup": setup}
    return make


def time_adjust(r):
    setup, _ = tables(r)
    w = weapon(r)
    ps = player_state(r, w, (0, 1, 3, 6, 6, 6, 6, 7, 7, 8, 9, 10, 12, 13, 14, 15, 16, 17, 20, 22, 23, 25, 38, -1))
    pm = bytearray(0x178)
    buttons = r.choice([0, 1, 1, 0x80000, 0x80001, 0x40000001, 0x40080000, r.getrandbits(32)])
    struct.pack_into("<II", pm, 8, 5000, buttons)
    struct.pack_into("<I", pm, 0x1C, w if r.random() < 0.85 else ALT)
    pml = bytearray(0xA4)
    struct.pack_into("<i", pml, 0x28, r.choice([1, 2, 3, 4, 5, 5, 5, 7, 8, 16, 33, 50, 66, 0]))
    rates = [r.choice([0.5, 0.75, 0.75, 1.0, 0.0, -0.0, 0.33, float("nan")]) for _ in range(2)]
    struct.pack_into("<Q", pm, 0, HEAP + _page(len(pm) + 16) + _page(len(pml) + 16))  # the player state, the last argument

    def full(w_):
        setup(w_)
        for name, rate in zip(("perk_weapReloadMultiplier", "perk_weapRateMultiplier"), rates):
            d = w_.alloc(bytes(0x60))
            w_.write(d + 0x10, struct.pack("<f", rate))
            w_.u64(va(name), d)
    return {"args": [bytes(pm), bytes(pml), r.choice([0, 0, 1]), bytes(ps)], "setup": full}


def shot_limit(r, w):
    return [r.choice([w, w, weapon(r)]), r.choice([0, 1])]


R = random.Random(3271)
FUNCS = [
    ("?BG_GetWeaponFireType@@YA?AW4weapFireType_t@@TWeapon@@_N@Z", "int", query, 600),
    ("?BG_GetWeaponType@@YA?AW4weapType_t@@TWeapon@@_N@Z", "int", query, 600),
    ("?BG_GetBurstFireCooldown@@YAMTWeapon@@_N@Z", "float", query, 200),
    ("?BG_InheritsPerks@@YA_NTWeapon@@_N@Z", "char", query, 600),
    ("?BG_HasUnderbarrelAmmo@@YA_NTWeapon@@@Z", "char", one_weapon, 400),
    ("?BG_AltSharesAmmo@@YA_NTWeapon@@@Z", "char", one_weapon, 600),
    ("?BG_AmmoForWeapon@@YA_KTWeapon@@_N@Z", "int64", query, 600),
    ("?BG_ClipForWeapon@@YA_KTWeapon@@_N@Z", "int64", query, 600),
    ("?BG_WeaponIsClipOnly@@YAHTWeapon@@_N@Z", "int", query, 200),
    ("?BG_GetAmmoInClipForWeapon@@YAHPEBUplayerState_s@@TWeapon@@_NW4PlayerHandIndex@@@Z", "int",
     with_state(lambda r, w: [w, r.choice([0, 1]), r.choice([0, 1])]), 300),
    ("?BG_GetAmmoNotInClip@@YAHPEBUplayerState_s@@TWeapon@@_N@Z", "int", with_state(lambda r, w: [w, r.choice([0, 1])]), 300),
    ("?PM_WeaponClipEmpty@@YAHPEBUplayerState_s@@W4PlayerHandIndex@@@Z", "int", with_state(lambda r, w: [r.choice([0, 1])]), 300),
    ("?BG_ShotLimitReached@@YAHPEBUplayerState_s@@TWeapon@@W4PlayerHandIndex@@@Z", "int", with_state(shot_limit), 600),
    ("?BurstFirePending@@YA_NPEAUplayerState_s@@W4PlayerHandIndex@@@Z", "char", with_state(lambda r, w: [r.choice([0, 1])]), 1500),
    ("?PM_GetWeaponFireButton@@YAHPEBUplayerState_s@@TWeapon@@W4PlayerHandIndex@@H@Z", "int",
     with_state(lambda r, w: [w, r.choice([0, 1]), r.choice([0, 0, 0x40000000])]), 600),
    ("?PM_Weapon_FinishRechamber@@YAXPEAUplayerState_s@@W4PlayerHandIndex@@@Z", "void", with_state(lambda r, w: [r.choice([0, 1])]), 200),
    ("?PM_Weapon_WeaponTimeAdjust@@YAHPEAUpmove_t@@PEAUpml_t@@W4PlayerHandIndex@@@Z", "int", time_adjust, 6000),
]
CASES = [{"symbol": symbol, "build": STORE, "ret": ret, "inputs": [make(R) for _ in range(n)],
          "fakes": {RELOAD: lambda mu: 0, OFFHAND_END: lambda mu: 0}, "observe": {RELOAD: "qqqi", OFFHAND_END: "qq"}}
         for symbol, ret, make, n in FUNCS]
