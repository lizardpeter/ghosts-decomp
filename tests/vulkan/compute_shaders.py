#!/usr/bin/env python3
"""Writes compute shaders, as DXBC, with their inputs and the results Direct3D defines for them, as a C++ header for
tests/vulkan/test_engine.cpp ("compute" mode).

    python3 tests/vulkan/compute_shaders.py <out.h>

The game's compute shaders (GPU skinning and Catmull-Clark subdivision, in code_post_gfx_mp) are game data and not in
the repository; these exercise what the converter does for cs_5_0, each result computed here from Direct3D's
definitions (the shader model 5 instruction reference), independently of the converter:
- raw buffers: ld_raw / store_raw on t and u registers with vThreadID, constant buffers, reads past the end giving 0
  and writes past the end doing nothing;
- structured buffers: ld_structured / store_structured with vThreadGroupID, vThreadIDInGroup and
  vThreadIDInGroupFlattened;
- thread group shared memory, raw and structured, with sync between the threads of a group;
- atomics on u and g registers: atomic_iadd / umax / imin / or / cmp_store and imm_atomic_iadd / cmp_exch / exch, the
  imm_ forms' returned values (in an order the device chooses: compared sorted);
- the integer instructions compute shaders use: udiv, umul, umad, countbits, bfrev, firstbit_lo / hi / shi, ibfe,
  and bufinfo.
The bytecode is written from the token format (tests/vulkan/synthetic.py's helpers).
"""
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from synthetic import (DCL_TEMPS, IMM32, INPUT, RESOURCE, TEMP, op, reg, imm, r, rs)  # noqa: E402,F401

# opcodes (D3D10_SB_OPCODE_TYPE / D3D11_SB_OPCODE_TYPE)
IADD, ISHL, MOV, IEQ, IF, ENDIF, ULT, USHR = 30, 41, 54, 32, 31, 21, 79, 85
IMUL, INE, AND = 38, 39, 1
UDIV, UMUL, UMAD, BUFINFO, COUNTBITS, FIRSTBIT_HI, FIRSTBIT_LO, FIRSTBIT_SHI, IBFE, BFREV = (
    78, 81, 82, 121, 134, 135, 136, 137, 139, 141)
DCL_CONSTANT_BUFFER, DCL_INPUT = 89, 95
DCL_THREAD_GROUP, DCL_UAV_RAW, DCL_UAV_STRUCTURED, DCL_TGSM_RAW, DCL_TGSM_STRUCTURED = 155, 157, 158, 159, 160
DCL_RESOURCE_RAW, DCL_RESOURCE_STRUCTURED = 161, 162
LD_RAW, STORE_RAW, LD_STRUCTURED, STORE_STRUCTURED = 165, 166, 167, 168
ATOMIC_OR, ATOMIC_CMP_STORE, ATOMIC_IADD, ATOMIC_IMIN, ATOMIC_UMAX = 170, 172, 173, 175, 176
IMM_ATOMIC_IADD, IMM_ATOMIC_EXCH, IMM_ATOMIC_CMP_EXCH = 180, 184, 185
SYNC = 190
# operand types
CONSTANT_BUFFER, UAV, TGSM = 8, 30, 31
THREAD_ID, GROUP_ID, ID_IN_GROUP, FLATTENED = 32, 33, 34, 35
NULL = 13

MASK32 = 0xFFFFFFFF


def u(i, m=0xF): return reg(UAV, i, m)
def us(i, s="xyzw"): return reg(UAV, i, swizzle=s)
def g(i, m=0xF): return reg(TGSM, i, m)
def gs(i, s="xyzw"): return reg(TGSM, i, swizzle=s)
def t(i, s="xyzw"): return reg(RESOURCE, i, swizzle=s)
def null(): return [0 | NULL << 12]


def sysval(kind, s="xyzw"):
    """vThreadID and friends: no index; vThreadIDInGroupFlattened has one component."""
    if kind == FLATTENED:
        return [1 | FLATTENED << 12]
    sel = sum("xyzw".index(c) << (2 * k) for k, c in enumerate(s))
    return [2 | 1 << 2 | sel << 4 | kind << 12]


def cb(slot, row, s="xyzw"):
    sel = sum("xyzw".index(c) << (2 * k) for k, c in enumerate(s))
    return [2 | 1 << 2 | sel << 4 | CONSTANT_BUFFER << 12 | 2 << 20, slot, row]


def dcl_input(kind):
    if kind == FLATTENED:
        return op(DCL_INPUT, [1 | FLATTENED << 12])
    return op(DCL_INPUT, [2 | 0 << 2 | 0x7 << 4 | kind << 12])


def decl_buffer(opcode, kind, i, *extra):
    return op(opcode, [0 | kind << 12 | 1 << 20, i], *[[e] for e in extra])


def compute(groups, decls, code, temps=8):
    tokens = [5 << 16 | 5 << 4 | 0, 0, *op(DCL_THREAD_GROUP, [groups[0]], [groups[1]], [groups[2]]), *decls,
              *op(DCL_TEMPS, [temps]), *code, *op(62)]  # cs_5_0 ... ret
    tokens[1] = len(tokens)
    shex = struct.pack(f"<{len(tokens)}I", *tokens)
    chunk = b"SHEX" + struct.pack("<I", len(shex)) + shex
    return b"DXBC" + bytes(16) + struct.pack("<III", 1, 36 + len(chunk), 1) + struct.pack("<I", 36) + chunk


def x(i): return rs(i, "xxxx")


def if_nonzero(operand): return op(IF, operand, extra=1 << 18)


def if_zero(operand): return op(IF, operand)


ENDIF_ = op(ENDIF)
SYNC_ALL = op(SYNC, extra=(1 | 2 | 4) << 11)  # threads in group, shared memory, UAVs in group


# ---- the cases ----
# each: name, shader, dispatch, srvs [(words, stride)], uavs [(initial words, stride)], cb0 (4 words), expected
# uav contents, and for each uav whether it is compared sorted (an order the device chooses)

def raw_case():
    # u0[tid] = t0[tid] * 2 + cb0.x + t0[tid + 100] (past the end: 0); also a store past u0's end
    code = (op(MOV, r(0, 1), sysval(THREAD_ID, "xxxx"))
            + op(ISHL, r(1, 1), x(0), imm(2, 2, 2, 2))
            + op(LD_RAW, r(2, 1), x(1), t(0, "xxxx"))
            + op(IADD, r(3, 1), x(1), imm(400, 400, 400, 400))
            + op(LD_RAW, r(3, 1), x(3), t(0, "xxxx"))
            + op(IADD, r(2, 1), x(2), x(2))
            + op(IADD, r(2, 1), x(2), cb(0, 0, "xxxx"))
            + op(IADD, r(2, 1), x(2), x(3))
            + op(STORE_RAW, u(0, 1), x(1), x(2))
            + op(IADD, r(4, 1), x(1), imm(256, 256, 256, 256))
            + op(STORE_RAW, u(0, 1), x(4), imm(7, 7, 7, 7)))
    decls = (decl_buffer(DCL_RESOURCE_RAW, RESOURCE, 0) + decl_buffer(DCL_UAV_RAW, UAV, 0)
             + op(DCL_CONSTANT_BUFFER, [2 | 0 << 2 | 0xE4 << 4 | CONSTANT_BUFFER << 12 | 2 << 20, 0, 1])
             + dcl_input(THREAD_ID))
    t0 = [3 * i + 1 for i in range(8)]
    u0 = [0xAAAA] * 10
    expected = [2 * t0[i] + 100 for i in range(8)] + [0xAAAA, 0xAAAA]
    return "raw", compute((4, 1, 1), decls, code), (2, 1, 1), [(t0, 0)], [(u0, 0)], [100, 0, 0, 0], [expected], [False]


def structured_case():
    # element e = group * 2 + thread in group: u1[e] = (t1[e].y, t1[e].z, t1[e].x, flattened id), t1[e].z also read at
    # byte offset 8 on its own
    code = (op(IMUL, null(), r(0, 1), sysval(GROUP_ID, "xxxx"), imm(2, 2, 2, 2))
            + op(IADD, r(0, 1), x(0), sysval(ID_IN_GROUP, "xxxx"))
            + op(LD_STRUCTURED, r(1, 0x7), x(0), imm(0, 0, 0, 0), t(1, "xyzw"))
            + op(LD_STRUCTURED, r(2, 1), x(0), imm(8, 8, 8, 8), t(1, "xxxx"))
            + op(MOV, r(3, 1), rs(1, "yyyy"))
            + op(MOV, r(3, 2), rs(2, "xxxx"))
            + op(MOV, r(3, 4), rs(1, "xxxx"))
            + op(MOV, r(3, 8), sysval(FLATTENED))
            + op(STORE_STRUCTURED, u(1, 0xF), x(0), imm(0, 0, 0, 0), rs(3)))
    decls = (decl_buffer(DCL_RESOURCE_STRUCTURED, RESOURCE, 1, 12) + decl_buffer(DCL_UAV_STRUCTURED, UAV, 1, 16)
             + dcl_input(GROUP_ID) + dcl_input(ID_IN_GROUP) + dcl_input(FLATTENED))
    t1 = [10 * e + k for e in range(4) for k in range(3)]
    expected = [w for e in range(4) for w in (10 * e + 1, 10 * e + 2, 10 * e, e % 2)]
    return ("structured", compute((2, 1, 1), decls, code), (2, 1, 1), [([], 0), (t1, 12)], [([], 0), ([0] * 16, 16)],
            [0, 0, 0, 0], [[], expected], [False, False])


def shared_case():
    # 8 threads a group: g0[l] = t0[tid]; sync; thread 0 sums g0 into u0[group]. g1 (structured, stride 8): element l =
    # (tid, tid * tid); sync; u1[tid] = g1[(l + 1) % 8] at byte offset 4
    code = (op(MOV, r(0, 1), sysval(THREAD_ID, "xxxx"))
            + op(MOV, r(1, 1), sysval(FLATTENED))
            + op(ISHL, r(2, 1), x(0), imm(2, 2, 2, 2))
            + op(LD_RAW, r(3, 1), x(2), t(0, "xxxx"))
            + op(ISHL, r(4, 1), x(1), imm(2, 2, 2, 2))
            + op(STORE_RAW, g(0, 1), x(4), x(3))
            + op(MOV, r(5, 1), x(0))
            + op(IMUL, null(), r(5, 2), x(0), x(0))
            + op(STORE_STRUCTURED, g(1, 3), x(1), imm(0, 0, 0, 0), rs(5, "xyxx"))
            + SYNC_ALL
            + if_zero(x(1)))
    for i in range(8):
        code += op(LD_RAW, r(6, 1), imm(4 * i, 4 * i, 4 * i, 4 * i), gs(0, "xxxx"))
        code += op(MOV if i == 0 else IADD, r(7, 1), *( [x(6)] if i == 0 else [x(7), x(6)] ))
    code += (op(ISHL, r(6, 1), sysval(GROUP_ID, "xxxx"), imm(2, 2, 2, 2))
             + op(STORE_RAW, u(0, 1), x(6), x(7))
             + ENDIF_
             # (l + 1) % 8
             + op(IADD, r(6, 1), x(1), imm(1, 1, 1, 1))
             + op(AND, r(6, 1), x(6), imm(7, 7, 7, 7)))
    code += (op(LD_STRUCTURED, r(6, 1), x(6), imm(4, 4, 4, 4), gs(1, "xxxx"))
             + op(STORE_RAW, u(1, 1), x(2), x(6)))
    decls = (decl_buffer(DCL_RESOURCE_RAW, RESOURCE, 0) + decl_buffer(DCL_UAV_RAW, UAV, 0) + decl_buffer(DCL_UAV_RAW, UAV, 1)
             + decl_buffer(DCL_TGSM_RAW, TGSM, 0, 32) + decl_buffer(DCL_TGSM_STRUCTURED, TGSM, 1, 8, 8)
             + dcl_input(THREAD_ID) + dcl_input(GROUP_ID) + dcl_input(FLATTENED))
    t0 = [i * i + 3 for i in range(16)]
    u0 = [sum(t0[8 * gr:8 * gr + 8]) for gr in range(2)]
    u1 = [((gr * 8 + (l + 1) % 8) ** 2) & MASK32 for gr in range(2) for l in range(8)]
    return ("shared", compute((8, 1, 1), decls, code), (2, 1, 1), [(t0, 0)], [([0] * 2, 0), ([0] * 16, 0)],
            [0, 0, 0, 0], [u0, u1], [False, False])


def atomic_case():
    # 32 threads (2 groups of 16)
    code = (op(MOV, r(0, 1), sysval(THREAD_ID, "xxxx"))
            + op(MOV, r(1, 1), sysval(FLATTENED))
            + op(ATOMIC_IADD, u(0, 1), imm(0, 0, 0, 0), imm(1, 1, 1, 1))
            + op(IMM_ATOMIC_IADD, r(2, 1), u(0, 1), imm(4, 4, 4, 4), imm(1, 1, 1, 1))
            + op(ISHL, r(3, 1), x(0), imm(2, 2, 2, 2))
            + op(STORE_RAW, u(1, 1), x(3), x(2))
            + op(ATOMIC_UMAX, u(0, 1), imm(8, 8, 8, 8), x(0))
            + op(IADD, r(4, 1), x(0), imm(-40, -40, -40, -40))
            + op(ATOMIC_IMIN, u(0, 1), imm(12, 12, 12, 12), x(4))
            + op(ATOMIC_CMP_STORE, u(0, 1), imm(24, 24, 24, 24), imm(3, 3, 3, 3), imm(4, 4, 4, 4))
            + op(IMM_ATOMIC_CMP_EXCH, r(5, 1), u(0, 1), imm(28, 28, 28, 28), imm(7, 7, 7, 7), imm(9, 9, 9, 9))
            + op(IADD, r(6, 1), x(3), imm(128, 128, 128, 128))
            + op(STORE_RAW, u(1, 1), x(6), x(5))
            + op(IMM_ATOMIC_EXCH, r(5, 1), u(0, 1), imm(32, 32, 32, 32), imm(77, 77, 77, 77))
            + op(IADD, r(6, 1), x(3), imm(256, 256, 256, 256))
            + op(STORE_RAW, u(1, 1), x(6), x(5))
            # shared memory: thread 0 clears g0; sync; every thread ors in its bit; sync; thread 0 copies it out
            + if_zero(x(1)) + op(STORE_RAW, g(0, 1), imm(0, 0, 0, 0), imm(0, 0, 0, 0)) + ENDIF_
            + SYNC_ALL
            + op(ISHL, r(7, 1), imm(1, 1, 1, 1), x(1))
            + op(ATOMIC_OR, g(0, 1), imm(0, 0, 0, 0), x(7))
            + SYNC_ALL
            + if_zero(x(1))
            + op(LD_RAW, r(7, 1), imm(0, 0, 0, 0), gs(0, "xxxx"))
            + op(ISHL, r(6, 1), sysval(GROUP_ID, "xxxx"), imm(2, 2, 2, 2))
            + op(IADD, r(6, 1), x(6), imm(16, 16, 16, 16))
            + op(STORE_RAW, u(0, 1), x(6), x(7))
            + ENDIF_)
    decls = (decl_buffer(DCL_UAV_RAW, UAV, 0) + decl_buffer(DCL_UAV_RAW, UAV, 1) + decl_buffer(DCL_TGSM_RAW, TGSM, 0, 4)
             + dcl_input(THREAD_ID) + dcl_input(GROUP_ID) + dcl_input(FLATTENED))
    u0 = [5, 0, 0, 0, 0, 0, 3, 7, 50]
    expected0 = [5 + 32, 32, 31, (-40) & MASK32, 0xFFFF, 0xFFFF, 4, 9, 77]
    expected1 = list(range(32)) + [7] + [9] * 31 + [50] + [77] * 31
    return ("atomics", compute((16, 1, 1), decls, code), (2, 1, 1), [], [(u0, 0), ([0] * 96, 0)], [0, 0, 0, 0],
            [expected0, expected1], [False, True])


def integer_case():
    out = []
    code = []

    def store(word, operand):
        code.extend(op(STORE_RAW, u(0, 1), imm(4 * word, 4 * word, 4 * word, 4 * word), operand))

    i32 = lambda v: v & MASK32  # noqa: E731
    code += op(UDIV, r(0, 1), r(1, 1), imm(100, 100, 100, 100), imm(7, 7, 7, 7))
    store(0, x(0)); store(1, x(1)); out += [14, 2]
    code += op(UDIV, r(0, 1), r(1, 1), imm(5, 5, 5, 5), imm(0, 0, 0, 0))
    store(2, x(0)); store(3, x(1)); out += [MASK32, MASK32]
    code += op(UMUL, r(0, 1), r(1, 1), imm(0x80000001, 0, 0, 0), imm(6, 0, 0, 0))
    store(4, x(0)); store(5, x(1)); out += [3, 6]
    code += op(UMAD, r(0, 1), imm(3, 0, 0, 0), imm(4, 0, 0, 0), imm(5, 0, 0, 0))
    store(6, x(0)); out += [17]
    code += op(COUNTBITS, r(0, 1), imm(0xF0F0, 0, 0, 0)) + op(BFREV, r(1, 1), imm(1, 0, 0, 0))
    store(7, x(0)); store(8, x(1)); out += [8, 0x80000000]
    for k, (opcode, value, result) in enumerate([
            (FIRSTBIT_LO, 0x50, 4), (FIRSTBIT_LO, 0, MASK32), (FIRSTBIT_HI, 0x50, 25), (FIRSTBIT_HI, 0, MASK32),
            (FIRSTBIT_SHI, i32(-16), 28), (FIRSTBIT_SHI, MASK32, MASK32), (FIRSTBIT_SHI, 0, MASK32)]):
        code += op(opcode, r(0, 1), imm(value, 0, 0, 0))
        store(9 + k, x(0))
        out.append(result)
    for k, (width, offset, value, result) in enumerate([
            (4, 4, 0xF0, MASK32), (4, 30, 0xC0000000, MASK32), (0, 3, 0xFF, 0), (8, 0, 0x7F, 127),
            (36, 4, 0x70, 7)]):  # a width of 36 is 4 (& 31)
        code += op(IBFE, r(0, 1), imm(width, 0, 0, 0), imm(offset, 0, 0, 0), imm(value, 0, 0, 0))
        store(16 + k, x(0))
        out.append(result)
    code += op(BUFINFO, r(0, 1), t(0, "xxxx")) + op(BUFINFO, r(1, 1), us(1, "xxxx"))
    store(21, x(0)); store(22, x(1)); out += [32, 4]
    # a 2-component op on .zw (the components in order)
    code += op(UDIV, r(2, 0xC), null(), imm(0, 0, 9, 40), imm(0, 0, 3, 8)) + op(IADD, r(2, 1), rs(2, "zzzz"), rs(2, "wwww"))
    store(23, x(2)); out += [3 + 5]
    decls = (decl_buffer(DCL_RESOURCE_RAW, RESOURCE, 0) + decl_buffer(DCL_UAV_RAW, UAV, 0)
             + decl_buffer(DCL_UAV_STRUCTURED, UAV, 1, 8))
    return ("integer", compute((1, 1, 1), decls, code), (1, 1, 1), [([1] * 8, 0)], [([0] * 24, 0), ([0] * 8, 8)],
            [0, 0, 0, 0], [out, [0] * 8], [False, False])


CASES = [raw_case(), structured_case(), shared_case(), atomic_case(), integer_case()]


def array(ctype, name, values):
    if not values:
        return f"static const {ctype} *const {name} = nullptr;\n"
    body = ", ".join(f"0x{v & MASK32:x}u" if ctype == "u32" else f"0x{v:02x}" for v in values)
    return f"static const {ctype} {name}[{len(values)}] = {{{body}}};\n"


def main():
    out = ["// generated by tests/vulkan/compute_shaders.py"]
    table = []
    for n, (name, code, groups, srvs, uavs, constants, expected, sorted_) in enumerate(CASES):
        out.append(array("unsigned char", f"cs{n}", list(code)).rstrip())
        srv_entries = []
        for i, (words, stride) in enumerate(srvs):
            out.append(array("u32", f"cs{n}_t{i}", words).rstrip())
            srv_entries.append(f"{{cs{n}_t{i}, {len(words)}, {stride}}}")
        uav_entries = []
        for i, ((words, stride), want, srt) in enumerate(zip(uavs, expected, sorted_)):
            out.append(array("u32", f"cs{n}_u{i}", words).rstrip())
            out.append(array("u32", f"cs{n}_e{i}", want).rstrip())
            assert len(words) == len(want)
            uav_entries.append(f"{{cs{n}_u{i}, {len(words)}, {stride}, cs{n}_e{i}, {'true' if srt else 'false'}}}")
        srv_list = ", ".join(srv_entries) or "{}"
        uav_list = ", ".join(uav_entries) or "{}"
        table.append(f'\t{{"{name}", cs{n}, sizeof(cs{n}), {{{groups[0]}, {groups[1]}, {groups[2]}}}, '
                     f'{len(srvs)}, {{{srv_list}}}, {len(uavs)}, {{{uav_list}}}, '
                     f'{{{", ".join(str(c) for c in constants)}}}}},')
    out.append("static const ComputeCase computeCases[] = {")
    out.extend(table)
    out.append("};")
    Path(sys.argv[1]).write_text("\n".join(out) + "\n")


if __name__ == "__main__":
    main()
