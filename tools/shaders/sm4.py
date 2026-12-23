#!/usr/bin/env python3
"""Direct3D shader model 4 and 5 bytecode (vertex and pixel shaders): the container, a decoder and a reference
interpreter. Taken from lizardpeter/black-ops-2-decomp and extended for what Ghosts' shader model 5 shaders use.

The interpreter is the oracle for the Vulkan renderer's shaders (tests/vulkan/test_shaders.py): it executes a
shader's instructions as the Direct3D 11 functional specification defines them, and the compiled SPIR-V
(enhanced/gfx_vk/dxbc_spirv.cpp) and, later, reconstructed shader sources must produce the same outputs on the same
inputs. It is written from the specification, independently of the compiler.

Pixel shaders run on one 2x2 quad in lockstep (so derivatives exist); vertex shaders on one vertex. Textures are
single-colour, TEXTURE_SIZE texels a side with one mip, so a sample returns the colour whatever the coordinates and
filter, and a comparison sample returns reference <= depth. A fetch (ld) outside the texture or its one mip returns
NaN: Direct3D defines it as zero, Vulkan leaves it undefined, so the tests skip what depends on it. Only what the game's shaders use is implemented; anything else raises Unsupported.
"""
import struct

import numpy as np

OPCODES = """ADD AND BREAK BREAKC CALL CALLC CASE CONTINUE CONTINUEC CUT DEFAULT DERIV_RTX DERIV_RTY DISCARD DIV DP2 DP3
DP4 ELSE EMIT EMITTHENCUT ENDIF ENDLOOP ENDSWITCH EQ EXP FRC FTOI FTOU GE IADD IF IEQ IGE ILT IMAD IMAX IMIN IMUL INE
INEG ISHL ISHR ITOF LABEL LD LD_MS LOG LOOP LT MAD MIN MAX CUSTOMDATA MOV MOVC MUL NE NOP NOT OR RESINFO RET RETC
ROUND_NE ROUND_NI ROUND_PI ROUND_Z RSQ SAMPLE SAMPLE_C SAMPLE_C_LZ SAMPLE_L SAMPLE_D SAMPLE_B SQRT SWITCH SINCOS UDIV
ULT UGE UMUL UMAD UMAX UMIN USHR UTOF XOR DCL_RESOURCE DCL_CONSTANT_BUFFER DCL_SAMPLER DCL_INDEX_RANGE
DCL_GS_OUTPUT_PRIMITIVE_TOPOLOGY DCL_GS_INPUT_PRIMITIVE DCL_MAX_OUTPUT_VERTEX_COUNT DCL_INPUT DCL_INPUT_SGV
DCL_INPUT_SIV DCL_INPUT_PS DCL_INPUT_PS_SGV DCL_INPUT_PS_SIV DCL_OUTPUT DCL_OUTPUT_SGV DCL_OUTPUT_SIV DCL_TEMPS
DCL_INDEXABLE_TEMP DCL_GLOBAL_FLAGS RESERVED0 LOD GATHER4 SAMPLE_POS SAMPLE_INFO RESERVED1 HS_DECLS
HS_CONTROL_POINT_PHASE HS_FORK_PHASE HS_JOIN_PHASE EMIT_STREAM CUT_STREAM EMITTHENCUT_STREAM INTERFACE_CALL BUFINFO
DERIV_RTX_COARSE DERIV_RTX_FINE DERIV_RTY_COARSE DERIV_RTY_FINE GATHER4_C GATHER4_PO GATHER4_PO_C RCP F32TOF16 F16TOF32
UADDC USUBB COUNTBITS FIRSTBIT_HI FIRSTBIT_LO FIRSTBIT_SHI UBFE IBFE BFI BFREV SWAPC DCL_STREAM DCL_FUNCTION_BODY
DCL_FUNCTION_TABLE DCL_INTERFACE DCL_INPUT_CONTROL_POINT_COUNT DCL_OUTPUT_CONTROL_POINT_COUNT DCL_TESS_DOMAIN
DCL_TESS_PARTITIONING DCL_TESS_OUTPUT_PRIMITIVE DCL_HS_MAX_TESSFACTOR DCL_HS_FORK_PHASE_INSTANCE_COUNT
DCL_HS_JOIN_PHASE_INSTANCE_COUNT DCL_THREAD_GROUP DCL_UAV_TYPED DCL_UAV_RAW DCL_UAV_STRUCTURED DCL_TGSM_RAW
DCL_TGSM_STRUCTURED DCL_RESOURCE_RAW DCL_RESOURCE_STRUCTURED LD_UAV_TYPED STORE_UAV_TYPED LD_RAW STORE_RAW
LD_STRUCTURED STORE_STRUCTURED""".split()
assert OPCODES.index("DERIV_RTX_COARSE") == 122 and OPCODES.index("BFI") == 140
assert OPCODES.index("DCL_INPUT_CONTROL_POINT_COUNT") == 147 and OPCODES.index("STORE_STRUCTURED") == 168
OPERAND_TYPES = """TEMP INPUT OUTPUT INDEXABLE_TEMP IMMEDIATE32 IMMEDIATE64 SAMPLER RESOURCE CONSTANT_BUFFER
IMMEDIATE_CONSTANT_BUFFER LABEL INPUT_PRIMITIVEID OUTPUT_DEPTH NULL RASTERIZER OUTPUT_COVERAGE_MASK STREAM FUNCTION_BODY
FUNCTION_TABLE INTERFACE FUNCTION_INPUT FUNCTION_OUTPUT OUTPUT_CONTROL_POINT_ID INPUT_FORK_INSTANCE_ID
INPUT_JOIN_INSTANCE_ID INPUT_CONTROL_POINT OUTPUT_CONTROL_POINT INPUT_PATCH_CONSTANT INPUT_DOMAIN_POINT THIS_POINTER
UNORDERED_ACCESS_VIEW THREAD_GROUP_SHARED_MEMORY INPUT_THREAD_ID INPUT_THREAD_GROUP_ID INPUT_THREAD_ID_IN_GROUP
INPUT_COVERAGE_MASK INPUT_THREAD_ID_IN_GROUP_FLATTENED INPUT_GS_INSTANCE_ID OUTPUT_DEPTH_GREATER_EQUAL
OUTPUT_DEPTH_LESS_EQUAL CYCLE_COUNTER""".split()
assert OPERAND_TYPES.index("INPUT_DOMAIN_POINT") == 28 and OPERAND_TYPES.index("OUTPUT_DEPTH_LESS_EQUAL") == 39
DEPTH_OUTPUTS = {"OUTPUT_DEPTH", "OUTPUT_DEPTH_GREATER_EQUAL", "OUTPUT_DEPTH_LESS_EQUAL"}
COMPUTE_INPUTS = ("INPUT_THREAD_ID", "INPUT_THREAD_GROUP_ID", "INPUT_THREAD_ID_IN_GROUP",
                  "INPUT_THREAD_ID_IN_GROUP_FLATTENED")
NAMED_DECLARATIONS = {"DCL_INPUT_SGV", "DCL_INPUT_SIV", "DCL_INPUT_PS_SGV", "DCL_INPUT_PS_SIV", "DCL_OUTPUT_SGV",
                      "DCL_OUTPUT_SIV"}
OPERAND_DECLARATIONS = NAMED_DECLARATIONS | {"DCL_INPUT", "DCL_INPUT_PS", "DCL_OUTPUT", "DCL_RESOURCE", "DCL_SAMPLER",
                                             "DCL_CONSTANT_BUFFER", "DCL_RESOURCE_RAW"}
# D3D11_SB_NAME tessellation factors: (outer or inner, index) in Vulkan's TessLevelOuter / TessLevelInner, which order
# the edges the same way (u = 0, v = 0, u = 1, v = 1; triangles u = 0, v = 0, w = 0)
FACTOR_NAMES = {11: ("outer", 0), 12: ("outer", 1), 13: ("outer", 2), 14: ("outer", 3), 15: ("inner", 0),
                16: ("inner", 1), 17: ("outer", 0), 18: ("outer", 1), 19: ("outer", 2), 20: ("inner", 0),
                21: ("outer", 1), 22: ("outer", 0)}


class Unsupported(Exception):
    pass


def chunks(dxbc: bytes) -> dict[bytes, bytes]:
    """The container's chunks by tag (the first of each)."""
    if dxbc[:4] != b"DXBC":
        raise ValueError("not a DXBC container")
    count = struct.unpack_from("<I", dxbc, 28)[0]
    out = {}
    for offset in struct.unpack_from(f"<{count}I", dxbc, 32):
        tag = dxbc[offset:offset + 4]
        size = struct.unpack_from("<I", dxbc, offset + 4)[0]
        out.setdefault(tag, dxbc[offset + 8:offset + 8 + size])
    return out


def signature(chunk: bytes) -> list[dict]:
    """An ISGN / OSGN chunk's elements."""
    count = struct.unpack_from("<I", chunk, 0)[0]
    out = []
    for i in range(count):
        name, index, sysval, ctype, reg, mask, rw = struct.unpack_from("<IIIIIBB", chunk, 8 + 24 * i)
        out.append({"name": chunk[name:chunk.index(b"\0", name)].decode(), "index": index, "system_value": sysval,
                    "component_type": ctype, "register": reg, "mask": mask, "rw_mask": rw})
    return out


class Operand:
    __slots__ = ("type", "components", "selection", "mask", "swizzle", "modifier", "indices", "immediate")

    def comps_for_mask(self, mask):
        """The components read for the destination components in `mask`. A one-component operand (vPrim, an instance
        id) gives its value to every one of them."""
        if self.components == 1:
            return [0] * bin(mask).count("1")
        out = []
        for i in range(4):
            if mask >> i & 1:
                out.append(self.swizzle[i] if self.selection == 1 else self.swizzle[0] if self.selection == 2 else i)
        return out

    def leading(self, n):
        if self.components == 1:
            return [0] * n
        return [self.swizzle[i] if self.selection == 1 else self.swizzle[0] if self.selection == 2 else i
                for i in range(n)]

    def dest_mask(self):
        if self.type == "NULL":
            return 0
        if self.components != 4:
            return 1
        return self.mask if self.selection == 0 else 1 << self.swizzle[0] if self.selection == 2 else 0xF


def _operand(t, i):
    token = t[i]
    i += 1
    o = Operand()
    o.components = {0: 0, 1: 1, 2: 4}.get(token & 3)
    if o.components is None:
        raise Unsupported("N-component operand")
    o.selection = token >> 2 & 3
    o.mask = token >> 4 & 0xF
    o.swizzle = [token >> (4 + 2 * k) & 3 for k in range(4)]
    kind = token >> 12 & 0xFF
    o.type = OPERAND_TYPES[kind] if kind < len(OPERAND_TYPES) else f"type{kind}"
    o.modifier = 0
    o.indices = []
    o.immediate = None
    extended = token >> 31
    while extended:
        ext = t[i]
        i += 1
        if ext & 0x3F == 1:
            o.modifier = ext >> 6 & 0xFF
        extended = ext >> 31
    if o.type == "IMMEDIATE32":
        o.immediate = list(t[i:i + o.components])
        return o, i + o.components
    for d in range(token >> 20 & 3):
        rep = token >> (22 + 3 * d) & 7
        imm, rel = 0, None
        if rep in (0, 3):
            imm = t[i]
            i += 1
        elif rep != 2:
            raise Unsupported("64-bit operand index")
        if rep in (2, 3):
            rel, i = _operand(t, i)
        o.indices.append((imm, rel))
    return o, i


class Instruction:
    __slots__ = ("name", "token", "offset", "operands", "saturate", "nonzero", "offsets", "extra")


class Phase:
    """What one program runs: a vertex, pixel or domain shader's code, or one phase of a hull shader (kind "cp",
    "fork", "join"); its registers are its own."""

    def __init__(self, kind):
        self.kind = kind
        self.temps = 0
        self.indexable = {}
        self.input_decls = {}
        self.output_decls = {}
        self.code = []
        self.instances = 1
        self.factors = []  # fork / join: (register, component, D3D11_SB_NAME)


class Shader(Phase):
    """A decoded vertex, pixel, hull, domain or compute shader: declarations and code. A hull shader's code is in its
    phases (self.phases); the others' in the shader itself."""

    def __init__(self, dxbc: bytes):
        c = chunks(dxbc)
        code = c.get(b"SHEX") or c.get(b"SHDR")  # shader model 5 / 4
        if code is None:
            raise Unsupported("no SHEX or SHDR chunk")
        t = struct.unpack(f"<{len(code) // 4}I", code)
        self.stage = {0: "ps", 1: "vs", 3: "hs", 4: "ds", 5: "cs"}.get(t[0] >> 16)
        major = t[0] >> 4 & 0xF
        if self.stage is None or major not in (4, 5) or (self.stage in ("hs", "ds", "cs") and major != 5):
            raise Unsupported("not a vertex, pixel, hull, domain or compute shader of shader model 4 or 5")
        super().__init__("main")
        self.inputs = signature(c[b"ISGN"]) if b"ISGN" in c else []
        self.outputs = signature(c[b"OSGN"]) if b"OSGN" in c else []
        self.phases = []         # hull shader phases
        self.cp_inputs = 0       # tessellation: input / output control point counts, domain, setup
        self.cp_outputs = 0
        self.domain = None       # "isoline", "tri", "quad"
        self.partitioning = None
        self.output_primitive = None
        self.max_tess_factor = 64.0
        self.cp_input_regs = set()   # control point registers read (hull: input patch; domain: the patch)
        self.cp_output_regs = {}     # hull: output control point register -> mask written by the control point phase
        self.patch_regs = {}         # hull: patch constant register -> mask (factors not counted); domain: read
        self.raw_buffers = set()
        self.uint_textures = set()  # t registers that return uint4
        self.vertex_id = None    # vs: the register of SV_VertexID
        self.structured = {}     # t register -> stride (StructuredBuffer)
        self.uavs = {}           # compute: u register -> stride (0: RWByteAddressBuffer)
        self.thread_group = None  # compute: (x, y, z)
        self.thread_inputs = set()  # compute: the thread id operand types declared
        self.reads_primitive_id = False
        self.constant_buffers = {}
        self.textures = {}       # reg -> dimension
        self.samplers = {}       # reg -> comparison?
        self.input_decls = {}    # reg -> {"interpolation", "position"}
        self.output_decls = {}   # reg -> {"position"}
        self.instance_id = None  # vs: the input register SV_InstanceID is declared in
        self.coverage_mask = False  # ps: writes oMask
        self.depth_output = None    # ps: oDepth, oDepthGE or oDepthLE (its operand type)
        self.icb = None
        self.code = []
        self.declarations = []
        i, n = 2, t[1]
        while i < n:
            token = t[i]
            op = token & 0x7FF
            name = OPCODES[op] if op < len(OPCODES) else f"op{op}"
            if name == "CUSTOMDATA":
                length = t[i + 1]
                if token >> 11 == 3:
                    self.icb = np.array(t[i + 2:i + length], dtype=np.uint32).reshape(-1, 4)
                i += length
                continue
            length = token >> 24 & 0x7F
            if name in ("HS_DECLS", "HS_CONTROL_POINT_PHASE", "HS_FORK_PHASE", "HS_JOIN_PHASE"):
                if self.stage != "hs":
                    raise Unsupported("hull shader phase outside a hull shader")
                if name != "HS_DECLS":
                    self.phases.append(Phase({"HS_CONTROL_POINT_PHASE": "cp", "HS_FORK_PHASE": "fork",
                                              "HS_JOIN_PHASE": "join"}[name]))
                i += length
                continue
            target = self.phases[-1] if self.phases else self
            ins = Instruction()
            ins.name, ins.token, ins.offset = name, token, i
            ins.saturate, ins.nonzero = bool(token >> 13 & 1), bool(token >> 18 & 1)
            ins.offsets, ins.operands, ins.extra = None, [], None
            j = i + 1
            extended = token >> 31
            while extended:
                ext = t[j]
                j += 1
                if ext & 0x3F == 1:
                    ins.offsets = [(v - 16 if v >= 8 else v) for v in (ext >> 9 & 0xF, ext >> 13 & 0xF, ext >> 17 & 0xF)]
                extended = ext >> 31
            if name.startswith("DCL_"):
                if name in OPERAND_DECLARATIONS:
                    end = i + length - (1 if name in NAMED_DECLARATIONS or name == "DCL_RESOURCE" else 0)
                    while j < end:
                        o, j = _operand(t, j)
                        ins.operands.append(o)
                    ins.extra = t[i + length - 1]
                self._declare(ins, t, i, target)
                self.declarations.append(ins)
            else:
                if self.stage == "hs" and not self.phases:
                    raise Unsupported("hull shader code outside a phase")
                while j < i + length:
                    o, j = _operand(t, j)
                    ins.operands.append(o)
                target.code.append(ins)
            i += length
        if self.stage == "hs" and (not self.cp_inputs or not self.cp_outputs or not self.domain):
            raise Unsupported("hull shader without its control point counts or domain")
        if self.stage == "hs" and not any(p.kind == "cp" for p in self.phases):
            # no control point phase: the input control points pass through, every register of the input signature
            if self.cp_inputs != self.cp_outputs:
                raise Unsupported("pass-through hull shader with different control point counts")
            for e in self.inputs:
                self.cp_output_regs[e["register"]] = 0xF

    def _declare(self, ins, t, i, target):
        name, token = ins.name, ins.token
        tess = self.stage in ("hs", "ds")
        if name == "DCL_TEMPS":
            target.temps = t[i + 1]
        elif name == "DCL_INDEXABLE_TEMP":
            target.indexable[t[i + 1]] = t[i + 2]
        elif name in ("DCL_INPUT_CONTROL_POINT_COUNT", "DCL_OUTPUT_CONTROL_POINT_COUNT") and tess:
            setattr(self, "cp_inputs" if name == "DCL_INPUT_CONTROL_POINT_COUNT" else "cp_outputs", token >> 11 & 0x3F)
        elif name == "DCL_TESS_DOMAIN" and tess:
            self.domain = {1: "isoline", 2: "tri", 3: "quad"}[token >> 11 & 3]
        elif name == "DCL_TESS_PARTITIONING" and self.stage == "hs":
            self.partitioning = token >> 11 & 7
            if self.partitioning == 2:
                raise Unsupported("pow2 partitioning")
        elif name == "DCL_TESS_OUTPUT_PRIMITIVE" and self.stage == "hs":
            self.output_primitive = token >> 11 & 7
        elif name == "DCL_HS_MAX_TESSFACTOR" and self.stage == "hs":
            self.max_tess_factor = float(np.array([t[i + 1]], dtype=np.uint32).view(np.float32)[0])
        elif name in ("DCL_HS_FORK_PHASE_INSTANCE_COUNT", "DCL_HS_JOIN_PHASE_INSTANCE_COUNT"):
            target.instances = t[i + 1]
        elif name == "DCL_RESOURCE_RAW":
            self.raw_buffers.add(ins.operands[0].indices[0][0])
        elif self.stage == "cs" and name == "DCL_THREAD_GROUP":
            self.thread_group = tuple(t[i + 1:i + 4])
        elif self.stage == "cs" and name in ("DCL_UAV_RAW", "DCL_UAV_STRUCTURED"):
            if token >> 23 & 1:
                raise Unsupported("an append / consume counter")
            self.uavs[t[i + 2]] = t[i + 3] if name == "DCL_UAV_STRUCTURED" else 0
        elif self.stage == "cs" and name == "DCL_RESOURCE_STRUCTURED":
            self.raw_buffers.add(t[i + 2])
            self.structured[t[i + 2]] = t[i + 3]
        elif self.stage == "cs" and name == "DCL_INPUT":
            o = ins.operands[0]
            if o.type not in COMPUTE_INPUTS:
                raise Unsupported(f"compute shader input {o.type}")
            self.thread_inputs.add(o.type)
        elif tess and name in ("DCL_INPUT", "DCL_INPUT_SIV", "DCL_INPUT_SGV"):
            o = ins.operands[0]
            if o.type in ("INPUT_CONTROL_POINT", "INPUT") and len(o.indices) == 2:
                self.cp_input_regs.add(o.indices[1][0])
            elif o.type == "INPUT_PATCH_CONSTANT":
                if name != "DCL_INPUT":
                    raise Unsupported("domain shader reads a tessellation factor")
                if self.stage == "ds":
                    self.patch_regs[o.indices[0][0]] = 0xF
            elif o.type == "INPUT_PRIMITIVEID":
                self.reads_primitive_id = True
            elif o.type not in ("OUTPUT_CONTROL_POINT", "OUTPUT_CONTROL_POINT_ID", "INPUT_FORK_INSTANCE_ID",
                                "INPUT_JOIN_INSTANCE_ID", "INPUT_DOMAIN_POINT"):
                raise Unsupported(f"input declaration {o.type}")
        elif self.stage == "hs" and name in ("DCL_OUTPUT", "DCL_OUTPUT_SIV"):
            o = ins.operands[0]
            reg, mask = o.indices[0][0], o.dest_mask()
            target.output_decls[reg] = {"position": False, "mask": mask}
            if target.kind == "cp":
                self.cp_output_regs[reg] = self.cp_output_regs.get(reg, 0) | mask
            elif name == "DCL_OUTPUT_SIV":
                if ins.extra not in FACTOR_NAMES:
                    raise Unsupported("patch constant system value other than a tessellation factor")
                target.factors.append((reg, (mask & -mask).bit_length() - 1, ins.extra))
            else:
                self.patch_regs[reg] = self.patch_regs.get(reg, 0) | mask
        elif name == "DCL_CONSTANT_BUFFER":
            self.constant_buffers[ins.operands[0].indices[0][0]] = ins.operands[0].indices[1][0]
        elif name == "DCL_RESOURCE":
            self.textures[ins.operands[0].indices[0][0]] = token >> 11 & 0x1F
            if t[i + (token >> 24 & 0x7F) - 1] == 0x4444:
                self.uint_textures.add(ins.operands[0].indices[0][0])
        elif name == "DCL_SAMPLER":
            self.samplers[ins.operands[0].indices[0][0]] = (token >> 11 & 0xF) == 1
        elif name == "DCL_INPUT_SGV" and ins.extra == 8 and self.stage == "vs":  # SV_InstanceID
            self.instance_id = ins.operands[0].indices[0][0]
        elif name == "DCL_INPUT_SGV" and ins.extra == 6 and self.stage == "vs":  # SV_VertexID
            self.vertex_id = ins.operands[0].indices[0][0]
        elif name == "DCL_OUTPUT" and ins.operands[0].type == "OUTPUT_COVERAGE_MASK":
            self.coverage_mask = True
        elif name == "DCL_OUTPUT" and ins.operands[0].type in DEPTH_OUTPUTS:
            self.depth_output = ins.operands[0].type
        elif name in ("DCL_INPUT", "DCL_INPUT_PS", "DCL_INPUT_SIV", "DCL_INPUT_PS_SIV"):
            self.input_decls[ins.operands[0].indices[0][0]] = {
                "interpolation": token >> 11 & 0xF if name.startswith("DCL_INPUT_PS") else 0,
                "position": name in NAMED_DECLARATIONS and ins.extra == 1, "mask": ins.operands[0].dest_mask()}
        elif name in ("DCL_OUTPUT", "DCL_OUTPUT_SIV"):
            self.output_decls[ins.operands[0].indices[0][0]] = {
                "position": name in NAMED_DECLARATIONS and ins.extra == 1, "mask": ins.operands[0].dest_mask()}
        elif name != "DCL_GLOBAL_FLAGS":
            raise Unsupported(name)


def _f(u):
    return u.view(np.float32)


def _u(f):
    return np.ascontiguousarray(f, dtype=np.float32).view(np.uint32)


TEXTURE_SIZE = 4


class Interpreter:
    """Runs a Shader on P lanes in lockstep (4 for a pixel quad in the order (0,0) (1,0) (0,1) (1,1); 1 for a vertex).

    inputs:   {register: float32 or uint32 array [P, 4]}
    constants: {register: float32 array [N, 4]}
    textures: {register: 4 floats}; a texture sampled with a comparison holds its depth in the first
    After run(): outputs {register: uint32 [P, 4]}, written {register: mask}, discarded bool [P].
    """
    MAX_ITERATIONS = 4096

    def __init__(self, shader: Shader, lanes: int, function_error=0.0, arithmetic_error=0.0, variant=0, phase=None):
        """function_error / arithmetic_error: a relative error added to every result of the functions no device
        rounds exactly (log, exp, rsq, sqrt, sin, cos) / of the operations a device may evaluate in another order or
        fused (dot products, mad, div). Running with +e and -e shows how far a correct device's result can be from
        the exact one on these inputs: a shader raising to the power 8192 multiplies its logarithm's error by 8192."""
        # variant: which of two choices to make where Direct3D leaves the result to the implementation (the bits of
        # a NaN converted to half precision, the row a coarse derivative is taken from, the unclamped level of
        # detail). A result that differs between variant 0 and 1 depends on that choice and is not compared.
        self.s, self.P, self.variant = shader, lanes, variant
        self.p = phase or shader  # the code run: the shader's, or one hull shader phase
        self.function_error, self.arithmetic_error = np.float32(function_error), np.float32(arithmetic_error)

    def _inexact(self, r, error):
        if not error:
            return r
        r = np.asarray(r, dtype=np.float32)
        return np.where(np.isfinite(r), r + error * (np.abs(r) + np.float32(1e-3)), r).astype(np.float32)

    def run(self, inputs, constants, textures, tess=None):
        """tess (hull and domain shaders): "cp_in" {register: uint32 [control points, 4]} the input patch;
        "cp_out" the hull shader's output control points (fork and join phases); "patch" {register: uint32 [4]}
        patch constants (domain shader; join phase); "domain" float32 [P, 3] the domain points; "primitive" the
        patch's primitive id; "instance" the fork or join instance; "raw" {register: uint32 array} raw buffers. In
        a control point phase lane i is output control point i. Compute shaders: below."""
        s, p, P = self.s, self.p, self.P
        self.tess = tess or {}
        # compute: tess["raw"] {t register: uint32 words}, tess["uav"] {u register: uint32 words, written in place},
        # tess["threads"] {thread id operand type: uint32 [P, 4]}; lane i is thread i of the dispatch
        self.uav_reads, self.uav_writers, self.uav_conflicts, self.uav_log = {}, {}, {}, {}
        self.racy, self.tainted, self.steps = False, {}, 0
        self.temps = np.zeros((P, max(p.temps, 1), 4), dtype=np.uint32)
        self.indexable = {r: np.zeros((P, n, 4), dtype=np.uint32) for r, n in p.indexable.items()}
        self.inputs = {r: np.ascontiguousarray(v).view(np.uint32).reshape(P, 4) for r, v in inputs.items()}
        self.constants = {r: np.ascontiguousarray(v, dtype=np.float32).view(np.uint32) for r, v in constants.items()}
        self.textures = {r: np.array(v, dtype=np.float32) for r, v in textures.items()}
        self.outputs = {r: np.zeros((P, 4), dtype=np.uint32) for r in p.output_decls}
        self.written = {r: 0 for r in p.output_decls}
        self.discarded = np.zeros(P, dtype=bool)
        self.coverage = np.full(P, 0xFFFFFFFF, dtype=np.uint32)  # oMask as last written
        self.depth = np.zeros(P, dtype=np.uint32)  # oDepth as last written (before any clamp)
        if s.instance_id is not None:  # SV_InstanceID counts from 0 in every draw
            self.inputs[s.instance_id] = np.zeros((P, 4), dtype=np.uint32)
        if s.vertex_id is not None:  # SV_VertexID: likewise (the runs draw one vertex)
            self.inputs[s.vertex_id] = np.zeros((P, 4), dtype=np.uint32)
        self.returned = np.zeros(P, dtype=bool)
        self.scopes = []
        pc, steps = 0, 0
        with np.errstate(all="ignore"):
            while pc < len(p.code):
                steps += 1
                self.steps = steps
                if steps > 1_000_000:
                    raise Unsupported("shader does not terminate on these inputs")
                pc = self._step(p.code[pc], pc)
        # a single-sample target keeps a pixel whose coverage mask has bit 0 set
        self.discarded |= (self.coverage & 1) == 0
        return self

    # ---- lanes ----
    def _active(self):
        a = ~self.returned
        for sc in self.scopes:
            a = a & sc["mask"]
        return a

    # ---- operands ----
    def _index(self, pair):
        imm, rel = pair
        if rel is None:
            return np.full(self.P, imm, dtype=np.int64)
        return imm + self._read(rel, rel.leading(1)).view(np.int32)[:, 0].astype(np.int64)

    # ---- compute: buffers ----
    def _buffer(self, o):
        """(uint32 words, is a UAV) of a t or u register operand."""
        reg = o.indices[0][0]
        if o.type == "UNORDERED_ACCESS_VIEW":
            return self.tess["uav"][reg], True
        if o.type == "RESOURCE":
            return self.tess["raw"][reg], False
        raise Unsupported(f"buffer operand {o.type}")

    def _first_word(self, ins, res, k, structured):
        """int64 [P]: the first word an access reaches (byte address / 4)."""
        if structured:
            stride = self.s.uavs[res.indices[0][0]] if res.type == "UNORDERED_ACCESS_VIEW" else \
                self.s.structured[res.indices[0][0]]
            index = self._read(ins.operands[k], ins.operands[k].leading(1))[:, 0].astype(np.int64)
            offset = self._read(ins.operands[k + 1], ins.operands[k + 1].leading(1))[:, 0].astype(np.int64)
            bytes_ = (index * stride + offset) & 0xFFFFFFFF
        else:
            bytes_ = self._read(ins.operands[k], ins.operands[k].leading(1))[:, 0].astype(np.int64)
        return bytes_ >> 2

    def _uav_read(self, reg, idx, lanes):
        """Threads run in no order Direct3D defines: a thread that reads a UAV word another thread writes (before or
        after, in the reference's order) may see another value on the device, so everything it writes from that read
        on is undefined (self.tainted: lane -> the step of its first such read)."""
        reads = self.uav_reads.setdefault(reg, {})
        writers = self.uav_writers.setdefault(reg, {})
        for lane in np.nonzero(lanes)[0]:
            lane, w = int(lane), int(idx[lane])
            if w in writers and writers[w][0] != lane:
                self._taint(lane, self.steps)
            reads.setdefault(w, {}).setdefault(lane, self.steps)

    def _taint(self, lane, step):
        self.racy = True
        self.tainted[lane] = min(self.tainted.get(lane, step), step)

    def _uav_write(self, reg, word, lane, value):
        writers = self.uav_writers.setdefault(reg, {})
        for reader, step in self.uav_reads.get(reg, {}).get(word, {}).items():
            if reader != lane:
                self._taint(reader, step)
        if word in writers and writers[word][0] != lane and writers[word][1] != value:
            self.uav_conflicts.setdefault(reg, set()).add(word)  # two threads, two values: either may stay
        writers[word] = (lane, value)
        self.uav_log.setdefault(reg, {}).setdefault(word, []).append((lane, self.steps))
        self.tess["uav"][reg][word] = value

    def undefined_words(self, reg):
        """The UAV words whose final value the device may give otherwise: written by two threads with different
        values, or by a thread after it read what another thread writes."""
        out = set(self.uav_conflicts.get(reg, ()))
        for word, log in self.uav_log.get(reg, {}).items():
            if any(lane in self.tainted and step >= self.tainted[lane] for lane, step in log):
                out.add(word)
        return out

    def _whole(self, o):
        P = self.P
        t = o.type
        if t == "TEMP":
            return self.temps[:, o.indices[0][0], :]
        if t == "INPUT" and len(o.indices) == 2 or t in ("INPUT_CONTROL_POINT", "OUTPUT_CONTROL_POINT"):
            # register indices[1] of control point indices[0]; a computed index outside the patch is undefined
            patch = self.tess["cp_out" if t == "OUTPUT_CONTROL_POINT" else "cp_in"][o.indices[1][0]]
            idx = self._index(o.indices[0])
            ok = (idx >= 0) & (idx < len(patch))
            out = np.full((P, 4), 0x7FC00000, dtype=np.uint32)
            out[ok] = patch[idx[ok]]
            return out
        if t == "INPUT":
            return self.inputs[o.indices[0][0]]
        if t == "INPUT_PATCH_CONSTANT":
            return np.tile(self.tess["patch"][o.indices[0][0]], (P, 1))
        if t in COMPUTE_INPUTS:
            return self.tess["threads"][t]
        if t == "INPUT_DOMAIN_POINT":
            d = np.zeros((P, 4), dtype=np.float32)
            d[:, :3] = self.tess["domain"]
            return d.view(np.uint32)
        if t in ("INPUT_PRIMITIVEID", "OUTPUT_CONTROL_POINT_ID", "INPUT_FORK_INSTANCE_ID", "INPUT_JOIN_INSTANCE_ID"):
            out = np.zeros((P, 4), dtype=np.uint32)
            out[:, 0] = (np.arange(P) if t == "OUTPUT_CONTROL_POINT_ID"
                         else self.tess["primitive" if t == "INPUT_PRIMITIVEID" else "instance"])
            return out
        if t == "CONSTANT_BUFFER":
            cb = self.constants[o.indices[0][0]]
            idx = self._index(o.indices[1])
            ok = (idx >= 0) & (idx < len(cb))
            out = np.zeros((P, 4), dtype=np.uint32)  # out of range reads give 0
            out[ok] = cb[idx[ok]]
            return out
        if t == "IMMEDIATE_CONSTANT_BUFFER":
            idx = self._index(o.indices[0])
            ok = (idx >= 0) & (idx < len(self.s.icb))
            out = np.zeros((P, 4), dtype=np.uint32)
            out[ok] = self.s.icb[idx[ok]]
            return out
        if t == "INDEXABLE_TEMP":
            arr = self.indexable[o.indices[0][0]]
            idx = self._index(o.indices[1])
            ok = (idx >= 0) & (idx < arr.shape[1])
            # out of range: undefined in Direct3D (the variant reads 0, so a result that depends on it isn't compared)
            out = np.full((P, 4), 0 if self.variant else 0x7FC00000, dtype=np.uint32)
            lanes = np.nonzero(ok)[0]
            out[lanes] = arr[lanes, idx[lanes]]
            return out
        raise Unsupported(f"source operand {t}")

    def _read(self, o, comps, as_float=False):
        """uint32 [P, len(comps)]: the operand's components, modifiers applied in the instruction's type."""
        if o.type == "IMMEDIATE32":
            vals = [o.immediate[c] if o.components == 4 else o.immediate[0] for c in comps]
            return np.tile(np.array(vals, dtype=np.uint32), (self.P, 1))
        v = np.ascontiguousarray(self._whole(o)[:, comps])
        if o.modifier:
            if as_float:
                f = _f(v)
                if o.modifier in (2, 3):
                    f = np.abs(f)
                if o.modifier in (1, 3):
                    f = -f
                v = _u(f)
            else:
                i = v.view(np.int32)
                if o.modifier in (2, 3):
                    i = np.abs(i)
                if o.modifier in (1, 3):
                    i = -i
                v = np.ascontiguousarray(i).view(np.uint32)
        return v

    def _src(self, ins, k, as_float=False, dest=None):
        dest = dest or ins.operands[0]
        return self._read(ins.operands[k], ins.operands[k].comps_for_mask(dest.dest_mask()), as_float)

    def _write(self, ins, dest, value):
        mask = dest.dest_mask()
        comps = [i for i in range(4) if mask >> i & 1]
        if not comps:
            return
        value = np.ascontiguousarray(value)
        if value.dtype != np.uint32:
            value = value.astype(np.float32).view(np.uint32) if value.dtype.kind == "f" else value.view(np.uint32)
        if value.ndim == 1:
            value = value.reshape(self.P, 1)
        if value.shape[1] == 1 and len(comps) > 1:
            value = np.repeat(value, len(comps), axis=1)
        if ins.saturate:
            value = _u(np.fmin(np.fmax(_f(value), np.float32(0)), np.float32(1)))
        lanes = np.nonzero(self._active())[0]
        if not len(lanes):
            return
        if dest.type == "OUTPUT_COVERAGE_MASK":  # no register index
            self.coverage[lanes] = value[lanes, 0]
            return
        if dest.type in DEPTH_OUTPUTS:
            self.depth[lanes] = value[lanes, 0]
            return
        reg = dest.indices[0][0]
        if dest.type == "TEMP":
            target = self.temps[:, reg, :]
        elif dest.type == "OUTPUT":
            target = self.outputs[reg]
            self.written[reg] |= mask
        elif dest.type == "INDEXABLE_TEMP":
            arr = self.indexable[reg]
            idx = self._index(dest.indices[1])
            for lane in lanes:
                if 0 <= idx[lane] < arr.shape[1]:
                    arr[lane, idx[lane], comps] = value[lane]
            return
        else:
            raise Unsupported(f"destination operand {dest.type}")
        for n, c in enumerate(comps):
            target[lanes, c] = value[lanes, n]

    def _condition(self, ins, k=0):
        o = ins.operands[k]
        v = self._read(o, o.leading(1))[:, 0]
        return (v != 0) if ins.nonzero else (v == 0)

    def _texture(self, ins, k, dest):
        o = ins.operands[k]
        colour = _u(self.textures[o.indices[0][0]])
        return np.tile(colour[o.comps_for_mask(dest.dest_mask())], (self.P, 1))

    def _half_toward_zero(self, a):
        """Direct3D's float32 -> float16 conversion: rounding toward zero (its data conversion rules), so a finite
        value never becomes infinity (past 65504 it is 65504); a float32 denormal is flushed to a signed zero first;
        a NaN becomes some half NaN (a variant). The half bits, as uint32."""
        a = np.where(np.abs(a) < np.float32(2.0 ** -126), np.copysign(np.float32(0), a), a).astype(np.float32)
        magnitude = np.abs(a).astype(np.float64)
        with np.errstate(all="ignore"):
            nearest = np.minimum(magnitude, 65504.0).astype(np.float16)  # round to nearest even...
            bits = nearest.view(np.uint16).astype(np.uint32)
            bits = np.where(nearest.astype(np.float64) > magnitude, bits - 1, bits)  # ...then back down a step if above
        bits = np.where(np.isinf(a), np.uint32(0x7C00), bits)
        bits = np.where(np.isnan(a), np.uint32(0x7FFF if self.variant else 0x7E00), bits)
        sign = np.where(np.signbit(a) & ~np.isnan(a), np.uint32(0x8000), np.uint32(0))
        return (bits | sign).astype(np.uint32)

    # ---- one instruction ----
    def _step(self, ins, pc):
        n, ops = ins.name, ins.operands
        P = self.P
        f32 = np.float32
        # control flow
        if n == "IF":
            cond = self._condition(ins)
            self.scopes.append({"kind": "if", "cond": cond, "mask": cond})
            return pc + 1
        if n == "ELSE":
            sc = self.scopes[-1]
            sc["mask"] = ~sc["cond"]
            return pc + 1
        if n == "ENDIF":
            self.scopes.pop()
            return pc + 1
        if n == "LOOP":
            self.scopes.append({"kind": "loop", "start": pc, "alive": np.ones(P, dtype=bool),
                                "mask": np.ones(P, dtype=bool), "iterations": 0})
            return pc + 1
        if n == "ENDLOOP":
            sc = self.scopes[-1]
            sc["mask"] = sc["alive"].copy()
            sc["iterations"] += 1
            outer = ~self.returned
            for other in self.scopes[:-1]:
                outer = outer & other["mask"]
            if (sc["alive"] & outer).any():
                if sc["iterations"] > self.MAX_ITERATIONS:
                    raise Unsupported("loop does not terminate on these inputs")
                return sc["start"] + 1
            self.scopes.pop()
            return pc + 1
        if n in ("BREAK", "BREAKC", "CONTINUE", "CONTINUEC"):
            hit = self._active()
            if n.endswith("C"):
                hit = hit & self._condition(ins)
            loop = next(sc for sc in reversed(self.scopes) if sc["kind"] == "loop")
            if n.startswith("BREAK"):
                loop["alive"] = loop["alive"] & ~hit
            loop["mask"] = loop["mask"] & ~hit
            return pc + 1
        if n in ("RET", "RETC"):
            hit = self._active()
            if n == "RETC":
                hit = hit & self._condition(ins)
            self.returned |= hit
            return pc + 1
        if n == "DISCARD":
            self.discarded |= self._active() & self._condition(ins)
            return pc + 1
        if n == "NOP":
            return pc + 1

        d = ops[0]
        if n in ("ADD", "MUL", "DIV", "MIN", "MAX"):
            a, b = _f(self._src(ins, 1, True)), _f(self._src(ins, 2, True))
            r = {"ADD": lambda: a + b, "MUL": lambda: a * b, "DIV": lambda: a / b, "MIN": lambda: np.fmin(a, b),
                 "MAX": lambda: np.fmax(a, b)}[n]()
            self._write(ins, d, self._inexact(r, self.arithmetic_error) if n == "DIV" else r)
        elif n == "MAD":
            a, b, c = (_f(self._src(ins, k, True)) for k in (1, 2, 3))
            self._write(ins, d, self._inexact((a * b).astype(f32) + c, self.arithmetic_error))
        elif n in ("DP2", "DP3", "DP4"):
            w = int(n[2])
            a, b = _f(self._read(ops[1], ops[1].leading(w), True)), _f(self._read(ops[2], ops[2].leading(w), True))
            acc = (a[:, 0] * b[:, 0]).astype(f32)
            for k in range(1, w):
                acc = (acc + (a[:, k] * b[:, k]).astype(f32)).astype(f32)
            self._write(ins, d, self._inexact(acc, self.arithmetic_error).reshape(P, 1))
        elif n in ("SQRT", "RSQ", "RCP", "EXP", "LOG", "FRC", "ROUND_NE", "ROUND_NI", "ROUND_PI", "ROUND_Z"):
            a = _f(self._src(ins, 1, True))
            # rcp: Direct3D allows 1 ULP, like div (rcp(+-0) = +-inf, rcp(+-inf) = +-0)
            r = {"SQRT": lambda: np.sqrt(a), "RSQ": lambda: f32(1) / np.sqrt(a), "RCP": lambda: f32(1) / a,
                 "EXP": lambda: np.exp2(a),
                 "LOG": lambda: np.log2(a), "FRC": lambda: a - np.floor(a), "ROUND_NE": lambda: np.rint(a),
                 "ROUND_NI": lambda: np.floor(a), "ROUND_PI": lambda: np.ceil(a), "ROUND_Z": lambda: np.trunc(a)}[n]()
            inexact = n in ("SQRT", "RSQ", "EXP", "LOG")
            if n == "RCP":
                self._write(ins, d, self._inexact(r.astype(f32), self.arithmetic_error))
            else:
                self._write(ins, d, self._inexact(r.astype(f32), self.function_error) if inexact else r.astype(f32))
        elif n in ("DERIV_RTX", "DERIV_RTY"):
            if P != 4:
                raise Unsupported("derivative outside a pixel quad")
            a = _f(self._src(ins, 1, True))
            r = np.empty_like(a)
            if n == "DERIV_RTX":
                r[0] = r[1] = a[1] - a[0]
                r[2] = r[3] = a[3] - a[2]
            else:
                r[0] = r[2] = a[2] - a[0]
                r[1] = r[3] = a[3] - a[1]
            self._write(ins, d, r)
        elif n in ("DERIV_RTX_FINE", "DERIV_RTY_FINE"):
            if P != 4:
                raise Unsupported("derivative outside a pixel quad")
            a = _f(self._src(ins, 1, True))
            r = np.empty_like(a)
            if n == "DERIV_RTX_FINE":
                r[0] = r[1] = a[1] - a[0]
                r[2] = r[3] = a[3] - a[2]
            else:
                r[0] = r[2] = a[2] - a[0]
                r[1] = r[3] = a[3] - a[1]
            self._write(ins, d, r)
        elif n in ("DERIV_RTX_COARSE", "DERIV_RTY_COARSE"):
            # One difference for the whole quad, from a row (column) the implementation chooses.
            if P != 4:
                raise Unsupported("derivative outside a pixel quad")
            a = _f(self._src(ins, 1, True))
            first, second = (a[1] - a[0], a[3] - a[2]) if n == "DERIV_RTX_COARSE" else (a[2] - a[0], a[3] - a[1])
            self._write(ins, d, np.tile(second if self.variant else first, (4, 1)).astype(np.float32))
        elif n == "LOD":
            # x: the clamped level of detail (0: the test textures have one mip); y: the unclamped one, the
            # implementation's own arithmetic on the derivatives (a variant); z, w: 0
            row = np.array([0.0, 7.5 if self.variant else -7.5, 0.0, 0.0], dtype=np.float32)
            o = ops[2]
            self._write(ins, d, np.tile(row[o.comps_for_mask(d.dest_mask())], (P, 1)))
        elif n == "SINCOS":
            for which, fn in ((0, np.sin), (1, np.cos)):
                if ops[which].dest_mask():
                    r = fn(_f(self._src(ins, 2, True, ops[which]))).astype(f32)
                    self._write(ins, ops[which], self._inexact(r, self.function_error))
        elif n in ("LT", "GE", "EQ", "NE"):
            a, b = _f(self._src(ins, 1, True)), _f(self._src(ins, 2, True))
            r = {"LT": a < b, "GE": a >= b, "EQ": a == b, "NE": a != b}[n]
            self._write(ins, d, np.where(r, np.uint32(0xFFFFFFFF), np.uint32(0)).astype(np.uint32))
        elif n in ("IEQ", "INE", "IGE", "ILT", "ULT", "UGE"):
            a, b = self._src(ins, 1), self._src(ins, 2)
            if n in ("IGE", "ILT"):
                a, b = a.view(np.int32), b.view(np.int32)
            r = {"IEQ": a == b, "INE": a != b, "IGE": a >= b, "ILT": a < b, "ULT": a < b, "UGE": a >= b}[n]
            self._write(ins, d, np.where(r, np.uint32(0xFFFFFFFF), np.uint32(0)).astype(np.uint32))
        elif n == "MOV":
            self._write(ins, d, self._src(ins, 1, True))
        elif n == "MOVC":
            c = self._src(ins, 1)
            self._write(ins, d, np.where(c != 0, self._src(ins, 2, True), self._src(ins, 3, True)))
        elif n in ("AND", "OR", "XOR", "IADD", "UMIN", "UMAX"):
            a, b = self._src(ins, 1), self._src(ins, 2)
            r = {"AND": lambda: a & b, "OR": lambda: a | b, "XOR": lambda: a ^ b, "IADD": lambda: a + b,
                 "UMIN": lambda: np.minimum(a, b), "UMAX": lambda: np.maximum(a, b)}[n]()
            self._write(ins, d, r.astype(np.uint32))
        elif n in ("IMIN", "IMAX"):
            a, b = self._src(ins, 1).view(np.int32), self._src(ins, 2).view(np.int32)
            self._write(ins, d, (np.minimum(a, b) if n == "IMIN" else np.maximum(a, b)).view(np.uint32))
        elif n == "NOT":
            self._write(ins, d, ~self._src(ins, 1))
        elif n == "INEG":
            self._write(ins, d, (-self._src(ins, 1).view(np.int32)).view(np.uint32))
        elif n in ("ISHL", "ISHR", "USHR"):
            a, b = self._src(ins, 1), self._src(ins, 2) & np.uint32(31)
            if n == "ISHL":
                r = a << b
            elif n == "USHR":
                r = a >> b
            else:
                r = (a.view(np.int32) >> b.view(np.int32)).view(np.uint32)
            self._write(ins, d, r.astype(np.uint32))
        elif n == "IMUL":
            if ops[0].dest_mask():
                raise Unsupported("imul with a high result")
            if ops[1].dest_mask():
                self._write(ins, ops[1], (self._src(ins, 2, dest=ops[1]) * self._src(ins, 3, dest=ops[1])).astype(np.uint32))
        elif n == "IMAD":
            self._write(ins, d, (self._src(ins, 1) * self._src(ins, 2) + self._src(ins, 3)).astype(np.uint32))
        elif n == "ITOF":
            self._write(ins, d, self._src(ins, 1).view(np.int32).astype(f32))
        elif n == "UTOF":
            self._write(ins, d, self._src(ins, 1).astype(f32))
        elif n in ("LD_RAW", "LD_STRUCTURED"):
            # the words at address / 4 + c, c the resource swizzle's component for each written component; a word
            # past the buffer's end reads 0. Structured: address = index * stride + byte offset (two operands)
            res = ops[3] if n == "LD_STRUCTURED" else ops[2]
            buf, uav = self._buffer(res)
            base = self._first_word(ins, res, 1, n == "LD_STRUCTURED")
            comps = res.comps_for_mask(d.dest_mask())
            r = np.zeros((P, len(comps)), dtype=np.uint32)
            lanes = self._active()
            for k, c in enumerate(comps):
                idx = base + c
                ok = idx < len(buf)
                r[ok, k] = buf[idx[ok]]
                if uav:
                    self._uav_read(res.indices[0][0], idx, ok & lanes)
            self._write(ins, d, r)
        elif n in ("STORE_RAW", "STORE_STRUCTURED"):
            # word address / 4 + i for each component i in the mask, the value's components in order; a word past
            # the end is not written. Two threads writing different values to one word: the order is the device's
            buf, uav = self._buffer(d)
            if not uav:
                raise Unsupported("a store to a buffer that isn't a UAV")
            structured = n == "STORE_STRUCTURED"
            base = self._first_word(ins, d, 1, structured)
            value = self._src(ins, 3 if structured else 2)
            reg, lanes = d.indices[0][0], np.nonzero(self._active())[0]
            for k, i in enumerate(c for c in range(4) if d.dest_mask() >> c & 1):
                idx = base + i
                for lane in lanes:
                    if idx[lane] < len(buf):
                        self._uav_write(reg, int(idx[lane]), int(lane), value[lane, k])
        elif n == "UDIV":
            # quotient and remainder; by 0 both are 0xFFFFFFFF
            results = []
            for k in (0, 1):
                if ops[k].dest_mask():
                    a = self._src(ins, 2, dest=ops[k]).astype(np.uint64)
                    b = self._src(ins, 3, dest=ops[k]).astype(np.uint64)
                    safe = np.where(b == 0, 1, b)
                    results.append((ops[k], np.where(b == 0, 0xFFFFFFFF, a // safe if k == 0 else a % safe)))
            for dest, r in results:  # both read before either is written
                self._write(ins, dest, r.astype(np.uint32))
        elif n == "FTOU":
            a = _f(self._src(ins, 1, True)).astype(np.float64)
            r = np.where(np.isnan(a), 0, np.clip(np.trunc(a), 0.0, 4294967295.0)).astype(np.uint64)
            self._write(ins, d, r.astype(np.uint32))
        elif n == "BFI":
            w, o = self._src(ins, 1) & np.uint32(31), self._src(ins, 2) & np.uint32(31)
            mask = (((np.uint64(1) << w.astype(np.uint64)) - np.uint64(1)) << o.astype(np.uint64)) & np.uint64(0xFFFFFFFF)
            insert = (self._src(ins, 3).astype(np.uint64) << o.astype(np.uint64)) & mask
            r = insert | (self._src(ins, 4).astype(np.uint64) & ~mask & np.uint64(0xFFFFFFFF))
            self._write(ins, d, r.astype(np.uint32))
        elif n == "UBFE":
            w, o = self._src(ins, 1) & np.uint32(31), self._src(ins, 2) & np.uint32(31)
            x = self._src(ins, 3).astype(np.uint64)
            total = w.astype(np.uint64) + o.astype(np.uint64)
            inside = ((x << (np.uint64(32) - total) % np.uint64(64)) & np.uint64(0xFFFFFFFF)) >> (np.uint64(32) - w.astype(np.uint64)) % np.uint64(64)
            r = np.where(w == 0, np.uint64(0), np.where(total < 32, inside, x >> o.astype(np.uint64)))
            self._write(ins, d, r.astype(np.uint32))
        elif n == "F32TOF16":
            # the half-precision bits, round to nearest even, in the low 16 bits
            self._write(ins, d, self._half_toward_zero(_f(self._src(ins, 1, True))))
        elif n == "F16TOF32":
            a = (self._src(ins, 1) & np.uint32(0xFFFF)).astype(np.uint16)
            self._write(ins, d, a.view(np.float16).astype(np.float32))
        elif n == "FTOI":
            a = _f(self._src(ins, 1, True)).astype(np.float64)
            r = np.where(np.isnan(a), 0, np.clip(np.trunc(a), -2147483648.0, 2147483647.0)).astype(np.int64)
            self._write(ins, d, r.astype(np.int32).view(np.uint32))
        elif n in ("SAMPLE", "SAMPLE_B", "SAMPLE_L", "SAMPLE_D"):
            self._write(ins, d, self._texture(ins, 2, d))
        elif n == "RESINFO":
            # width, height, depth or layers, mips of the runs' textures (4 texels a side, 4 layers, one mip); a mip
            # past the last has no size
            dim, how = self.s.textures[ops[2].indices[0][0]], ins.token >> 11 & 3
            mip = self._read(ops[1], ops[1].leading(1))[:, 0]
            size = np.array([TEXTURE_SIZE, TEXTURE_SIZE, TEXTURE_SIZE if dim in (5, 8) else 0, 1], dtype=np.uint32)
            value = np.tile(size, (P, 1))
            value[mip != 0, :3] = 0
            if how != 2:
                value = value.astype(f32)
                if how == 1:
                    sizes = 3 if dim == 5 else 2
                    value[:, :sizes] = f32(1) / value[:, :sizes]
                value = value.view(np.uint32)
            self._write(ins, d, value[:, ops[2].comps_for_mask(d.dest_mask())])
        elif n == "GATHER4":
            # the sampler operand's component of four texels; every texel is the texture's one colour
            colour = _u(self.textures[ops[2].indices[0][0]])
            c = ops[3].leading(1)[0]
            self._write(ins, d, np.full((P, len(ops[2].comps_for_mask(d.dest_mask()))), colour[c], dtype=np.uint32))
        elif n in ("LD", "LD_MS"):
            dims = 3 if self.s.textures[ops[2].indices[0][0]] in (5, 8) else 2  # 3D; 2D array (4 layers)
            address = self._read(ops[1], ops[1].leading(4)).view(np.int32)
            inside = ((address[:, :dims] >= 0) & (address[:, :dims] < TEXTURE_SIZE)).all(axis=1)
            if n == "LD":
                inside &= address[:, 3] == 0  # the mip level
            else:
                sample = self._read(ops[3], ops[3].leading(1)).view(np.int32)[:, 0]
                inside &= (sample >= 0) & (sample < 4)
            value = self._texture(ins, 2, d)
            value[~inside] = np.uint32(0x7FC00000)
            self._write(ins, d, value)
        elif n in ("SAMPLE_C", "SAMPLE_C_LZ"):
            depth = self.textures[ops[2].indices[0][0]][0]
            ref = _f(self._read(ops[4], ops[4].leading(1), True))[:, 0]
            self._write(ins, d, np.where(ref <= depth, f32(1), f32(0)).astype(f32).reshape(P, 1))
        else:
            raise Unsupported(n)
        return pc + 1
