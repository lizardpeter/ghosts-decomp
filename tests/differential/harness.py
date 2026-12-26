"""Run original and reconstructed x64 functions side by side in one emulator.

The original exe (verified by sha256 against target.toml) and build/recon.dll are both mapped into a single
Unicorn x86-64 address space. A call follows the Win64 calling convention, runs to a sentinel return address,
then reads RAX/XMM0 and every buffer passed by pointer. Comparing the two runs on the same inputs checks
behaviour, independent of which compiler built the reconstruction.

Ported from black-ops-1-decomp's x86-32 harness. What changed for x64 (docs/verification.md):
- Win64 arguments: position i < 4 goes in RCX/RDX/R8/R9, or XMM0..XMM3 for float/double (by position, not by
  count of each kind); later arguments on the stack above 32 bytes of shadow space; RSP is 16-byte aligned
  before the call, so RSP % 16 == 8 at entry.
- Returns in RAX, or XMM0 for float/double. No x87 state: x64 MSVC does all floating point in SSE.
- A TEB is reachable through GS (self pointer, stack base/limit for __chkstk, PEB with the image base).
- Thread-local storage: gs:[0x58] points at a one-slot TLS array whose block is a copy of the original's TLS
  template (`__declspec(thread)` variables such as dvar_modifiedFlags). The reconstruction reaches the same block,
  since its `_tls_index` and TLS offsets resolve to the original's (tools/build_recon.py). Writes to the block are
  journaled and compared like writes to globals.
- Imports: every import address table slot of the original points at a stub that returns 0, so code calling the
  OS (EnterCriticalSection, timeGetTime, ...) runs deterministically instead of faulting. A test can give a stub
  behaviour with Machine.on_import(name, fn).
- rdtsc is deterministic: a counter that restarts with every call and advances by a fixed step (time bases such as
  sys_counterBase come from it).
- Inputs can set up state first: an input may be {"args": [...], "setup": fn(writer)}; see Writer.
- Calls into the original can be observed and faked, for both runs alike: `observe` records the argument
  registers and stack arguments of every call to the given addresses (to check what a function passes to a callee whose effect is
  invisible, such as an empty function in this build); `fakes` replaces an original function with Python
  (fn(mu) -> return value) for state the emulator lacks (dvars that were never registered, error state).
"""
import hashlib
import math
import os
import re
import struct
import tomllib
from pathlib import Path

import pefile
from unicorn.unicorn_py3.arch.intel import HOOK_INSN_CPUID_CFUNC  # rdtsc hooks share the cpuid callback type
from unicorn.unicorn_py3.unicorn import uccallback
from unicorn import UC_ARCH_X86, UC_HOOK_CODE, UC_HOOK_INSN, UC_HOOK_MEM_WRITE, UC_MODE_64, UC_PROT_EXEC, UC_PROT_READ, UC_PROT_WRITE, Uc, UcError
from unicorn import x86_const
from unicorn.x86_const import (UC_X86_REG_RIP, UC_X86_INS_RDTSC, UC_X86_INS_RDTSCP, UC_X86_REG_MXCSR, UC_X86_REG_R8, UC_X86_REG_R9, UC_X86_REG_RAX,
                               UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_RSP, UC_X86_REG_XMM0,
                               UC_X86_REG_XMM1, UC_X86_REG_XMM2, UC_X86_REG_XMM3)

ROOT = Path(__file__).resolve().parents[2]
STACK, STACK_SIZE = 0x00100000, 0x00100000
HEAP, HEAP_SIZE = 0x00300000, 0x00100000
SENTINEL = 0x00200000
TEB = 0x00400000
TLS_BLOCK = 0x00410000
STUBS, STUBS_SIZE = 0x00420000, 0x00010000
SCRATCH, SCRATCH_SIZE = 0x00500000, 0x00100000
# Reuse the same zero-filled buffers across the many calls for each test.
_EMPTY_STACK, _EMPTY_HEAP, _EMPTY_SCRATCH = bytes(STACK_SIZE), bytes(HEAP_SIZE), bytes(SCRATCH_SIZE)
LOCALE = SCRATCH + SCRATCH_SIZE - 0x200  # localeconv's result
INT_REGS = (UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9)
KEPT_REGS = [getattr(x86_const, f"UC_X86_REG_{n}") for n in (
    "RBX", "RBP", "RSI", "RDI", "R12", "R13", "R14", "R15", "XMM6", "XMM7", "XMM8", "XMM9", "XMM10", "XMM11", "XMM12", "XMM13",
    "XMM14", "XMM15")]
XMM_REGS = (UC_X86_REG_XMM0, UC_X86_REG_XMM1, UC_X86_REG_XMM2, UC_X86_REG_XMM3)
MASK64 = (1 << 64) - 1


def _page(n):
    return (n + 0xFFF) & ~0xFFF


class Image:
    def __init__(self, path: Path):
        self.pe = pefile.PE(str(path), fast_load=True)
        self.pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY[d] for d in (
            "IMAGE_DIRECTORY_ENTRY_EXPORT", "IMAGE_DIRECTORY_ENTRY_IMPORT", "IMAGE_DIRECTORY_ENTRY_TLS")])
        self.base = self.pe.OPTIONAL_HEADER.ImageBase
        self.size = _page(self.pe.OPTIONAL_HEADER.SizeOfImage)
        self.data = self.pe.get_memory_mapped_image()
        self.exports = {}
        if hasattr(self.pe, "DIRECTORY_ENTRY_EXPORT"):
            for e in self.pe.DIRECTORY_ENTRY_EXPORT.symbols:
                self.exports[e.name.decode()] = self.base + e.address
        # import address table slots: va -> "dll!name"
        self.iat = {}
        for d in getattr(self.pe, "DIRECTORY_ENTRY_IMPORT", []):
            for imp in d.imports:
                name = imp.name.decode() if imp.name else f"#{imp.ordinal}"
                self.iat[imp.address] = f"{d.dll.decode().lower()}!{name}"
        self.rdata = [(self.base + sec.VirtualAddress, self.base + sec.VirtualAddress + sec.Misc_VirtualSize)
                      for sec in self.pe.sections if sec.Name.rstrip(b"\0") == b".rdata"]
        self.tls = None  # (template bytes, va of the TLS index variable)
        if hasattr(self.pe, "DIRECTORY_ENTRY_TLS"):
            t = self.pe.DIRECTORY_ENTRY_TLS.struct
            start, end = t.StartAddressOfRawData - self.base, t.EndAddressOfRawData - self.base
            self.tls = (bytes(self.data[start:end]) + b"\0" * t.SizeOfZeroFill, t.AddressOfIndex)


def reference_build() -> str:
    """The build tests run against: the first reference build with a MAP in target.toml."""
    cfg = tomllib.loads((ROOT / "target.toml").read_text())
    return next(b["id"] for b in cfg["build"] if b.get("kind") == "reference" and "map" in b)


def original_exe(build: str | None = None) -> Path:
    """Locate the original exe: $IW6_ORIGINALS/<build>.exe, verified against target.toml."""
    build = build or reference_build()
    cfg = tomllib.loads((ROOT / "target.toml").read_text())
    spec = next(b for b in cfg["build"] if b["id"] == build)
    # Arxan-protected builds are tested from their unpacked image (tools/unpack/arxan.py)
    want = spec.get("unpacked_sha256") or spec["exe"]["sha256"]
    path = Path(os.environ.get("IW6_ORIGINALS", ROOT / ".work" / "originals")) / f"{build}.exe"
    if not path.exists():
        raise SystemExit(f"missing {path}: run tools/fetch_originals.py {build} {path.parent}")
    if hashlib.sha256(path.read_bytes()).hexdigest() != want:
        raise SystemExit(f"{path} does not match target.toml sha256")
    return path


def _is_float(a):
    return isinstance(a, tuple) and a[0] in ("f", "d")


def _float_bits(a) -> int:
    return struct.unpack("<I", struct.pack("<f", a[1]))[0] if a[0] == "f" else struct.unpack("<Q", struct.pack("<d", a[1]))[0]


def _xmm_double(mu):
    return struct.unpack("<d", struct.pack("<Q", mu.reg_read(UC_X86_REG_XMM0) & MASK64))[0]


def _xmm_float(mu):
    return struct.unpack("<f", struct.pack("<I", mu.reg_read(UC_X86_REG_XMM0) & 0xFFFFFFFF))[0]


def _ret_double(mu, x):
    mu.reg_write(UC_X86_REG_XMM0, struct.unpack("<Q", struct.pack("<d", x))[0])


def _ret_float(mu, x):
    mu.reg_write(UC_X86_REG_XMM0, struct.unpack("<I", struct.pack("<f", x))[0])


def _rounding(fn, single):
    """A CRT rounding function: exact, and NaN/inf/huge values pass through as in the CRT."""
    def run(mu):
        x = _xmm_float(mu) if single else _xmm_double(mu)
        y = x if (math.isnan(x) or math.isinf(x) or abs(x) >= 2.0 ** 52) else float(fn(x))
        if y == 0.0:
            y = math.copysign(0.0, x)
        (_ret_float if single else _ret_double)(mu, y)
    return run


def _sqrt(single):
    def run(mu):
        x = _xmm_float(mu) if single else _xmm_double(mu)
        # a negative input gives the x64 default NaN (sign set), as sqrtss/sqrtsd and the CRT do
        y = math.sqrt(x) if x >= 0 or math.isnan(x) else -float("nan")
        (_ret_float if single else _ret_double)(mu, y)
    return run


def _atan2(single):
    """atan2(y in xmm0, x in xmm1). Not bit-exact with the CRT, but deterministic: both runs reach the same stub,
    so callers are compared on real angles instead of on whatever xmm0 held."""
    def run(mu):
        if single:
            y, x = (struct.unpack("<f", struct.pack("<I", mu.reg_read(r) & 0xFFFFFFFF))[0] for r in XMM_REGS[:2])
        else:
            y, x = (struct.unpack("<d", struct.pack("<Q", mu.reg_read(r) & MASK64))[0] for r in XMM_REGS[:2])
        (_ret_float if single else _ret_double)(mu, math.atan2(y, x))
    return run


def _unary(fn, single):
    """A one-argument CRT math routine (tan, sin, ...): Python's libm result, not necessarily bit-exact with the
    CRT, but both runs reach the same stub, so callers are compared on real values."""
    def run(mu):
        x = _xmm_float(mu) if single else _xmm_double(mu)
        try:
            y = fn(x)
        except (ValueError, OverflowError):
            y = float("nan")
        (_ret_float if single else _ret_double)(mu, y)
    return run


def _case(first, shift):
    """tolower or toupper in the C locale: the 26 letters from `first` move by `shift`; everything else, the negative
    values of signed chars from 0x80 included, comes back as it is."""
    def run(mu):
        c = mu.reg_read(UC_X86_REG_RCX) & 0xFFFFFFFF
        mu.reg_write(UC_X86_REG_RAX, c + shift if first <= c < first + 26 else c)
    return run


def _atoi(mu):
    """atoi in the C locale: spaces, a sign, digits; the value held to a long's range, as Windows' does."""
    text = _text(mu, mu.reg_read(UC_X86_REG_RCX))
    m = re.match(rb"[ \t\n\v\f\r]*([+-]?)([0-9]+)", text)
    v = 0
    if m:
        # Windows long has at most ten decimal digits. Saturate longer values
        # without asking Python to convert thousands of digits to an integer.
        digits = m.group(2).lstrip(b"0") or b"0"
        magnitude = int(digits) if len(digits) <= 10 else 2**31
        v = -min(magnitude, 2**31) if m.group(1) == b"-" else min(magnitude, 2**31 - 1)
    mu.reg_write(UC_X86_REG_RAX, v & 0xFFFFFFFF)


def _atof(mu):
    m = re.match(rb"[ \t\n\v\f\r]*([+-]?(?:[0-9]+\.?[0-9]*|\.[0-9]+)(?:[eE][+-]?[0-9]+)?)",
                 _text(mu, mu.reg_read(UC_X86_REG_RCX)))
    _ret_double(mu, float(m.group(1)) if m else 0.0)


def _strcspn(mu):
    text, stop = _text(mu, mu.reg_read(UC_X86_REG_RCX)), _text(mu, mu.reg_read(UC_X86_REG_RDX))
    mu.reg_write(UC_X86_REG_RAX, next((i for i, c in enumerate(text) if c in stop), len(text)))


def _stack_arg(mu, i):
    return struct.unpack("<Q", bytes(mu.mem_read(mu.reg_read(UC_X86_REG_RSP) + 0x28 + 8 * (i - 4), 8)))[0]


_PRINTF = re.compile(rb"%([-+ #0]*)(\*|[1-9][0-9]*)?(?:\.(\*|[0-9]*))?(hh|h|ll|l|I64|I32|z)?([a-zA-Z%])")


def _format_integer(value, conv, flags, width, precision):
    # In printf, precision pads the digits alone and disables zero field padding.
    prefix = b""
    if conv in "di":
        if value < 0:
            prefix = b"-"
        elif b"+" in flags:
            prefix = b"+"
        elif b" " in flags:
            prefix = b" "
    elif conv in "xX" and b"#" in flags and value:
        prefix = b"0" + conv.encode()
    digits = b"" if precision == 0 and not value else (b"%" + conv.encode()) % abs(value)
    digits = digits.rjust(precision or 0, b"0")
    if conv == "o" and b"#" in flags and not digits.startswith(b"0"):
        digits = b"0" + digits
    if b"-" in flags:
        return (prefix + digits).ljust(width)
    if b"0" in flags and precision is None:
        return prefix + digits.rjust(width - len(prefix), b"0")
    return (prefix + digits).rjust(width)


def _format(mu, fmt, args):
    """Format a narrow CRT string using a Win64 va_list (one eight-byte slot per value)."""
    def field(token):
        nonlocal args
        if token == b"*":
            value = struct.unpack("<i", mu.mem_read(args, 4))[0]
            args += 8
        else:
            digits = token.lstrip(b"0") or b"0"
            value = int(digits) if len(digits) <= 7 else HEAP_SIZE + 1
        return value

    def render(m):
        nonlocal args
        flags, width, precision, length, conversion = m.groups()
        conv = chr(conversion[0])
        if conv == "%":
            return b"%"
        if conv not in "scdiuoxXpeEfFgG":
            raise _CallFault(f"unsupported printf conversion %{conv}")
        width = field(width) if width else 0
        if width < 0:
            flags += b"-"
            width = -width
        limit = field(precision) if precision is not None else -1
        if width > HEAP_SIZE or limit > HEAP_SIZE:
            raise _CallFault("printf field exceeds test heap")
        if limit < 0:
            limit = None  # negative precision from * is treated as omitted
        raw = bytes(mu.mem_read(args, 8))
        args += 8
        if conv == "p":
            return b"%016X" % struct.unpack("<Q", raw)
        if conv == "s":
            va = struct.unpack("<Q", raw)[0]
            value = _text(mu, va, limit) if va else b"(null)"
        elif conv == "c":
            value = raw[:1]
        elif conv in "eEfFgG":
            value = struct.unpack("<d", raw)[0]
        else:
            size = {b"hh": 1, b"h": 2, b"ll": 8, b"I64": 8, b"z": 8}.get(length, 4)
            value = int.from_bytes(raw[:size], "little", signed=conv in "di")
            return _format_integer(value, conv, flags, width, limit)
        if width:
            flags += b"%d" % width
        if limit is not None:
            flags += b".%d" % limit
        return (b"%" + flags + conversion) % value

    out = bytearray()
    pos = 0
    for m in _PRINTF.finditer(fmt):
        out.extend(fmt[pos:m.start()])
        out.extend(render(m))
        if len(out) > HEAP_SIZE:
            raise _CallFault("formatted output exceeds test heap")
        pos = m.end()
    out.extend(fmt[pos:])
    if len(out) > HEAP_SIZE:
        raise _CallFault("formatted output exceeds test heap")
    return bytes(out)


def _text(mu, va, most=None):
    """Read through the first NUL, stopping at an optional byte count without crossing it."""
    limit = 1 << 16  # never report a matching prefix when an unbounded string reaches this ceiling
    n = limit if most is None else min(limit, most)
    out = bytearray()
    while len(out) < n:
        # A valid terminator can be the last byte of a mapped page.
        chunk = mu.mem_read(va, min(n - len(out), 256 - va % 256))
        end = chunk.find(b"\0")
        if end >= 0:
            out.extend(chunk[:end])
            return bytes(out)
        out.extend(chunk)
        va += len(chunk)
    if most is None or most > limit:
        raise _CallFault(f"no string terminator within {limit} bytes")
    return bytes(out)


def _compare(limited, fold):
    """strcmp, strncmp, _stricmp: -1, 0 or 1, as the CRT answers."""
    def run(mu):
        n = mu.reg_read(UC_X86_REG_R8) if limited else None
        a = _text(mu, mu.reg_read(UC_X86_REG_RCX), n)
        b = _text(mu, mu.reg_read(UC_X86_REG_RDX), n)
        if fold:
            a, b = a.lower(), b.lower()
        mu.reg_write(UC_X86_REG_RAX, ((a > b) - (a < b)) & 0xFFFFFFFF)
    return run


def _find(last):
    """strchr, strrchr"""
    def run(mu):
        s, c = mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX) & 0xFF
        t = _text(mu, s) + b"\0"
        at = t.rfind(bytes([c])) if last else t.find(bytes([c]))
        mu.reg_write(UC_X86_REG_RAX, s + at if at >= 0 else 0)
    return run


def _strstr(mu):
    s = mu.reg_read(UC_X86_REG_RCX)
    at = _text(mu, s).find(_text(mu, mu.reg_read(UC_X86_REG_RDX)))
    mu.reg_write(UC_X86_REG_RAX, s + at if at >= 0 else 0)


def _is(chars):
    """A character class in the C locale."""
    def run(mu):
        c = mu.reg_read(UC_X86_REG_RCX) & 0xFFFFFFFF
        mu.reg_write(UC_X86_REG_RAX, int(c < 256 and c in chars))
    return run


_DIGITS, _ALPHA = b"0123456789", bytes(range(65, 91)) + bytes(range(97, 123))

# CRT routines a build imports (the Store build links the CRT dynamically): exact Python versions, so code that
# rounds or takes square roots through an import gets real results. Both runs reach the same stub.
CRT_IMPORTS = {
    "floor": _rounding(math.floor, False), "floorf": _rounding(math.floor, True),
    "ceil": _rounding(math.ceil, False), "ceilf": _rounding(math.ceil, True),
    "sqrt": _sqrt(False), "sqrtf": _sqrt(True),
    "atan2": _atan2(False), "atan2f": _atan2(True),
    **{name + suffix: _unary(getattr(math, name), suffix == "f")
       for name in ("tan", "sin", "cos", "atan", "asin", "acos", "exp", "log", "log10") for suffix in ("", "f")},
    "atoi": _atoi, "atof": _atof, "strcmp": _compare(False, False), "strncmp": _compare(True, False), "_stricmp": _compare(False, True),
    "strchr": _find(False), "strrchr": _find(True), "strstr": _strstr, "strcspn": _strcspn, "isdigit": _is(_DIGITS), "isalpha": _is(_ALPHA),
    "isalnum": _is(_DIGITS + _ALPHA), "isspace": _is(b" \t\n\v\f\r"),
    "tolower": _case(ord("A"), 32), "toupper": _case(ord("a"), -32),
}


class Writer:
    """Sets up state for one call: writes into the images are undone afterwards, and scratch memory
    (strings, argv arrays) is handed out from a region cleared before every call."""

    def __init__(self, machine):
        self.m = machine
        self.next = SCRATCH

    def write(self, va, data: bytes):
        self.m._setup_write(va, bytes(data))

    def u32(self, va, v):
        self.write(va, struct.pack("<I", v & 0xFFFFFFFF))

    def u64(self, va, v):
        self.write(va, struct.pack("<Q", v & MASK64))

    def alloc(self, data: bytes) -> int:
        va = self.next
        self.m.mu.mem_write(va, bytes(data))
        self.next = (va + len(data) + 15) & ~15
        return va

    def cstr(self, s: str | bytes) -> int:
        return self.alloc((s.encode("latin1") if isinstance(s, str) else s) + b"\0")  # one byte per char


def _runs(journal):
    """Merge adjacent saved qwords for bulk reads and rollback."""
    start, run = None, bytearray()
    for a in sorted(journal):
        if start is not None and a == start + len(run):
            run += journal[a]
            continue
        if start is not None:
            yield start, bytes(run)
        start, run = a, bytearray(journal[a])
    if start is not None:
        yield start, bytes(run)


class _CallFault(Exception):
    """An emulated call cannot complete with the current input."""


def _check_large_span(mu, va, size, permission):
    """Check large transfers before allocating a host buffer for a guest size_t."""
    if size <= HEAP_SIZE:  # ordinary small transfers can rely on Unicorn's own bounds checks
        return
    cursor = va
    for lo, hi, perms in sorted(mu.mem_regions()):  # ends are inclusive
        if hi < cursor:
            continue
        if lo > cursor or not perms & permission:
            break
        cursor = hi + 1
        if cursor >= va + size:
            return
    raise _CallFault(f"invalid {size}-byte transfer at {va:#x}")


class Machine:
    def __init__(self, *images: Image):
        self.mu = Uc(UC_ARCH_X86, UC_MODE_64)
        # Set the translation cache before Unicorn initializes the CPU on first use.
        # Leave its default alone for runs that visit many distinct functions.
        if cache := os.environ.get("IW6_UNICORN_CACHE_MIB"):
            if not cache.isdecimal() or not 1 <= int(cache) <= 1024:
                raise ValueError("IW6_UNICORN_CACHE_MIB must be an integer from 1 to 1024")
            self.mu.ctl_set_tcg_buffer_size(int(cache) << 20)
        for img in images:
            self.mu.mem_map(img.base, img.size)
            self.mu.mem_write(img.base, img.data[:img.size])
        self.mu.mem_map(STACK, STACK_SIZE)
        self.mu.mem_map(HEAP, HEAP_SIZE)
        # This return page sits immediately above the stack. Writes past the
        # stack must fault instead of leaving bytes for the next input.
        self.mu.mem_map(SENTINEL, 0x1000, UC_PROT_READ | UC_PROT_EXEC)
        self.mu.mem_map(TEB, 0x10000)
        self.mu.mem_write(TEB + 0x08, struct.pack("<Q", STACK + STACK_SIZE))  # NT_TIB.StackBase
        self.mu.mem_write(TEB + 0x10, struct.pack("<Q", STACK))               # NT_TIB.StackLimit
        self.mu.mem_write(TEB + 0x30, struct.pack("<Q", TEB))                 # NT_TIB.Self
        self.mu.mem_write(TEB + 0x60, struct.pack("<Q", TEB + 0x2000))        # PEB
        if images:
            self.mu.mem_write(TEB + 0x2000 + 0x10, struct.pack("<Q", images[0].base))  # PEB.ImageBaseAddress
        self.mu.msr_write(0xC0000101, TEB)                                    # IA32_GS_BASE
        # Keep CPU state only. Every call gets fresh registers, flags and segment bases
        # without resetting the memory maps, hooks or values installed during setup.
        self.mu.reg_write(x86_const.UC_X86_REG_EFLAGS, 2)
        self.mu.reg_write(UC_X86_REG_MXCSR, 0x1F80)  # all SSE exceptions masked, round to nearest
        self._entry_context = self.mu.context_save()
        # TLS: gs:[0x58] -> [block]; the original's TLS index variable stays 0, the slot the loader gives an exe
        self.mu.mem_map(TLS_BLOCK, 0x10000)
        self.mu.mem_write(TEB + 0x58, struct.pack("<Q", TEB + 0x3000))
        self.mu.mem_write(TEB + 0x3000, struct.pack("<Q", TLS_BLOCK))
        if images and images[0].tls:
            self.mu.mem_write(TLS_BLOCK, images[0].tls[0])
        # import stubs: `xor eax, eax; ret`, with Python behaviour hooked on the ret
        self.mu.mem_map(STUBS, STUBS_SIZE)
        self.mu.mem_map(SCRATCH, SCRATCH_SIZE)
        self._stub_names, self._import_fns = {}, {}
        for img in images:
            for slot, name in img.iat.items():
                stub = STUBS + 0x10 * len(self._stub_names)
                self._stub_names[stub + 2] = name
                self.mu.mem_write(stub, b"\x31\xc0\xc3")
                self.mu.mem_write(slot, struct.pack("<Q", stub))
        self.mu.mem_protect(STUBS, STUBS_SIZE, UC_PROT_READ | UC_PROT_EXEC)  # a stray write stops here
        self.mu.hook_add(UC_HOOK_CODE, self._on_stub, begin=STUBS, end=STUBS + STUBS_SIZE - 1)
        for name in self._stub_names.values():
            if name.split("!", 1)[1] in CRT_IMPORTS and name.startswith(("api-ms-win-crt-", "vcruntime")):
                self._import_fns[name.lower()] = CRT_IMPORTS[name.split("!", 1)[1]]
            # memory routines (VCRUNTIME140.dll in the Store build) really copy and fill, with their writes journaled
            # like an instruction's, so they are compared and rolled back
            elif name.split("!", 1)[1] in ("memcpy", "memmove"):
                self._import_fns[name.lower()] = self._memmove
            elif name.split("!", 1)[1] == "memset":
                self._import_fns[name.lower()] = self._memset
            elif name.split("!", 1)[1] == "__intrinsic_setjmp":
                self._import_fns[name.lower()] = self._setjmp
            elif name.split("!", 1)[1] == "longjmp":
                self._import_fns[name.lower()] = self._longjmp
            elif name.split("!", 1)[1] == "strncpy":
                self._import_fns[name.lower()] = self._strncpy
            elif name.split("!", 1)[1] == "__stdio_common_vsprintf":
                self._import_fns[name.lower()] = self._vsprintf
            elif name.split("!", 1)[1] == "__stdio_common_vsnprintf_s":
                self._import_fns[name.lower()] = self._vsnprintf_s
            elif name.split("!", 1)[1] == "strncpy_s":
                self._import_fns[name.lower()] = self._strncpy_s
            elif name.split("!", 1)[1] == "strtod":
                self._import_fns[name.lower()] = self._strtod
            elif name.split("!", 1)[1] == "localeconv":
                self._import_fns[name.lower()] = self._localeconv
            elif name.split("!", 1)[1] == "__stdio_common_vsscanf":
                self._import_fns[name.lower()] = self._vsscanf
        self.imports_called = []
        # a fake may end the run with emu_stop (what the original does never to return): not the instruction limit
        self._stopped, stop = False, self.mu.emu_stop

        def emu_stop():
            self._stopped = True
            stop()
        self.mu.emu_stop = emu_stop
        # Writes into any mapped image (the original's globals) are journaled so each call can be
        # rolled back and its side effects compared: see call().
        self.images = images
        self._raw_write = self.mu.mem_write
        self._ranges = [(img.base, img.base + img.size) for img in images] + [(TLS_BLOCK, TLS_BLOCK + 0x10000)]
        self._journal = {}
        self._setup_journal = []
        for lo, hi in self._ranges:  # only these: a call into Python for every other write is most of a long run's time
            # Unicorn selects hooks by the store's starting address. Include the lead-in
            # for an unaligned x86 store (up to a 64-byte vector) crossing into this image.
            self.mu.hook_add(UC_HOOK_MEM_WRITE, self._on_write, (lo, hi), begin=max(0, lo - 63), end=hi - 1)
        self.tsc = 0
        self._hooked, self._fakes, self._observe, self.observed = {}, {}, {}, []
        self._rdtsc_cb = uccallback(self.mu, HOOK_INSN_CPUID_CFUNC)(self._on_rdtsc)
        for insn in (UC_X86_INS_RDTSC, UC_X86_INS_RDTSCP):
            self.mu._Uc__do_hook_add(UC_HOOK_INSN, self._rdtsc_cb, 1, 0, insn)

    def _on_rdtsc(self, mu, user):
        self.tsc += 0x400
        mu.reg_write(UC_X86_REG_RAX, self.tsc & 0xFFFFFFFF)
        mu.reg_write(UC_X86_REG_RDX, self.tsc >> 32)
        return 1  # skip the real instruction

    def _remember(self, start, end):
        # Images are page-aligned and comparison already uses whole qwords. Keep just
        # the first snapshot of each touched qword, including either partial end.
        if start >= end:
            return
        start &= ~7
        end = (end + 7) & ~7
        if end == start + 8:
            if start not in self._journal:
                self._journal[start] = bytes(self.mu.mem_read(start, 8))
            return
        old = bytes(self.mu.mem_read(start, end - start))
        for i in range(0, len(old), 8):
            self._journal.setdefault(start + i, old[i:i + 8])

    def _on_write(self, mu, access, address, size, value, bounds):
        # A store that faults on the next page can still modify the bytes on this page.
        lo, hi = bounds
        self._remember(max(address, lo), min(address + size, hi))

    def _emulated_write(self, address, data):
        """Journal a Python callback's write as if made by the emulated program."""
        if not data:
            return
        end = address + len(data)
        if address < SENTINEL + 0x1000 and end > SENTINEL:
            raise _CallFault("write to read-only return page")
        if address < STUBS + STUBS_SIZE and end > STUBS:
            raise _CallFault("write to read-only import stubs")
        for lo, hi in self._ranges:
            if address < hi and end > lo:
                self._remember(max(address, lo), min(end, hi))
        self._raw_write(address, bytes(data))

    def _memmove(self, mu):
        dst, src, n = mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX), mu.reg_read(UC_X86_REG_R8)
        if n:
            _check_large_span(mu, dst, n, UC_PROT_WRITE)
            _check_large_span(mu, src, n, UC_PROT_READ)
            self._emulated_write(dst, mu.mem_read(src, n))
        mu.reg_write(UC_X86_REG_RAX, dst)

    def _setjmp(self, mu):
        """The registers a callee keeps, by the buffer's address (the buffer itself isn't written)."""
        sp = mu.reg_read(UC_X86_REG_RSP)
        self._jumps[mu.reg_read(UC_X86_REG_RCX)] = (
            sp, bytes(mu.mem_read(sp, 8)), [(r, mu.reg_read(r)) for r in KEPT_REGS])

    def _longjmp(self, mu):
        buffer = mu.reg_read(UC_X86_REG_RCX)
        if buffer not in self._jumps:
            raise _CallFault(f"longjmp without a live setjmp at {buffer:#x}")
        sp, back, regs = self._jumps[buffer]
        value = mu.reg_read(UC_X86_REG_RDX) & 0xFFFFFFFF
        for r, v in regs:
            mu.reg_write(r, v)
        mu.reg_write(UC_X86_REG_RSP, sp)  # the stub's own ret goes back to where setjmp was called
        mu.mem_write(sp, back)
        mu.reg_write(UC_X86_REG_RAX, value or 1)

    def _memset(self, mu):
        dst, c, n = mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX) & 0xFF, mu.reg_read(UC_X86_REG_R8)
        if n:
            _check_large_span(mu, dst, n, UC_PROT_WRITE)
            self._emulated_write(dst, bytes([c]) * n)
        mu.reg_write(UC_X86_REG_RAX, dst)

    def _vsprintf(self, mu):
        """__stdio_common_vsprintf(options, buffer, count, format, locale, arglist)"""
        options, buf, count = (mu.reg_read(r) for r in (UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8))
        out = _format(mu, _text(mu, mu.reg_read(UC_X86_REG_R9)), _stack_arg(mu, 5))
        n = len(out)
        if buf and count:
            if n < count:
                self._emulated_write(buf, out + b"\0")
            elif options & 1:  # _vsnprintf: a full buffer has no end
                self._emulated_write(buf, out[:count])
            else:
                self._emulated_write(buf, out[:count - 1] + b"\0")
        if buf and n > count or buf and n == count and not options & 1:
            n = n if options & 2 else -1
        mu.reg_write(UC_X86_REG_RAX, n & 0xFFFFFFFF)

    def _vsnprintf_s(self, mu):
        """__stdio_common_vsnprintf_s(options, buffer, size, most, format, locale, arglist)"""
        buf, size, most = (mu.reg_read(r) for r in (UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9))
        if not buf or not size:
            mu.reg_write(UC_X86_REG_RAX, 0 if not (buf or size or most) else 0xFFFFFFFF)
            return
        out = _format(mu, _text(mu, _stack_arg(mu, 4)), _stack_arg(mu, 6))
        room = min(size - 1, most)
        if len(out) >= size and size <= most < MASK64:
            # The caller allowed more than fits without requesting _TRUNCATE.
            # Model the returning invalid-parameter handler, as for strncpy_s.
            room = 0
        self._emulated_write(buf, out[:room] + b"\0")
        mu.reg_write(UC_X86_REG_RAX, (len(out) if len(out) <= room else -1) & 0xFFFFFFFF)

    def _strncpy_s(self, mu):
        """strncpy_s(dest, size, source, count), assuming the CRT invalid parameter handler returns."""
        dst, size, src, n = (mu.reg_read(r) for r in INT_REGS)
        if not dst or not size:
            mu.reg_write(UC_X86_REG_RAX, 0 if not (dst or size or n) else 22)  # EINVAL
            return
        if n and not src:
            text, status = b"", 22
        else:
            text, status = _text(mu, src, min(n, size)), 0
            if len(text) == size:  # no space for a terminator
                if n == MASK64:  # _TRUNCATE permits a partial copy
                    text, status = text[:-1], 80  # STRUNCATE
                else:
                    text, status = b"", 34  # ERANGE
        self._emulated_write(dst, text + b"\0")
        mu.reg_write(UC_X86_REG_RAX, status)

    def _strtod(self, mu):
        """strtod(text, &end), decimal numbers only."""
        text, end = mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX)
        m = re.match(rb"[ \t\n\v\f\r]*([+-]?(?:[0-9]+\.?[0-9]*|\.[0-9]+)(?:[eE][+-]?[0-9]+)?)", _text(mu, text))
        if end:
            self._emulated_write(end, struct.pack("<Q", text + (m.end() if m else 0)))
        _ret_double(mu, float(m.group(1)) if m else 0.0)

    def _localeconv(self, mu):
        """The C locale's lconv, whose first member is the decimal point."""
        mu.mem_write(LOCALE + 0x100, b".\0")
        mu.mem_write(LOCALE, struct.pack("<Q", LOCALE + 0x100))
        mu.reg_write(UC_X86_REG_RAX, LOCALE)

    def _vsscanf(self, mu):
        """__stdio_common_vsscanf(options, buffer, count, format, locale, arglist): %g, %f, %i, %d."""
        text = _text(mu, mu.reg_read(UC_X86_REG_RDX), mu.reg_read(UC_X86_REG_R8))
        fmt, args = _text(mu, mu.reg_read(UC_X86_REG_R9)), _stack_arg(mu, 5)
        pos = n = i = 0
        eof = False
        while i < len(fmt):
            c = fmt[i:i + 1]
            i += 1
            if c.isspace():
                while text[pos:pos + 1].isspace():
                    pos += 1
                continue
            if c != b"%" or fmt[i:i + 1] == b"%":
                if text[pos:pos + 1] != c:
                    eof = pos == len(text)
                    break
                pos += 1
                i += c == b"%"
                continue
            kind = fmt[i:i + 1]
            i += 1
            if kind == b"d":
                pattern = rb"[+-]?[0-9]+"
            elif kind == b"i":
                pattern = rb"[+-]?(?:0[xX][0-9a-fA-F]+|0[0-7]*|[1-9][0-9]*)"
            elif kind in (b"f", b"g"):
                pattern = rb"[+-]?(?:[0-9]+\.?[0-9]*|\.[0-9]+)(?:[eE][+-]?[0-9]+)?"
            else:
                raise _CallFault(f"unsupported scanf conversion %{kind!r}")
            while text[pos:pos + 1].isspace():
                pos += 1
            m = re.compile(pattern).match(text, pos)
            if not m:
                eof = pos == len(text)
                break
            pos = m.end()
            to = struct.unpack("<Q", bytes(mu.mem_read(args + 8 * n, 8)))[0]
            token = m.group()
            if kind in (b"i", b"d"):
                base = 10
                if kind == b"i" and token.lstrip(b"+-").startswith(b"0"):
                    base = 16 if b"x" in token.lower() else 8
                try:
                    data = struct.pack("<I", int(token, base) & 0xFFFFFFFF)
                except ValueError as e:
                    raise _CallFault("scanf integer exceeds host digit limit") from e
            else:
                value = float(token)
                try:
                    data = struct.pack("<f", value)
                except OverflowError:
                    data = struct.pack("<f", math.copysign(math.inf, value))
            self._emulated_write(to, data)
            n += 1
        mu.reg_write(UC_X86_REG_RAX, 0xFFFFFFFF if eof and not n else n)

    def _strncpy(self, mu):
        dst, src, n = mu.reg_read(UC_X86_REG_RCX), mu.reg_read(UC_X86_REG_RDX), mu.reg_read(UC_X86_REG_R8)
        if n:
            _check_large_span(mu, dst, n, UC_PROT_WRITE)
            self._emulated_write(dst, _text(mu, src, n).ljust(n, b"\0"))
        mu.reg_write(UC_X86_REG_RAX, dst)

    def _setup_write(self, va, data):
        # Setup only needs rollback. Saving whole writes avoids two Python loops over
        # each byte of a large fixture. Undo them in reverse order to handle overlaps.
        self._setup_journal.append((va, bytes(self.mu.mem_read(va, len(data)))))
        self.mu.mem_write(va, data)

    def read_cstr(self, va, limit=None):
        """For logging and fixtures. Returned and observed strings use the strict reader."""
        try:
            return _text(self.mu, va, limit)
        except (UcError, _CallFault):
            return f"<unreadable {va:#x}>"

    def on_import(self, name, fn):
        """fn(mu) runs when the original calls import `name` ("user32.dll!GetCursorPos"); it may set RAX and
        write through the argument registers. Without one, an import returns 0 (but for CRT_IMPORTS and the memory
        routines). A handler installed during setup lasts for that call only."""
        self._import_fns[name.lower()] = fn

    def _on_stub(self, mu, address, size, user):
        name = self._stub_names.get(address)
        if name is None:
            return
        self.imports_called.append(name)
        fn = self._import_fns.get(name.lower())
        if fn:
            fn(mu)

    def poke(self, va, data: bytes):
        self.mu.mem_write(va, data)

    def _hook_at(self, va):
        if va not in self._hooked:
            self._hooked[va] = self.mu.hook_add(UC_HOOK_CODE, self._on_hooked, begin=va, end=va)

    def _on_hooked(self, mu, address, size, user):
        spec = self._observe.get(address)
        if spec is not None:
            # One letter per position. Stack arguments follow the four Win64 home slots.
            # For narrow values the high bits are unspecified, including on the stack.
            got = []
            for i, kind in enumerate(spec):
                if i >= 4:
                    value = _stack_arg(mu, i)
                else:
                    regs = XMM_REGS if kind in ("f", "d") else INT_REGS
                    value = mu.reg_read(regs[i])
                if kind == "s":
                    got.append(_text(mu, value) if value else None)
                else:
                    got.append(value & {"q": MASK64, "d": MASK64, "b": 0xFF}.get(kind, 0xFFFFFFFF))
            self.observed.append((address, *got))
        fn = self._fakes.get(address)
        if fn:
            value = fn(mu)
            if mu.reg_read(UC_X86_REG_RIP) != address:
                return  # it went on somewhere itself: into a function it was given (win32_display.Callbacks)
            rsp = mu.reg_read(UC_X86_REG_RSP)
            ret = struct.unpack("<Q", bytes(mu.mem_read(rsp, 8)))[0]
            if value is not None:
                mu.reg_write(UC_X86_REG_RAX, value & MASK64)
            mu.reg_write(UC_X86_REG_RSP, rsp + 8)
            mu.reg_write(UC_X86_REG_RIP, ret)

    def call(self, va, args, ret="int", setup=None, fakes=None, observe=None, limit=2_000_000):
        """args: ints, floats ('f', x), doubles ('d', x), or bytes (passed by pointer, read back after).
        ret: int (32-bit), int64, char, short, float, double, void, or cstr (a returned char pointer, compared as
        the string it points to: a string literal lives at different addresses in the original and the
        reconstruction).
        limit: the most instructions the call may run (a case's "instruction_limit").

        Returns (return value, [buffer contents after the call], {address: byte} written in mapped images,
        [observed calls]).
        Image writes are rolled back afterwards, so calls never see each other's state.
        A crash returns ("fault: ...", [], writes, observed)."""
        # A write past the heap can reach the TEB and the TLS block. Save both before setup.
        thread = bytes(self.mu.mem_read(TEB, STUBS - TEB))
        defaults = self._import_fns
        self._import_fns = defaults.copy()
        self._jumps = {}
        self._journal = {}
        self._setup_journal = []
        try:
            return self._call(va, args, ret, setup, fakes, observe, limit)
        finally:
            # Collect all results before undoing any write, even if setup touched a pointer buffer.
            # Python exceptions from fixtures or hooks still propagate after restoring the machine.
            self._import_fns = defaults
            self._fakes, self._observe = {}, {}
            for start, old in _runs(self._journal):
                self.mu.mem_write(start, old)
            for start, old in reversed(self._setup_journal):
                self.mu.mem_write(start, old)
            self.mu.mem_write(TEB, thread)
            self._journal.clear()
            self._setup_journal.clear()

    def _call(self, va, args, ret, setup, fakes, observe, limit):
        mu = self.mu
        mu.mem_write(STACK, _EMPTY_STACK)
        mu.mem_write(HEAP, _EMPTY_HEAP)
        mu.mem_write(SCRATCH, _EMPTY_SCRATCH)
        self.imports_called = []
        self.tsc = 0x100000000
        self._fakes, self._observe, self.observed = dict(fakes or {}), dict(observe or {}), []
        # The emulator goes through every hook there is at each instruction, so those of earlier calls don't stay.
        for a in [a for a in self._hooked if a not in self._fakes and a not in self._observe]:
            mu.hook_del(self._hooked.pop(a))
        for a in list(self._fakes) + list(self._observe):
            self._hook_at(a)
        if setup:
            setup(Writer(self))
        heap = HEAP
        slots, bufs = [], []  # slot: (is_float, 64-bit value)
        for a in args:
            if isinstance(a, (bytes, bytearray)):
                if heap >= HEAP + HEAP_SIZE or heap + len(a) > HEAP + HEAP_SIZE:
                    raise ValueError(f"pointer arguments exceed the {HEAP_SIZE}-byte test heap")
                mu.mem_write(heap, bytes(a))
                bufs.append((heap, len(a)))
                slots.append((False, heap))
                heap += _page(len(a) + 16)
            elif _is_float(a):
                slots.append((True, _float_bits(a)))
            else:
                slots.append((False, a & MASK64))
        mu.context_restore(self._entry_context)
        # stack: [ret][shadow 4x8][arg5][arg6]... ; RSP % 16 == 8 at entry
        nstack = max(0, len(slots) - 4)
        top = STACK + STACK_SIZE - 0x100
        sp = (top - (8 + 0x20 + 8 * nstack)) & ~0xF
        sp -= 8
        mu.mem_write(sp, struct.pack("<Q", SENTINEL))
        for i, (_, v) in enumerate(slots[4:]):
            mu.mem_write(sp + 8 + 0x20 + 8 * i, struct.pack("<Q", v))
        for i, (isf, v) in enumerate(slots[:4]):
            if isf:
                mu.reg_write(XMM_REGS[i], v)
            # MSVC also passes floating-point values of varargs in the integer register; harmless otherwise
            mu.reg_write(INT_REGS[i], v)
        mu.reg_write(UC_X86_REG_RSP, sp)
        self._stopped = False
        returned_str = None
        # Unicorn's Python mem_write bypasses both memory hooks and page permissions.
        # Fakes and import handlers often write through the Uc object they receive.
        mu.mem_write = self._emulated_write
        try:
            mu.emu_start(va, SENTINEL, count=limit)
            # stopped by the instruction limit: not a result (an endless loop in both runs would pass as equal)
            rip = mu.reg_read(UC_X86_REG_RIP)
            fault = None if rip == SENTINEL or self._stopped else f"fault: instruction limit reached at {rip:#x}"
            if ret == "cstr" and not fault:
                ptr = mu.reg_read(UC_X86_REG_RAX)
                returned_str = _text(mu, ptr) if ptr else None
        except (UcError, _CallFault) as e:
            fault = f"fault: {e} at {mu.reg_read(UC_X86_REG_RIP):#x}"
        finally:
            mu.mem_write = self._raw_write
        # Net changes only (storing the value a byte already had is not a behavioural difference), reported as
        # whole aligned qwords, so a stored pointer can be recognised (run.py write_difference).
        globals_written = {}
        for start, old in _runs(self._journal):
            now = bytes(mu.mem_read(start, len(old)))
            if now == old:
                continue
            for i in range(0, len(now), 8):
                if now[i:i + 8] != old[i:i + 8]:
                    for j in range(i, i + 8):
                        globals_written[start + j] = now[j:j + 1]
        if fault:
            return fault, [], globals_written, self.observed
        rax = mu.reg_read(UC_X86_REG_RAX)
        xmm0 = mu.reg_read(UC_X86_REG_XMM0)
        eax = rax & 0xFFFFFFFF
        value = {
            "int": eax if eax < 1 << 31 else eax - (1 << 32),
            "int64": rax if rax < 1 << 63 else rax - (1 << 64),
            "char": struct.unpack("<b", bytes([rax & 0xFF]))[0],
            "short": struct.unpack("<h", struct.pack("<H", rax & 0xFFFF))[0],
            "float": struct.unpack("<f", struct.pack("<I", xmm0 & 0xFFFFFFFF))[0],
            "double": struct.unpack("<d", struct.pack("<Q", xmm0 & MASK64))[0],
            "void": None,
            "cstr": returned_str,
        }[ret]
        return value, [bytes(mu.mem_read(a, n)) for a, n in bufs], globals_written, self.observed
