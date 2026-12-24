"""P0066 (B0130, B0131): RSA and elliptic curve keys run on libtomcrypt 1.18.2 and libtommath 1.3.0.

The exe's own callers run around both versions: DBX_AuthLoad_ValidateSignature_Try (140348C60), DemonWare's bdRSAKey
(1407DE9D0, 1407DE5D0, 1407DE5C0) and bdECCKey (1407E02A0, 1407E0180, 1407E0150). For the enhanced run the exe's seven
functions jump to the DLL's, as in the package. The keys, signatures and the checking of what comes out are the test's
own arithmetic (Python's integers and hashlib).
- signatures: every good one is accepted by both, every changed signature, hash, key or parameter is refused, and the
  enhanced never accepts what the original refuses;
- keys: every damaged one is refused or read as the original reads it, and freeing one that was refused is safe;
- encryption: Python's private key opens what bdRSAKey wrote, whose random bytes are the system's;
- a P-224 key is the right one and its public half is written as the original writes it;
- memory: every block freed once, nothing written past a block, a key's structure or an output.
$IW6_FASTFILES (a folder of real .ff files, never committed) adds the game's own signatures and key.
"""
import functools
import hashlib
import os
import random
import struct
from pathlib import Path

from unicorn.x86_const import (UC_X86_REG_R8, UC_X86_REG_RAX, UC_X86_REG_RCX, UC_X86_REG_RDX)
import x64_driver

LIBRARY = ("rsa_import", "rsa_verify_hash_ex", "rsa_encrypt_key_ex", "rsa_free", "ecc_make_key", "ecc_export", "ecc_free")
VALIDATE, PUBLIC_KEY, SHA1_DESC = 0x140348C60, 0x140992AA0, 0x1408CB6E0
RSA_CLASS = (0x1407DE9D0, 0x1407DE5D0, 0x1407DE5C0)  # bdRSAKey::importKey, encrypt, the destructor
ECC_CLASS = (0x1407E02A0, 0x1407E0180, 0x1407E0150)  # bdECCKey::init, exportKey, the destructor
LOGS = (0x14076E0A0, 0x14018D4D0)
RANDOM_OBJECT = 0x140195280  # where bdSingleton<bdRandom>'s pointer is; the test hands out one of its own
AREA, AREA_SIZE = 0x60000000, 0x2000000  # not cleared or rolled back between calls
CODE, JOB, DATA, MEMORY = AREA, AREA + 0x2000, AREA + 0x10000, AREA + 0x200000
LIMIT = 2_000_000_000

DRIVER = r"""
typedef unsigned char u8; typedef unsigned int u32; typedef unsigned long long u64;
typedef struct { u8 *key, *signature, *hash; u32 keySize, signatureSize, hashSize, padding, hashIndex, saltSize;
                 int imported, checked, valid, unharmed; } Check;
typedef struct { int (*import)(u8 *, u32, void *);
                 int (*verify)(u8 *, u32, u8 *, u32, int, int, u32, int *, void *); void (*free)(void *);
                 Check *check; u32 count; } Checks;
int CheckAll(Checks *j) {
    for (u32 i = 0; i < j->count; i++) {
        Check *c = &j->check[i];
        struct { u8 key[0x48]; u8 after[16]; } room;  /* the library's structure; the callers have 0x48 and 0x50 */
        for (u32 k = 0; k < sizeof room; k++) ((volatile u8 *)&room)[k] = 0x5A;
        c->valid = 77; c->checked = -1;
        c->imported = j->import(c->key, c->keySize, &room);
        if (!c->imported) {
            c->checked = j->verify(c->signature, c->signatureSize, c->hash, c->hashSize, c->padding, c->hashIndex,
                                   c->saltSize, &c->valid, &room);
            j->free(&room);
        }
        c->unharmed = 1; for (int k = 0; k < 16; k++) if (room.after[k] != 0x5A) c->unharmed = 0;
    }
    return 0;
}
typedef struct { u8 (*import)(void *, u8 *, u32); u8 (*encrypt)(void *, u8 *, u32 *, u8 *, u32 *); void (*destroy)(void *);
                 u8 *key, *in, *out; u32 keySize, inSize, outSize; int imported, encrypted, unharmed, again; } Rsa;
int RsaClass(Rsa *j) {
    struct { int state, pad; u8 key[0x48]; u8 after[16]; } room;
    for (u32 k = 0; k < sizeof room; k++) ((volatile u8 *)&room)[k] = 0x5A;
    room.state = 0;
    j->imported = j->import(&room, j->key, j->keySize);
    if (j->imported || j->again) j->encrypted = j->encrypt(&room, j->in, &j->inSize, j->out, &j->outSize);
    j->destroy(&room);
    j->unharmed = 1; for (int k = 0; k < 16; k++) if (room.after[k] != 0x5A) j->unharmed = 0;
    return 0;
}
typedef struct { u8 (*init)(void *); u8 (*export)(void *, u8 *, u32 *); void (*destroy)(void *);
                 u8 *out; int made, exported, unharmed; u32 size; } Ecc;
int EccClass(Ecc *j) {
    struct { int state, pad; u8 key[0x30]; u8 after[16]; } room;
    for (u32 k = 0; k < sizeof room; k++) ((volatile u8 *)&room)[k] = 0x5A;
    room.state = 0;
    j->made = j->init(&room);
    j->size = 100;
    j->exported = j->made ? j->export(&room, j->out, &j->size) : 0;
    j->destroy(&room);
    j->unharmed = 1; for (int k = 0; k < 16; k++) if (room.after[k] != 0x5A) j->unharmed = 0;
    return 0;
}
"""


class FreedTwice(Exception):
    pass


class Run:
    """One call of an exe function or a driver with either library, over a heap that checks itself."""
    def __init__(self, env, enhanced, seed="random"):
        self.env, self.enhanced, self.mu, self.seed = env, enhanced, env.machine.mu, seed
        mu = self.mu
        if not any(lo <= AREA <= hi for lo, hi, _ in mu.mem_regions()):
            mu.mem_map(AREA, AREA_SIZE)
        self.at, self.live, self.drawn, self.bad, self.data = MEMORY, {}, [], [], DATA
        reg = mu.reg_read
        heap = "api-ms-win-crt-heap-l1-1-0.dll!"

        def compare(mu):
            n = reg(UC_X86_REG_R8)
            a, b = (bytes(mu.mem_read(reg(r), n)) if n else b"" for r in (UC_X86_REG_RCX, UC_X86_REG_RDX))
            mu.reg_write(UC_X86_REG_RAX, ((a > b) - (a < b)) & 0xFFFFFFFF)

        def compare_text(mu):
            a, b = (env.machine.read_cstr(reg(r)) for r in (UC_X86_REG_RCX, UC_X86_REG_RDX))
            mu.reg_write(UC_X86_REG_RAX, ((a > b) - (a < b)) & 0xFFFFFFFF)

        def random_bytes(mu):
            data = hashlib.shake_128(f"{self.seed} {len(self.drawn)}".encode()).digest(reg(UC_X86_REG_R8) & 0xFFFFFFFF)
            self.drawn.append((reg(UC_X86_REG_RCX), data))
            mu.mem_write(reg(UC_X86_REG_RDX), data)
            mu.reg_write(UC_X86_REG_RAX, 0)
        for name, fn in ((heap + "malloc", lambda mu: self.give(reg(UC_X86_REG_RCX), b"\xA5")),
                         (heap + "calloc", lambda mu: self.give(reg(UC_X86_REG_RCX) * reg(UC_X86_REG_RDX), b"\0")),
                         (heap + "realloc", self.realloc), (heap + "free", self.free),
                         ("vcruntime140.dll!memcmp", compare), ("api-ms-win-crt-string-l1-1-0.dll!strcmp", compare_text),
                         ("bcrypt.dll!BCryptGenRandom", random_bytes)):
            env.machine.on_import(name, fn)

    def give(self, size, fill):
        where, self.at = self.at, self.at + size + 47 & ~15
        assert self.at < AREA + AREA_SIZE, "out of the test's memory"
        self.mu.mem_write(where, fill * size + b"\xEE" * 16)
        self.live[where] = size
        self.mu.reg_write(UC_X86_REG_RAX, where)

    def release(self, at):
        if at not in self.live:
            self.bad.append(at)
            return 0
        size = self.live.pop(at)
        assert bytes(self.mu.mem_read(at + size, 16)) == b"\xEE" * 16, "wrote past the end of a block"
        return size

    def realloc(self, mu):
        old, size = mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX)
        kept = bytes(mu.mem_read(old, min(size, self.release(old)))) if old else b""
        self.give(size, b"\xA5")
        mu.mem_write(mu.reg_read(UC_X86_REG_RAX), kept)

    def free(self, mu):
        at = mu.reg_read(UC_X86_REG_RCX)
        if at:
            self.release(at)

    def put(self, data):
        at, self.data = self.data, self.data + len(data) + 47 & ~15
        assert self.data < MEMORY
        self.mu.mem_write(at, data + b"\xEE" * 16)
        return at

    def call(self, va, args, expected, public_key=None, freed_twice=False):
        env, mu, m = self.env, self.mu, self.env.machine
        original = {n: env.table[n] for n in LIBRARY}

        def forget():
            for at in original.values():
                mu.ctl_remove_cache(at, at + 16)

        def setup(w):
            for n, at in original.items() if self.enhanced else ():
                w.write(at, b"\xe9" + struct.pack("<i", env.dll.exports[n] - at - 5))
            w.write(env.table["ltc_mp"], bytes(mu.mem_read(env.table["ltm_desc"], 0x188)))
            hashes = env.table["hash_descriptor"]  # sha1 first: the index the exe passes is of its own table
            w.write(hashes, bytes(mu.mem_read(SHA1_DESC, 0x80)) + bytes(mu.mem_read(env.table["sha256_desc"], 0x80)))
            if public_key:
                w.write(PUBLIC_KEY, public_key)
        fakes = {va: lambda mu: 0 for va in LOGS}
        fakes[RANDOM_OBJECT] = lambda mu: JOB - 0x100
        mu.mem_write(JOB - 0x100, struct.pack("<Q", JOB - 0x80))
        forget()
        got = m.call(va, args, "int", setup, fakes, {env.dll.exports[n]: "" for n in LIBRARY}, LIMIT)
        forget()
        assert not isinstance(got[0], str), got[0]
        entered = {o[0] for o in got[3]}
        assert (env.dll.exports[expected] in entered) if self.enhanced else not entered, "the wrong library ran"
        assert bool(self.bad) == freed_twice, ("freed twice", self.bad)
        assert freed_twice or not self.live, ("memory kept", self.live)
        for at, size in self.live.items():
            assert bytes(mu.mem_read(at + size, 16)) == b"\xEE" * 16, "wrote past the end of a block"
        return got[0]

    def drive(self, function, job, expected, **more):
        code, entry = x64_driver.build(DRIVER, function)
        self.mu.mem_write(CODE, code)
        self.mu.ctl_remove_cache(CODE, CODE + len(code))
        self.mu.mem_write(JOB, job)
        assert self.call(CODE + entry, [JOB], expected, **more) == 0
        return bytes(self.mu.mem_read(JOB, len(job)))


# ---- Python's own RSA (RFC 8017) and P-224

def is_prime(n, rnd):
    if any(n % p == 0 for p in SMALL):
        return n in SMALL
    d, s = n - 1, 0
    while d % 2 == 0:
        d, s = d // 2, s + 1
    for _ in range(12):
        x = pow(rnd.randrange(2, n - 1), d, n)
        if x in (1, n - 1):
            continue
        for _ in range(s - 1):
            x = x * x % n
            if x == n - 1:
                break
        else:
            return False
    return True


SMALL = [p for p in range(2, 4000) if all(p % q for q in range(2, int(p ** .5) + 1))]


@functools.lru_cache(None)
def rsa_key(bits, seed=1):
    """(n, d) for e = 65537"""
    rnd = random.Random(bits * 1000 + seed)
    while True:
        primes = []
        for size in ((bits + 1) // 2, bits // 2):
            while True:
                p = rnd.getrandbits(size) | 1 | 3 << size - 2
                if p % 65537 != 1 and is_prime(p, rnd):
                    primes.append(p)
                    break
        n = primes[0] * primes[1]
        if n.bit_length() == bits and primes[0] != primes[1]:
            return n, pow(65537, -1, (primes[0] - 1) * (primes[1] - 1))


def der(tag, body):
    n = len(body)
    return bytes([tag]) + (bytes([n]) if n < 128 else bytes([0x81, n]) if n < 256 else b"\x82" + n.to_bytes(2, "big")) + body


def number(v):
    return der(2, v.to_bytes(v.bit_length() // 8 + 1, "big", signed=True))


def public(n, e=65537):
    return der(0x30, number(n) + number(e))


def subject_public(n, oid=bytes.fromhex("2a864886f70d010101")):
    return der(0x30, der(0x30, der(6, oid) + der(5, b"")) + der(3, b"\0" + public(n)))


def mgf1(seed, size, new):
    return b"".join(new(seed + i.to_bytes(4, "big")).digest() for i in range(size // new().digest_size + 1))[:size]


def xor(a, b):
    return bytes(x ^ y for x, y in zip(a, b))


def pss(key, digest, salt, new=hashlib.sha256, spoil=None):
    """The signature of `digest`; `spoil` changes the padded block before it is signed, as only the key's owner can."""
    n, d = key
    bits = n.bit_length() - 1
    size, h = (bits + 7) // 8, new(bytes(8) + digest + salt).digest()
    block = bytes(size - len(salt) - len(h) - 2) + b"\1" + salt
    masked = bytearray(xor(block, mgf1(h, len(block), new)))
    masked[0] &= 0xFF >> 8 * size - bits
    em = bytes(masked) + h + b"\xBC"
    if spoil:
        em = spoil(em)
    return pow(int.from_bytes(em, "big"), d, n).to_bytes((n.bit_length() + 7) // 8, "big")


def pkcs15(key, digest, tail=b"", short=0):
    info = bytes.fromhex("3031300d060960864801650304020105000420") + digest + tail
    size = (key[0].bit_length() + 7) // 8
    em = b"\0\1" + b"\xFF" * (size - 3 - len(info) - short) + b"\0" + info + bytes(short)
    return pow(int.from_bytes(em, "big"), key[1], key[0]).to_bytes(size, "big")


def oaep_open(key, data, label):
    n, d = key
    new = hashlib.sha1
    em = pow(int.from_bytes(data, "big"), d, n).to_bytes(len(data), "big")
    assert em[0] == 0
    seed = xor(em[1:21], mgf1(em[21:], 20, new))
    db = xor(em[21:], mgf1(seed, len(em) - 21, new))
    assert db[:20] == new(label).digest(), "the label's hash"
    rest = db[20:].lstrip(b"\0")
    assert rest[:1] == b"\1"
    return rest[1:], seed


P = 2 ** 224 - 2 ** 96 + 1
N = 0xFFFFFFFFFFFFFFFFFFFFFFFFFFFF16A2E0B8F03E13DD29455C5C2A3D
G = (0xB70E0CBD6BB4BF7F321390B94A03C1D356C21122343280D6115C1D21, 0xBD376388B5F723FB4C22DFE6CD4375A05A07476444D5819985007E34)


def add(p, q):
    if p is None or q is None:
        return p or q
    if p[0] == q[0]:
        if (p[1] + q[1]) % P == 0:
            return None
        slope = (3 * p[0] * p[0] - 3) * pow(2 * p[1], -1, P)
    else:
        slope = (q[1] - p[1]) * pow(q[0] - p[0], -1, P)
    x = (slope * slope - p[0] - q[0]) % P
    return x, (slope * (p[0] - x) - p[1]) % P


def times(k, p):
    out = None
    while k:
        if k & 1:
            out = add(out, p)
        p, k = add(p, p), k >> 1
    return out


# ---- the tests

def check(env, enhanced, cases):
    """[(import's result, the check's, valid)] of (key, signature, hash, padding, hash's index, salt size)."""
    run = Run(env, enhanced)
    rows = b""
    for key, signature, digest, padding, index, salt in cases:
        rows += struct.pack("<3Q6I4i", run.put(key), run.put(signature), run.put(digest), len(key), len(signature),
                            len(digest), padding, index, salt, 0, 0, 0, 0)
    at = run.put(rows)
    functions = [env.table[n] for n in ("rsa_import", "rsa_verify_hash_ex", "rsa_free")]
    run.drive("CheckAll", struct.pack("<4QI", *functions, at, len(cases)), "rsa_import")
    out = []
    for i in range(len(cases)):
        imported, checked, valid, unharmed = struct.unpack("<4i", run.mu.mem_read(at + 64 * i + 48, 16))
        assert unharmed, "wrote past the key's structure"
        out.append((imported, checked, valid if not imported else 0))
    return out


SHA1, SHA256 = 0, 1


def test_good_signatures(env):
    """Both versions accept them: PSS with the fastfiles' 8 bytes of salt and others, SHA-1, and v1.5."""
    rnd = random.Random(66)
    cases = []
    for bits, seed in ((2048, 1), (2048, 2), (1024, 1), (1536, 1)):
        key = rsa_key(bits, seed)
        for salt in (8, 8, 0, 20, 32):
            digest = rnd.randbytes(32)
            cases.append((public(key[0]), pss(key, digest, rnd.randbytes(salt)), digest, 3, SHA256, salt))
        digest = rnd.randbytes(20)
        cases.append((public(key[0]), pss(key, digest, rnd.randbytes(8), hashlib.sha1), digest, 3, SHA1, 8))
        digest = rnd.randbytes(32)
        cases.append((public(key[0]), pkcs15(key, digest), digest, 1, SHA256, 0))
        cases.append((subject_public(key[0]), pss(key, digest, rnd.randbytes(8)), digest, 3, SHA256, 8))
    for enhanced in (False, True):
        assert check(env, enhanced, cases) == [(0, 0, 1)] * len(cases), enhanced
    # a modulus of 8k + 1 bits: its padded block is a byte shorter than the modulus, which 1.17 doesn't know
    key = rsa_key(1025)
    digest = rnd.randbytes(32)
    odd = [(public(key[0]), pss(key, digest, rnd.randbytes(8)), digest, 3, SHA256, 8)]
    assert check(env, True, odd) == [(0, 0, 1)]


def test_bad_signatures(env):
    rnd = random.Random(67)
    n, d = key = rsa_key(2048)
    other = rsa_key(2048, 2)
    digest, salt = rnd.randbytes(32), rnd.randbytes(8)
    der_key, good = public(n), pss(key, digest, salt)
    size = len(good)
    base = [der_key, good, digest, 3, SHA256, 8]

    def but(**change):
        names = ("key", "signature", "hash", "padding", "index", "salt")
        return tuple(change.get(k, v) for k, v in zip(names, base))
    bad = []
    for k in range(40):  # any bit of the signature or of the hash
        s, h = bytearray(good), bytearray(digest)
        s[rnd.randrange(size)] ^= 1 << rnd.randrange(8)
        h[rnd.randrange(32)] ^= 1 << rnd.randrange(8)
        bad += [but(signature=bytes(s)), but(hash=bytes(h))]
    bad += [but(key=public(other[0])), but(key=public(n, 3)), but(key=public(n + 2)), but(signature=bytes(size)),
            but(signature=b"\xFF" * size), but(signature=(1).to_bytes(size, "big")), but(signature=(n - 1).to_bytes(size, "big")),
            but(signature=n.to_bytes(size, "big")), but(signature=good[1:]), but(signature=good + b"\0"),
            but(signature=b""), but(salt=7), but(salt=9), but(salt=0), but(salt=2 ** 31), but(salt=2 ** 32 - 1),
            but(salt=300), but(padding=1), but(padding=2), but(padding=4), but(padding=0), but(index=SHA1),
            but(index=2), but(index=31), but(index=32), but(index=2 ** 32 - 1)]
    for spoil in (lambda em: em[:-1] + b"\xBD",               # the last byte
                  lambda em: bytes([em[0] | 0x80]) + em[1:],  # a bit past the block's size
                  lambda em: em[:40] + bytes([em[40] ^ 1]) + em[41:],  # the zeros before the salt
                  lambda em: em[:-40] + bytes([em[-40] ^ 1]) + em[-39:]):
        em_key = key
        s = pss(em_key, digest, salt, spoil=spoil)
        bad.append(but(signature=s))
    old, new = (check(env, e, bad) for e in (False, True))
    for case, a, b in zip(bad, old, new):
        assert a[2] != 1 or a[1], ("the original accepted it", case[3:], a)
        assert b[2] != 1, ("accepted", case[3:], b)
    assert check(env, True, [tuple(base)]) == [(0, 0, 1)]

    # a signature with the modulus added to it is the same number to the arithmetic; the standard refuses it
    small = next(k for k in (rsa_key(1024, s) for s in range(1, 60)) if k[0] < 5 << 1021)
    shifted = None
    while shifted is None:
        digest = rnd.randbytes(32)
        s = int.from_bytes(pss(small, digest, rnd.randbytes(8)), "big") + small[0]
        shifted = s.to_bytes(128, "big") if s < 1 << 1024 else None
    twin = [(public(small[0]), shifted, digest, 3, SHA256, 8)]
    assert [r[2] for e in (False, True) for r in check(env, e, twin)] == [0, 0]

    # B0131: v1.5 with bytes after the hash, with the padding cut short to make room, which 1.17 lets through (CVE-2016-6129)
    digest = rnd.randbytes(32)
    long = [(der_key, pkcs15(key, digest, short=k), digest, 1, SHA256, 0) for k in (1, 20, 150)]
    assert [r[2] for r in check(env, False, long)] == [1, 1, 1]
    assert [r[2] for r in check(env, True, long)] == [0, 0, 0]


def test_hash_of_the_wrong_size(env):
    """Neither the exe nor 1.18.2 looks at the size: PSS then reads 32 bytes from a shorter hash."""
    key = rsa_key(1024)
    digest = random.Random(5).randbytes(32)
    signature = pss(key, digest, bytes(8))
    for size in (0, 20, 31, 33):
        assert check(env, True, [(public(key[0]), signature, (digest + b"\0")[:size], 3, SHA256, 8)])[0][2] == 0


def test_damaged_keys(env):
    rnd = random.Random(68)
    key = rsa_key(1024)
    digest = rnd.randbytes(32)
    signature = pss(key, digest, bytes(8))
    good = [public(key[0]), subject_public(key[0])]
    bad = [b"\0", b"\x30", b"\x30\0", b"\x30\x80", b"\x30\x84\xFF\xFF\xFF\xFF", bytes(300), b"\xFF" * 300, b"\x30" * 300,
           public(0), public(1), public(-5), public(key[0], 0), public(key[0], 1), public(key[0] + 1), public(-key[0]),
           subject_public(key[0], bytes.fromhex("2a8648ce3d0201")), der(0x30, number(key[0])),
           der(0x30, number(0) + number(key[0]) + number(65537)),
           der(0x30, der(2, b"")), der(0x30, der(2, b"\0" * 200) * 2)]
    for g in good:
        bad += [g[:n] for n in range(1, len(g), 9)]
        for _ in range(70):
            b = bytearray(g)
            for _ in range(rnd.randrange(1, 4)):
                b[rnd.randrange(len(b) if rnd.random() < .5 else 30)] = rnd.randrange(256)
            bad.append(bytes(b))
    cases = [(k, signature, digest, 3, SHA256, 8) for k in bad]
    old, new = (check(env, e, cases) for e in (False, True))
    refused = 0
    for k, a, b in zip(bad, old, new):
        assert not (a[0] and not b[0]), ("the original refuses this key", k.hex(), a, b)
        assert b[2] != 1 or a[2] == 1, ("only the enhanced accepts it", k.hex(), a, b)
        refused += b[0] != 0
    assert refused > 60, refused
    assert check(env, True, [(k, signature, digest, 3, SHA256, 8) for k in good]) == [(0, 0, 1)] * 2


def test_fastfile_signatures(env):
    """DBX_AuthLoad_ValidateSignature_Try whole, with a key of the test's in place of the game's, and with the game's."""
    key = rsa_key(2048)
    rnd = random.Random(69)
    digest = rnd.randbytes(32)
    signature = pss(key, digest, rnd.randbytes(8))
    assert len(public(key[0])) == 0x10E
    changed = bytearray(signature)
    changed[200] ^= 4
    real = []
    folder = os.environ.get("IW6_FASTFILES")
    for p in sorted(Path(folder).glob("*.ff")) if folder else ():
        data = p.read_bytes()
        at = data.find(b"IWffs100")
        if at >= 0:
            real.append((data[at + 12:at + 44], data[at + 44:at + 300]))
    for enhanced in (False, True):
        def valid(h, s, k):
            run = Run(env, enhanced)
            return run.call(VALIDATE, [run.put(h), run.put(s)], "rsa_verify_hash_ex", k) & 0xFF
        assert valid(digest, signature, public(key[0])) == 1
        assert valid(digest, bytes(changed), public(key[0])) == 0
        assert valid(digest[::-1], signature, public(key[0])) == 0
        assert valid(digest, signature, None) == 0  # the game's key
        for h, s in real:
            assert valid(h, s, None) == 1
            assert valid(h, s, public(key[0])) == 0
            assert valid(h[:-1] + bytes([h[-1] ^ 1]), s, None) == 0
            assert valid(h, s[:-1] + bytes([s[-1] ^ 1]), None) == 0
    if real:
        print(f"    {len(real)} of the game's fastfile signatures")


def rsa_class(env, enhanced, key, message, room=0x80, again=0, freed_twice=False, seed="rsa"):
    run = Run(env, enhanced, seed)
    out = run.put(b"\xCC" * 0x140)
    job = struct.pack("<6Q3I4i", *RSA_CLASS, run.put(key), run.put(message), out, len(key), len(message), room, 0, 0, 0, again)
    job = run.drive("RsaClass", job, "rsa_import", freed_twice=freed_twice)
    size, imported, encrypted, unharmed = struct.unpack_from("<I3i", job, 56)
    assert unharmed, "wrote past bdRSAKey"
    written = bytes(run.mu.mem_read(out, 0x140))
    assert written[room:] == b"\xCC" * (0x140 - room), "wrote past the output"
    return imported & 0xFF, encrypted & 0xFF, size, written[:room], run


def test_encryption_for_the_server(env):
    """bdUCD's message: 0x29 bytes for the server's 1024-bit key. The label is what bdRSAKey::encrypt passes."""
    key = rsa_key(1024)
    rnd = random.Random(70)
    label = b"DW-RSAENC\0"
    for size in (0x29, 1, 0x56):
        message = rnd.randbytes(size)
        for der_key in (public(key[0]), subject_public(key[0])):
            seen = set()
            for enhanced in (False, True):
                for seed in ("a", "b"):
                    ok, done, length, data, run = rsa_class(env, enhanced, der_key, message, seed=seed)
                    assert (ok, done, length) == (1, 1, 0x80), (enhanced, ok, done, length)
                    text, padding_seed = oaep_open(key, data, label)
                    assert text == message
                    assert data not in seen
                    seen.add(data)
                    if enhanced:  # straight from the system: BCRYPT_USE_SYSTEM_PREFERRED_RNG, no algorithm handle
                        assert run.drawn[-1] == (0, padding_seed), "the padding's random bytes"
    # too little room, and a message too long for the key: refused by both
    for enhanced in (False, True):
        assert rsa_class(env, enhanced, public(key[0]), b"x" * 0x29, room=0x7F)[:2] == (1, 0)
        assert rsa_class(env, enhanced, public(key[0]), b"x" * 0x57)[:2] == (1, 0)


def test_a_key_the_server_sent_damaged(env):
    """B0130: bdRSAKey takes a key it couldn't read for a good one, and its destructor frees it again."""
    bad = public(rsa_key(1024)[0])[:-9]
    ok, _, _, _, run = rsa_class(env, False, bad, b"x", freed_twice=True)
    assert ok == 0 and len(run.bad) >= 8, run.bad  # the original frees what is free already
    assert rsa_class(env, True, bad, b"x")[0] == 0
    assert rsa_class(env, True, bad, b"x", again=1)[:2] == (0, 0)  # and encrypts nothing with it


def packet(x, y, size=28):
    """A public key as ecc_export writes it and bdECCKey::exportKey pads it: 100 bytes."""
    return der(0x30, der(3, b"\x07\0") + number(size) + number(x) + number(y)).ljust(100, b"\0")


def test_session_keys(env):
    made = set()
    for enhanced in (False, True):
        for seed in range(4):
            run = Run(env, enhanced, f"ecc {seed}")
            out = run.put(b"\xCC" * 120)
            job = run.drive("EccClass", struct.pack("<4Q3iI", *ECC_CLASS, out, 0, 0, 0, 0), "ecc_make_key")
            ok, exported, unharmed, size = struct.unpack_from("<3iI", job, 32)
            assert (ok & 0xFF, exported & 0xFF, unharmed, size) == (1, 1, 1, 100)
            written = bytes(run.mu.mem_read(out, 120))
            assert written[100:] == b"\xCC" * 20, "wrote past the packet"
            data, at, point = written[:100], 9, []
            for _ in range(2):
                point.append(int.from_bytes(data[at + 2:at + 2 + data[at + 1]], "big"))
                at += 2 + data[at + 1]
            x, y = point
            b = 0xB4050A850C04B3ABF54132565044B0B7D7BFD8BA270B39432355FFB4
            assert (y * y - x ** 3 + 3 * x - b) % P == 0 and data == packet(x, y), (enhanced, data.hex())
            if enhanced:  # the private key is the system's 28 bytes
                handle, drawn = run.drawn[-1]
                assert handle == 0 and len(drawn) == 28
                assert (x, y) == times(int.from_bytes(drawn, "big") % N, G)
            made.add(data)
    assert len(made) == 8, "the same key twice"
