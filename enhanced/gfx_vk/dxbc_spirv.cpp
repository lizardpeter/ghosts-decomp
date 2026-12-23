// enhanced/gfx_vk/dxbc_spirv.cpp: shader model 4 and 5 bytecode to SPIR-V 1.6 (enhanced/include/enhanced/gfx_vk/dxbc_spirv.h).
//
// Taken from lizardpeter/black-ops-2-decomp (shader model 4: vs_4_0, ps_4_0) and extended to what Ghosts' technique
// sets use, measured on the Store zones (tools/shaders/census.py, docs/vulkan.md "Shaders"): vs_5_0, ps_5_0, hs_5_0 and
// ds_5_0; 2D / 2D array / 2DMS / 3D / cube float textures, raw buffers, default and comparison samplers, constant
// buffers, one immediate constant buffer, indexable temps, if / loop. And cs_5_0, for the game's compute shaders (GPU
// skinning and subdivision, docs/vulkan.md): raw and structured buffers read and written, thread group shared memory,
// the thread ids, barriers and atomics. Everything in that set is compiled exactly; anything outside it is an error
// naming the instruction, never a guess.
//
// Register model. Shader model 4 registers are untyped 4 x 32-bit: instructions say how to read them. Temps are
// uint vectors here and each read is a bitcast to the instruction's type, so integer bit patterns never pass through
// a float value. Inputs, outputs and constant buffers have the type their declaration or signature gives them.
//
// Semantics kept from Direct3D:
// - min / max return the other operand for a NaN, saturate of a NaN is 0 (NMin, NMax, NClamp);
// - ftoi saturates and gives 0 for a NaN; shift counts use their low five bits;
// - comparisons give all ones or zero; ne is true for a NaN;
// - discard keeps the invocation running for its derivatives (OpDemoteToHelperInvocation);
// - a pixel shader's position input has w, not 1 / w;
// - vertex shader arithmetic is NoContraction and the position Invariant, so the passes that draw the same geometry
//   with different shaders (depth prepass, lit, shadow) produce the same depth.
// Clip space needs no change: z is 0 to 1 in both; the renderer flips y with a negative viewport height.
//
// Like the rest of enhanced/gfx_vk, not linked into the game until switch-over (docs/vulkan.md); tests/vulkan builds it
// for the host and compiles it for Windows with the reconstruction's flags.
#include "enhanced/gfx_vk/dxbc_spirv.h"

#include <string.h>

namespace gfxvk {
namespace {

typedef uint32_t u32;
typedef uint8_t u8;

// ---- SPIR-V ----
enum : u32
{
	OpExtInstImport = 11, OpExtInst = 12, OpMemoryModel = 14, OpEntryPoint = 15, OpExecutionMode = 16,
	OpCapability = 17, OpTypeVoid = 19, OpTypeBool = 20, OpTypeInt = 21, OpTypeFloat = 22, OpTypeVector = 23,
	OpTypeImage = 25, OpTypeSampler = 26, OpTypeSampledImage = 27, OpTypeArray = 28, OpTypeStruct = 30,
	OpTypePointer = 32, OpTypeFunction = 33, OpConstant = 43, OpConstantComposite = 44, OpFunction = 54,
	OpFunctionEnd = 56, OpVariable = 59, OpLoad = 61, OpStore = 62, OpAccessChain = 65, OpDecorate = 71,
	OpMemberDecorate = 72, OpVectorShuffle = 79, OpCompositeConstruct = 80, OpCompositeExtract = 81,
	OpCompositeInsert = 82, OpSampledImage = 86, OpImageSampleImplicitLod = 87, OpImageSampleExplicitLod = 88,
	OpImageSampleDrefImplicitLod = 89, OpImageSampleDrefExplicitLod = 90, OpImageFetch = 95, OpImageGather = 96, OpConvertFToS = 110,
	OpConvertSToF = 111, OpConvertUToF = 112, OpBitcast = 124, OpSNegate = 126, OpFNegate = 127, OpIAdd = 128,
	OpFAdd = 129, OpIMul = 132, OpFMul = 133, OpFDiv = 136, OpDot = 148, OpIsNan = 156, OpSelect = 169,
	OpIEqual = 170, OpINotEqual = 171, OpUGreaterThanEqual = 174, OpSGreaterThanEqual = 175, OpULessThan = 176,
	OpSLessThan = 177, OpFOrdEqual = 180, OpFUnordNotEqual = 183, OpFOrdLessThan = 184,
	OpFOrdGreaterThanEqual = 190, OpShiftRightLogical = 194, OpShiftRightArithmetic = 195,
	OpShiftLeftLogical = 196, OpBitwiseOr = 197, OpBitwiseXor = 198, OpBitwiseAnd = 199, OpNot = 200, OpDPdx = 207,
	OpDPdy = 208, OpLoopMerge = 246, OpSelectionMerge = 247, OpLabel = 248, OpBranch = 249,
	OpBranchConditional = 250, OpReturn = 253, OpDemoteToHelperInvocation = 5380,
	OpImageQuerySizeLod = 103, OpImageQueryLod = 105, OpImageQueryLevels = 106, OpConvertFToU = 109, OpISub = 130, OpDPdxFine = 210, OpDPdyFine = 211,
	OpDPdxCoarse = 213, OpDPdyCoarse = 214,
	OpFunctionCall = 57, OpFOrdGreaterThan = 186, OpControlBarrier = 224, OpArrayLength = 68,
	OpTypeRuntimeArray = 29, OpFunctionParameter = 55,
	// compute
	OpUDiv = 134, OpUMod = 137, OpUMulExtended = 151, OpBitReverse = 204, OpBitCount = 205, OpMemoryBarrier = 225,
	OpAtomicExchange = 229, OpAtomicCompareExchange = 230, OpAtomicIAdd = 234, OpAtomicSMin = 236,
	OpAtomicUMin = 237, OpAtomicSMax = 238, OpAtomicUMax = 239, OpAtomicAnd = 240, OpAtomicOr = 241,
	OpAtomicXor = 242,
};
enum : u32
{
	GlslRoundEven = 2, GlslTrunc = 3, GlslFAbs = 4, GlslSAbs = 5, GlslFloor = 8, GlslCeil = 9, GlslFract = 10,
	GlslSin = 13, GlslCos = 14, GlslExp2 = 29, GlslLog2 = 30, GlslSqrt = 31, GlslInverseSqrt = 32, GlslUMin = 38,
	GlslSMin = 39, GlslUMax = 41, GlslSMax = 42, GlslPackHalf2x16 = 58, GlslUnpackHalf2x16 = 62, GlslNMin = 79,
	GlslNMax = 80, GlslNClamp = 81, GlslFindILsb = 73, GlslFindSMsb = 74, GlslFindUMsb = 75,
};
enum : u32
{
	DecBlock = 2, DecArrayStride = 6, DecBuiltIn = 11, DecNoPerspective = 13, DecFlat = 14, DecCentroid = 16,
	DecSample = 17, DecInvariant = 18, DecLocation = 30, DecBinding = 33, DecDescriptorSet = 34, DecOffset = 35,
	DecNoContraction = 42, DecPatch = 15, DecNonWritable = 24, DecCoherent = 23,
};
enum : u32
{
	ScUniformConstant = 0, ScInput = 1, ScUniform = 2, ScOutput = 3, ScWorkgroup = 4, ScPrivate = 6, ScFunction = 7,
	ScStorageBuffer = 12,
};
enum : u32
{
	BuiltInPosition = 0, BuiltInFragCoord = 15, BuiltInSampleMask = 20, BuiltInFragDepth = 22, BuiltInInstanceIndex = 43,
	BuiltInVertexIndex = 42, BuiltInBaseVertex = 4424, BuiltInBaseInstance = 4425, BuiltInPrimitiveId = 7, BuiltInInvocationId = 8, BuiltInTessLevelOuter = 11,
	BuiltInTessLevelInner = 12, BuiltInTessCoord = 13, BuiltInWorkgroupId = 26, BuiltInLocalInvocationId = 27,
	BuiltInGlobalInvocationId = 28, BuiltInLocalInvocationIndex = 29,
};
// execution models and the tessellation execution modes
enum : u32 { ExecVertex = 0, ExecTessControl = 1, ExecTessEvaluation = 2, ExecFragment = 4, ExecGLCompute = 5 };
enum : u32
{
	ModeSpacingEqual = 1, ModeSpacingFractionalEven = 2, ModeSpacingFractionalOdd = 3, ModeVertexOrderCw = 4,
	ModeVertexOrderCcw = 5, ModeOriginUpperLeft = 7, ModePointMode = 10, ModeDepthReplacing = 12, ModeDepthGreater = 14, ModeDepthLess = 15, ModeTriangles = 22, ModeQuads = 24,
	ModeIsolines = 25, ModeOutputVertices = 26, ModeLocalSize = 17,
};
// SPIR-V scopes and memory semantics (compute)
enum : u32 { ScopeDevice = 1, ScopeWorkgroup = 2 };
enum : u32 { SemAcquireRelease = 0x8, SemUniformMemory = 0x40, SemWorkgroupMemory = 0x100 };
enum : u32 { ImgBias = 1, ImgLod = 2, ImgGrad = 4, ImgConstOffset = 8, ImgSample = 0x40 };

// ---- shader model 4 ----
enum : u32
{
	OP_ADD = 0, OP_AND = 1, OP_BREAK = 2, OP_BREAKC = 3, OP_CONTINUE = 7, OP_CONTINUEC = 8, OP_DERIV_RTX = 11,
	OP_DERIV_RTY = 12, OP_DISCARD = 13, OP_DIV = 14, OP_DP2 = 15, OP_DP3 = 16, OP_DP4 = 17, OP_ELSE = 18,
	OP_ENDIF = 21, OP_ENDLOOP = 22, OP_EQ = 24, OP_EXP = 25, OP_FRC = 26, OP_FTOI = 27, OP_GE = 29, OP_IADD = 30,
	OP_IF = 31, OP_IEQ = 32, OP_IGE = 33, OP_ILT = 34, OP_IMAD = 35, OP_IMAX = 36, OP_IMIN = 37, OP_IMUL = 38,
	OP_INE = 39, OP_INEG = 40, OP_ISHL = 41, OP_ISHR = 42, OP_ITOF = 43, OP_LD = 45, OP_LD_MS = 46, OP_LOG = 47,
	OP_LOOP = 48, OP_LT = 49, OP_MAD = 50, OP_MIN = 51, OP_MAX = 52, OP_CUSTOMDATA = 53, OP_MOV = 54,
	OP_MOVC = 55, OP_MUL = 56, OP_NE = 57, OP_NOP = 58, OP_NOT = 59, OP_OR = 60, OP_RESINFO = 61, OP_RET = 62, OP_RETC = 63,
	OP_ROUND_NE = 64, OP_ROUND_NI = 65, OP_ROUND_PI = 66, OP_ROUND_Z = 67, OP_RSQ = 68, OP_SAMPLE = 69,
	OP_SAMPLE_C = 70, OP_SAMPLE_C_LZ = 71, OP_SAMPLE_L = 72, OP_SAMPLE_D = 73, OP_SAMPLE_B = 74, OP_SQRT = 75,
	OP_SINCOS = 77, OP_ULT = 79, OP_UGE = 80, OP_UMAX = 83, OP_UMIN = 84, OP_USHR = 85, OP_UTOF = 86,
	OP_XOR = 87, OP_DCL_RESOURCE = 88, OP_DCL_CONSTANT_BUFFER = 89, OP_DCL_SAMPLER = 90, OP_DCL_INPUT = 95,
	OP_DCL_INPUT_SGV = 96, OP_DCL_INPUT_SIV = 97, OP_DCL_INPUT_PS = 98, OP_DCL_INPUT_PS_SGV = 99,
	OP_DCL_INPUT_PS_SIV = 100, OP_DCL_OUTPUT = 101, OP_DCL_OUTPUT_SGV = 102, OP_DCL_OUTPUT_SIV = 103,
	OP_DCL_TEMPS = 104, OP_DCL_INDEXABLE_TEMP = 105, OP_DCL_GLOBAL_FLAGS = 106,
	// shader model 4.1 and 5 (Ghosts)
	OP_FTOU = 28, OP_LOD = 108, OP_GATHER4 = 109, OP_DERIV_RTX_COARSE = 122, OP_DERIV_RTX_FINE = 123, OP_DERIV_RTY_COARSE = 124,
	OP_DERIV_RTY_FINE = 125, OP_RCP = 129, OP_F32TOF16 = 130, OP_F16TOF32 = 131, OP_UBFE = 138, OP_BFI = 140,
	// hull and domain shaders
	OP_HS_DECLS = 113, OP_HS_CONTROL_POINT_PHASE = 114, OP_HS_FORK_PHASE = 115, OP_HS_JOIN_PHASE = 116,
	OP_DCL_INPUT_CONTROL_POINT_COUNT = 147, OP_DCL_OUTPUT_CONTROL_POINT_COUNT = 148, OP_DCL_TESS_DOMAIN = 149,
	OP_DCL_TESS_PARTITIONING = 150, OP_DCL_TESS_OUTPUT_PRIMITIVE = 151, OP_DCL_HS_MAX_TESSFACTOR = 152,
	OP_DCL_HS_FORK_PHASE_INSTANCE_COUNT = 153, OP_DCL_HS_JOIN_PHASE_INSTANCE_COUNT = 154,
	OP_DCL_RESOURCE_RAW = 161, OP_LD_RAW = 165,
	// compute shaders
	OP_UDIV = 78, OP_UMUL = 81, OP_UMAD = 82, OP_BUFINFO = 121, OP_COUNTBITS = 134, OP_FIRSTBIT_HI = 135,
	OP_FIRSTBIT_LO = 136, OP_FIRSTBIT_SHI = 137, OP_IBFE = 139, OP_BFREV = 141,
	OP_DCL_THREAD_GROUP = 155, OP_DCL_UAV_TYPED = 156, OP_DCL_UAV_RAW = 157, OP_DCL_UAV_STRUCTURED = 158,
	OP_DCL_TGSM_RAW = 159, OP_DCL_TGSM_STRUCTURED = 160, OP_DCL_RESOURCE_STRUCTURED = 162,
	OP_LD_UAV_TYPED = 163, OP_STORE_UAV_TYPED = 164, OP_STORE_RAW = 166, OP_LD_STRUCTURED = 167,
	OP_STORE_STRUCTURED = 168, OP_ATOMIC_AND = 169, OP_ATOMIC_UMIN = 177, OP_IMM_ATOMIC_ALLOC = 178,
	OP_IMM_ATOMIC_CONSUME = 179, OP_IMM_ATOMIC_IADD = 180, OP_IMM_ATOMIC_UMIN = 189, OP_SYNC = 190,
};
enum : u32
{
	OT_TEMP = 0, OT_INPUT = 1, OT_OUTPUT = 2, OT_INDEXABLE_TEMP = 3, OT_IMMEDIATE32 = 4, OT_SAMPLER = 6,
	OT_RESOURCE = 7, OT_CONSTANT_BUFFER = 8, OT_IMMEDIATE_CONSTANT_BUFFER = 9, OT_NULL = 13,
	OT_OUTPUT_DEPTH = 12, OT_OUTPUT_COVERAGE_MASK = 15, OT_OUTPUT_DEPTH_GREATER_EQUAL = 38,
	OT_OUTPUT_DEPTH_LESS_EQUAL = 39,
	OT_INPUT_PRIMITIVEID = 11, OT_OUTPUT_CONTROL_POINT_ID = 22, OT_INPUT_FORK_INSTANCE_ID = 23,
	OT_INPUT_JOIN_INSTANCE_ID = 24, OT_INPUT_CONTROL_POINT = 25, OT_OUTPUT_CONTROL_POINT = 26,
	OT_INPUT_PATCH_CONSTANT = 27, OT_INPUT_DOMAIN_POINT = 28,
	OT_UNORDERED_ACCESS_VIEW = 30, OT_THREAD_GROUP_SHARED_MEMORY = 31, OT_INPUT_THREAD_ID = 32,
	OT_INPUT_THREAD_GROUP_ID = 33, OT_INPUT_THREAD_ID_IN_GROUP = 34, OT_INPUT_THREAD_ID_IN_GROUP_FLATTENED = 35,
};
enum : u32 { SEL_MASK = 0, SEL_SWIZZLE = 1, SEL_SELECT1 = 2 };
enum : u32 { MOD_NONE = 0, MOD_NEG = 1, MOD_ABS = 2, MOD_ABSNEG = 3 };
enum : u32
{
	NAME_POSITION = 1, NAME_VERTEX_ID = 6, NAME_INSTANCE_ID = 8,
	// tessellation factors (D3D11_SB_NAME): quad edges u=0, v=0, u=1, v=1, inside u, v; triangle edges u=0, v=0,
	// w=0, inside; line detail, density
	NAME_FINAL_QUAD_U_EQ_0_EDGE = 11, NAME_FINAL_LINE_DENSITY = 22,
};
enum : u32 { CUSTOMDATA_IMMEDIATE_CONSTANT_BUFFER = 3 };
enum { MAX_OPERANDS = 8, MAX_TEMPS = 64, MAX_INDEXABLE = 8, MAX_NEST = 64 };

enum BaseType : u8 { T_FLOAT, T_UINT, T_INT, T_BOOL };

struct Operand
{
	u8 type, components, selection, modifier;
	u8 mask;      // SEL_MASK
	u8 swizzle[4];  // SEL_SWIZZLE; [0] for SEL_SELECT1
	u8 dimension;
	struct
	{
		u32 immediate;
		int relative;  // index into Instruction::relatives, or -1
	} index[3];
	u32 immediate[4];
};

struct Instruction
{
	u32 opcode, token, offset;
	bool saturate, testNonZero;
	bool hasOffsets;
	int texelOffset[3];
	u32 operandCount;
	Operand operands[MAX_OPERANDS];
	u32 relativeCount;
	Operand relatives[4];
};

struct Value
{
	u32 id;
	BaseType type;
	u8 count;
};

struct Words
{
	Arena *arena;
	bool *failed;
	u32 *data;
	u32 count, capacity;
};

void *ArenaAlloc(Arena &arena, size_t bytes)
{
	const size_t at = (arena.used + 7) & ~size_t(7);
	if (at > arena.size || bytes > arena.size - at)
		return nullptr;
	arena.used = at + bytes;
	return arena.base + at;
}

void Push(Words &w, u32 word)
{
	if (w.count == w.capacity)
	{
		const u32 capacity = w.capacity ? w.capacity * 2 : 256;
		u32 *data = static_cast<u32 *>(ArenaAlloc(*w.arena, size_t(capacity) * 4));
		if (!data)
		{
			*w.failed = true;
			return;
		}
		if (w.count)
			memcpy(data, w.data, size_t(w.count) * 4);
		w.data = data;
		w.capacity = capacity;
	}
	w.data[w.count++] = word;
}

template <class... Args> void Emit(Words &w, u32 opcode, Args... args)
{
	const u32 words[] = {0u, u32(args)...};
	const u32 count = u32(sizeof...(args)) + 1;
	Push(w, (count << 16) | opcode);
	for (u32 i = 1; i < count; ++i)
		Push(w, words[i]);
}

struct Scope
{
	enum Kind : u8 { IF, LOOP } kind;
	bool hasElse;
	u32 elseLabel, mergeLabel;      // IF
	u32 headerLabel, continueLabel;  // LOOP (merge in mergeLabel)
};

struct ConstantEntry { u32 type, value, id; };
struct CompositeEntry { u32 type, parts[4], id; };
struct PointerEntry { u32 storage, type, id; };

struct Compiler
{
	Arena *arena;
	ShaderBindings bindings;
	ShaderInterface iface;
	bool failed;
	const char *error;
	u32 errorToken;

	Words decorations, globals, locals, body;
	u32 nextId;
	u32 glsl;
	u32 typeVoid, typeFunction, typeSampler;
	u32 scalarType[4];
	u32 vectorType[4][5];
	PointerEntry pointers[64];
	u32 pointerCount;
	ConstantEntry *constants;
	u32 constantCount, constantCapacity;
	CompositeEntry *composites;
	u32 compositeCount, compositeCapacity;
	u32 interfaceIds[128];
	u32 interfaceCount;

	bool vertex, pixel, hull, domain;  // the stage
	bool derivativeControl, imageQuery, drawParameters, tessellation;  // capabilities the module needs
	u32 sampleMaskVar;  // oMask: Output int[1], BuiltIn SampleMask
	u32 fragDepthVar;   // oDepth: Output float, BuiltIn FragDepth
	u32 depthBound;     // oDepthGE / oDepthLE: OT_OUTPUT_DEPTH_GREATER_EQUAL or _LESS_EQUAL; 0 for oDepth
	u32 depthCoordVar;  // the FragCoord the bound is read from
	u32 tempCount;
	u32 tempVar[MAX_TEMPS];
	struct { u32 var, size; } indexable[MAX_INDEXABLE];
	u32 inputVar[32];
	BaseType inputType[32];
	bool inputIsPosition[32];
	u32 outputVar[32];
	u32 rawVar[32];  // t<n> raw and structured buffers: StorageBuffer { uint[] }
	u32 rawStride[32];  // t<n>: a structured buffer's stride in bytes, 0 raw

	// ---- compute shaders ----
	bool compute;
	u32 uavVar[8], uavStride[8];    // u<n>: StorageBuffer { uint[] }; the stride, 0 raw
	u32 tgsmVar[32], tgsmStride[32], tgsmWords[32];  // g<n>: Workgroup uint[words]; the stride, 0 raw
	u32 threadIdVar[4];             // vThreadID, vThreadGroupID, vThreadIDInGroup (uint3), vThreadIDInGroupFlattened

	// ---- hull and domain shaders ----
	// Control points: Input (hull: and Output) arrays of float4, one variable per register, Location = register.
	u32 cpInputVar[32], cpOutputVar[32];
	u32 cpInputCount, cpOutputCount;
	// Patch constants. Hull: the fork / join phases' o<n> are Private float4 registers (patchReg), copied to the Patch
	// outputs (patchVar) and the tessellation factor built-ins once every phase has run. Domain: patchVar are the Patch
	// inputs.
	u32 patchReg[32], patchVar[32];
	struct { u8 reg, component, name; } factors[8];
	u32 factorCount;
	u32 tessOuterVar, tessInnerVar, tessCoordVar, invocationIdVar, primitiveIdVar;
	u32 forkInstanceVar;  // Private uint: vForkInstanceID / vJoinInstanceID of the instance running
	// phases: 0 declarations (hs_decls), 1 control point, 2 fork, 3 join. Each phase is a function of its own.
	u32 phase;
	u32 phaseFunction[64], phaseKind[64], phaseInstances[64];
	u32 phaseCount;
	Words functions;  // finished phase functions
	u32 cbVar[14];
	u32 texVar[32], texType[32];
	u32 sampVar[32];
	u32 icbVar, icbCount;
	const u32 *icbData;
	u32 sampledImageTypes[32];  // per texture register
	u32 imageTypes[2][5][2][2], sampledTypes[2][5][2][2];  // by uint, dimension (4: 2D array), compared, multisampled

	Scope scopes[MAX_NEST];
	u32 scopeCount;
	bool terminated;

	u32 NewId() { return nextId++; }

	bool Fail(const char *what, u32 token)
	{
		if (!failed)
		{
			failed = true;
			error = what;
			errorToken = token;
		}
		return false;
	}

	// ---- types and constants ----
	u32 Scalar(BaseType t)
	{
		if (!scalarType[t])
		{
			scalarType[t] = NewId();
			if (t == T_FLOAT)
				Emit(globals, OpTypeFloat, scalarType[t], 32);
			else if (t == T_BOOL)
				Emit(globals, OpTypeBool, scalarType[t]);
			else
				Emit(globals, OpTypeInt, scalarType[t], 32, t == T_INT ? 1 : 0);
		}
		return scalarType[t];
	}

	u32 Type(BaseType t, u32 count)
	{
		if (count == 1)
			return Scalar(t);
		if (!vectorType[t][count])
		{
			const u32 scalar = Scalar(t);
			vectorType[t][count] = NewId();
			Emit(globals, OpTypeVector, vectorType[t][count], scalar, count);
		}
		return vectorType[t][count];
	}

	u32 Pointer(u32 storage, u32 type)
	{
		for (u32 i = 0; i < pointerCount; ++i)
			if (pointers[i].storage == storage && pointers[i].type == type)
				return pointers[i].id;
		const u32 id = NewId();
		Emit(globals, OpTypePointer, id, storage, type);
		if (pointerCount < 64)
			pointers[pointerCount++] = {storage, type, id};
		return id;
	}

	template <class T> bool Grow(T *&items, u32 count, u32 &capacity)
	{
		if (count < capacity)
			return true;
		const u32 bigger = capacity ? capacity * 2 : 64;
		T *grown = static_cast<T *>(ArenaAlloc(*arena, sizeof(T) * bigger));
		if (!grown)
		{
			failed = true;
			if (!error)
				error = "out of arena memory";
			return false;
		}
		if (count)
			memcpy(grown, items, sizeof(T) * count);
		items = grown;
		capacity = bigger;
		return true;
	}

	u32 Constant(BaseType t, u32 bits)
	{
		const u32 type = Scalar(t);
		for (u32 i = 0; i < constantCount; ++i)
			if (constants[i].type == type && constants[i].value == bits)
				return constants[i].id;
		const u32 id = NewId();
		Emit(globals, OpConstant, type, id, bits);
		if (Grow(constants, constantCount, constantCapacity))
			constants[constantCount++] = {type, bits, id};
		return id;
	}

	u32 ConstantVector(BaseType t, u32 count, const u32 *bits)
	{
		if (count == 1)
			return Constant(t, bits[0]);
		CompositeEntry entry = {Type(t, count), {0, 0, 0, 0}, 0};
		for (u32 i = 0; i < count; ++i)
			entry.parts[i] = Constant(t, bits[i]);
		for (u32 i = 0; i < compositeCount; ++i)
			if (composites[i].type == entry.type && !memcmp(composites[i].parts, entry.parts, sizeof(entry.parts)))
				return composites[i].id;
		entry.id = NewId();
		Push(globals, ((3 + count) << 16) | OpConstantComposite);
		Push(globals, entry.type);
		Push(globals, entry.id);
		for (u32 i = 0; i < count; ++i)
			Push(globals, entry.parts[i]);
		if (Grow(composites, compositeCount, compositeCapacity))
			composites[compositeCount++] = entry;
		return entry.id;
	}

	u32 Splat(BaseType t, u32 count, u32 bits)
	{
		const u32 all[4] = {bits, bits, bits, bits};
		return ConstantVector(t, count, all);
	}

	void Interface(u32 id)
	{
		if (interfaceCount < 128)
			interfaceIds[interfaceCount++] = id;
		else
			Fail("too many interface variables", 0);
	}

	u32 Global(u32 storage, u32 type)
	{
		const u32 id = NewId();
		Emit(globals, OpVariable, Pointer(storage, type), id, storage);
		Interface(id);
		return id;
	}

	// ---- values ----
	Value Cast(Value v, BaseType to)
	{
		if (v.type == to)
			return v;
		const u32 id = NewId();
		Emit(body, OpBitcast, Type(to, v.count), id, v.id);
		return {id, to, v.count};
	}

	Value Ext(u32 instruction, BaseType t, u32 count, u32 a)
	{
		const u32 id = NewId();
		Emit(body, OpExtInst, Type(t, count), id, glsl, instruction, a);
		return {id, t, u8(count)};
	}
	Value Ext(u32 instruction, BaseType t, u32 count, u32 a, u32 b)
	{
		const u32 id = NewId();
		Emit(body, OpExtInst, Type(t, count), id, glsl, instruction, a, b);
		return {id, t, u8(count)};
	}
	Value Ext(u32 instruction, BaseType t, u32 count, u32 a, u32 b, u32 c)
	{
		const u32 id = NewId();
		Emit(body, OpExtInst, Type(t, count), id, glsl, instruction, a, b, c);
		return {id, t, u8(count)};
	}

	Value Unary(u32 op, BaseType result, Value a)
	{
		const u32 id = NewId();
		Emit(body, op, Type(result, a.count), id, a.id);
		return {id, result, a.count};
	}

	Value Binary(u32 op, BaseType result, Value a, Value b, bool exact = false)
	{
		const u32 id = NewId();
		Emit(body, op, Type(result, a.count), id, a.id, b.id);
		if (exact && !pixel)
			Emit(decorations, OpDecorate, id, DecNoContraction);
		return {id, result, a.count};
	}

	Value Select(Value condition, Value yes, Value no)
	{
		const u32 id = NewId();
		Emit(body, OpSelect, Type(yes.type, yes.count), id, condition.id, yes.id, no.id);
		return {id, yes.type, yes.count};
	}

	// all ones or zero per component, as the comparison instructions produce
	Value MaskFromBool(Value condition)
	{
		return Select(condition, {Splat(T_UINT, condition.count, 0xFFFFFFFFu), T_UINT, condition.count},
		              {Splat(T_UINT, condition.count, 0), T_UINT, condition.count});
	}

	Value Shuffle(Value v, const u8 *components, u32 count)
	{
		if (v.count == 1)
		{
			if (count == 1)
				return v;
			const u32 id = NewId();
			Push(body, ((3 + count) << 16) | OpCompositeConstruct);
			Push(body, Type(v.type, count));
			Push(body, id);
			for (u32 i = 0; i < count; ++i)
				Push(body, v.id);
			return {id, v.type, u8(count)};
		}
		if (count == 1)
		{
			const u32 id = NewId();
			Emit(body, OpCompositeExtract, Scalar(v.type), id, v.id, components[0]);
			return {id, v.type, 1};
		}
		bool identity = count == v.count;
		for (u32 i = 0; identity && i < count; ++i)
			identity = components[i] == i;
		if (identity)
			return v;
		const u32 id = NewId();
		Push(body, ((5 + count) << 16) | OpVectorShuffle);
		Push(body, Type(v.type, count));
		Push(body, id);
		Push(body, v.id);
		Push(body, v.id);
		for (u32 i = 0; i < count; ++i)
			Push(body, components[i]);
		return {id, v.type, u8(count)};
	}

	Value Splat(Value scalar, u32 count)
	{
		const u8 zero[4] = {0, 0, 0, 0};
		return Shuffle(scalar, zero, count);
	}

	Value Saturate(Value v)
	{
		return Ext(GlslNClamp, T_FLOAT, v.count, v.id, Splat(T_FLOAT, v.count, 0), Splat(T_FLOAT, v.count, 0x3F800000u));
	}

	// ---- control flow ----
	void Label(u32 id)
	{
		Emit(body, OpLabel, id);
		terminated = false;
	}

	void Branch(u32 target)
	{
		Emit(body, OpBranch, target);
		terminated = true;
	}

	// code after a branch, return or break in the same nesting level: an unreachable block
	void Reachable()
	{
		if (terminated)
			Label(NewId());
	}

	// ---- operands ----
	static u32 Popcount(u32 mask)
	{
		u32 n = 0;
		for (; mask; mask &= mask - 1)
			++n;
		return n;
	}

	// The operand's component for destination component i: a one-component operand (vPrim,
	// vThreadIDInGroupFlattened) has only its x, which every component reads.
	static u8 Component(const Operand &o, u32 i)
	{
		if (o.components == 1)
			return 0;
		return o.selection == SEL_SWIZZLE ? o.swizzle[i] : o.selection == SEL_SELECT1 ? o.swizzle[0] : u8(i);
	}

	// The source components an instruction reads for the destination components in `mask`.
	static u32 ComponentsForMask(const Operand &o, u32 mask, u8 *components)
	{
		u32 n = 0;
		for (u32 i = 0; i < 4; ++i)
			if (mask & (1u << i))
				components[n++] = Component(o, i);
		return n;
	}

	// The first `count` components of the operand as written (post-swizzle).
	static void LeadingComponents(const Operand &o, u32 count, u8 *components)
	{
		for (u32 i = 0; i < count; ++i)
			components[i] = Component(o, i);
	}

	Value Index(const Instruction &in, const Operand &o, u32 dimension)
	{
		Value index = {Constant(T_INT, o.index[dimension].immediate), T_INT, 1};
		if (o.index[dimension].relative >= 0)
		{
			const Operand &rel = in.relatives[o.index[dimension].relative];
			u8 component[1];
			LeadingComponents(rel, 1, component);
			Value dynamic = Read(in, rel, component, 1, T_INT);
			if (o.index[dimension].immediate)
				index = Binary(OpIAdd, T_INT, dynamic, index);
			else
				index = dynamic;
		}
		return index;
	}

	// An element of an array of `count` float4s read at `pointerType`. A constant index is checked here. A computed one
	// can be anything at run time: Direct3D defines a read outside the array as zero, SPIR-V leaves it undefined, so the
	// index is clamped and the result replaced by zero when it was outside.
	bool Element(const Instruction &in, const Operand &o, u32 dimension, u32 array, u32 count, u32 storage, BaseType type,
	             bool blockMember, Value &out)
	{
		const bool dynamic = o.index[dimension].relative >= 0;
		if (!dynamic && o.index[dimension].immediate >= count)
			return Fail("constant index outside the array", in.offset);
		Value index = Index(in, o, dimension);
		u32 inside = 0;
		if (dynamic)
		{
			const Value asUint = Cast(index, T_UINT);
			inside = NewId();
			Emit(body, OpULessThan, Scalar(T_BOOL), inside, asUint.id, Constant(T_UINT, count));
			index = Ext(GlslUMin, T_UINT, 1, asUint.id, Constant(T_UINT, count - 1));
		}
		const u32 pointer = NewId(), id = NewId();
		if (blockMember)
			Emit(body, OpAccessChain, Pointer(storage, Type(type, 4)), pointer, array, Constant(T_INT, 0), index.id);
		else
			Emit(body, OpAccessChain, Pointer(storage, Type(type, 4)), pointer, array, index.id);
		Emit(body, OpLoad, Type(type, 4), id, pointer);
		out = {id, type, 4};
		if (dynamic)
		{
			const u32 guarded = NewId();
			Emit(body, OpSelect, Type(type, 4), guarded, inside, id, Splat(type, 4, 0));
			out.id = guarded;
		}
		return true;
	}

	// Register <o.index[1]> of control point <o.index[0]> in one of the per-register arrays of `count` control points.
	// A computed control point index outside the patch reads zero, like a computed constant buffer index.
	bool ControlPoint(const Instruction &in, const Operand &o, const u32 *vars, u32 count, u32 storage, Value &out)
	{
		if (o.dimension != 2 || o.index[1].relative >= 0)
			return Fail("control point register at a computed index", in.offset);
		const u32 reg = o.index[1].immediate;
		if (reg >= 32 || !vars[reg])
			return Fail("undeclared control point register", in.offset);
		return Element(in, o, 0, vars[reg], count, storage, T_FLOAT, false, out);
	}

	// The operand's register as a whole (four components, or one for a scalar register), in its own type.
	bool Whole(const Instruction &in, const Operand &o, Value &out)
	{
		const u32 reg = o.index[0].immediate;
		switch (o.type)
		{
		case OT_TEMP:
		{
			if (reg >= tempCount)
				return Fail("temp register out of range", in.offset);
			const u32 id = NewId();
			Emit(body, OpLoad, Type(T_UINT, 4), id, tempVar[reg]);
			out = {id, T_UINT, 4};
			return true;
		}
		case OT_INPUT_CONTROL_POINT:
			return ControlPoint(in, o, cpInputVar, cpInputCount, ScInput, out);
		case OT_OUTPUT_CONTROL_POINT:
			if (!hull || phase < 2)
				return Fail("output control point read outside a fork or join phase", in.offset);
			return ControlPoint(in, o, cpOutputVar, cpOutputCount, ScOutput, out);
		case OT_INPUT_PATCH_CONSTANT:
		{
			if (o.dimension != 1 || o.index[0].relative >= 0 || reg >= 32)
				return Fail("patch constant at a computed index", in.offset);
			const u32 var = hull ? patchReg[reg] : patchVar[reg];
			if (!var || (hull && phase != 3))
				return Fail("undeclared patch constant", in.offset);
			const u32 id = NewId();
			Emit(body, OpLoad, Type(T_FLOAT, 4), id, var);
			out = {id, T_FLOAT, 4};
			return true;
		}
		case OT_INPUT_DOMAIN_POINT:
		{
			if (!tessCoordVar)
				return Fail("undeclared domain point", in.offset);
			const u32 coord = NewId(), id = NewId();
			Emit(body, OpLoad, Type(T_FLOAT, 3), coord, tessCoordVar);
			Push(body, (9u << 16) | OpVectorShuffle);
			Push(body, Type(T_FLOAT, 4));
			Push(body, id);
			Push(body, coord);
			Push(body, Splat(T_FLOAT, 3, 0));
			for (u32 i = 0; i < 4; ++i)
				Push(body, i);
			out = {id, T_FLOAT, 4};
			return true;
		}
		case OT_OUTPUT_CONTROL_POINT_ID:
			if (!hull || phase != 1)
				return Fail("output control point id outside the control point phase", in.offset);
			out = Cast(ScalarRegister(InvocationId(), T_INT), T_UINT);
			return true;
		case OT_INPUT_THREAD_ID: case OT_INPUT_THREAD_GROUP_ID: case OT_INPUT_THREAD_ID_IN_GROUP:
		case OT_INPUT_THREAD_ID_IN_GROUP_FLATTENED:
			return ThreadInput(in, o.type, out);
		case OT_INPUT_PRIMITIVEID:
		{
			if (!primitiveIdVar)
				return Fail("undeclared primitive id", in.offset);
			const u32 id = NewId();
			Emit(body, OpLoad, Scalar(T_INT), id, primitiveIdVar);
			out = Cast(ScalarRegister(id, T_INT), T_UINT);
			return true;
		}
		case OT_INPUT_FORK_INSTANCE_ID: case OT_INPUT_JOIN_INSTANCE_ID:
		{
			if (!hull || phase != (o.type == OT_INPUT_FORK_INSTANCE_ID ? 2u : 3u))
				return Fail("fork or join instance id outside its phase", in.offset);
			const u32 id = NewId();
			Emit(body, OpLoad, Scalar(T_UINT), id, forkInstanceVar);
			out = ScalarRegister(id, T_UINT);
			return true;
		}
		case OT_INPUT:
		{
			if (hull && phase == 1 && o.dimension == 2)  // the control point phase's v[cp][reg]
				return ControlPoint(in, o, cpInputVar, cpInputCount, ScInput, out);
			if (reg >= 32 || !inputVar[reg])
				return Fail("undeclared input register", in.offset);
			const u32 id = NewId();
			Emit(body, OpLoad, Type(inputType[reg], 4), id, inputVar[reg]);
			out = {id, inputType[reg], 4};
			return true;
		}
		case OT_CONSTANT_BUFFER:
		{
			if (reg >= 14 || !cbVar[reg] || o.dimension != 2)
				return Fail("undeclared constant buffer", in.offset);
			return Element(in, o, 1, cbVar[reg], iface.constantBufferVec4s[reg], ScUniform, T_FLOAT, true, out);
		}
		case OT_IMMEDIATE_CONSTANT_BUFFER:
		{
			if (!icbVar)
				return Fail("immediate constant buffer not declared", in.offset);
			return Element(in, o, 0, icbVar, icbCount, ScPrivate, T_UINT, false, out);
		}
		case OT_INDEXABLE_TEMP:
		{
			if (reg >= MAX_INDEXABLE || !indexable[reg].var || o.dimension != 2)
				return Fail("undeclared indexable temp", in.offset);
			return Element(in, o, 1, indexable[reg].var, indexable[reg].size, ScFunction, T_UINT, false, out);
		}
		}
		return Fail("operand type not handled as a source", in.offset);
	}

	Value Read(const Instruction &in, const Operand &o, const u8 *components, u32 count, BaseType as)
	{
		Value v = {0, as, u8(count)};
		if (o.type == OT_IMMEDIATE32)
		{
			u32 bits[4];
			for (u32 i = 0; i < count; ++i)
				bits[i] = o.components == 4 ? o.immediate[components[i]] : o.immediate[0];
			v.id = ConstantVector(as, count, bits);
			return v;
		}
		Value whole;
		if (!Whole(in, o, whole))
		{
			v.id = Splat(as, count, 0);
			return v;
		}
		v = Cast(Shuffle(whole, components, count), as);
		if (o.modifier == MOD_ABS || o.modifier == MOD_ABSNEG)
		{
			if (as == T_FLOAT)
				v = Ext(GlslFAbs, T_FLOAT, count, v.id);
			else
				v = Cast(Ext(GlslSAbs, T_INT, count, Cast(v, T_INT).id), as);
		}
		if (o.modifier == MOD_NEG || o.modifier == MOD_ABSNEG)
		{
			if (as == T_FLOAT)
				v = Unary(OpFNegate, T_FLOAT, v);
			else
				v = Cast(Unary(OpSNegate, T_INT, Cast(v, T_INT)), as);
		}
		return v;
	}

	// The operand's components that feed the destination's written components.
	Value Source(const Instruction &in, u32 operand, BaseType as)
	{
		const Operand &dest = in.operands[0];
		u8 components[4];
		const u32 count = ComponentsForMask(in.operands[operand], DestMask(dest), components);
		return Read(in, in.operands[operand], components, count, as);
	}

	Value SourceFor(const Instruction &in, u32 operand, const Operand &dest, BaseType as)
	{
		u8 components[4];
		const u32 count = ComponentsForMask(in.operands[operand], DestMask(dest), components);
		return Read(in, in.operands[operand], components, count, as);
	}

	Value Scalar(const Instruction &in, u32 operand, BaseType as)
	{
		u8 component[1];
		LeadingComponents(in.operands[operand], 1, component);
		return Read(in, in.operands[operand], component, 1, as);
	}

	Value Leading(const Instruction &in, u32 operand, u32 count, BaseType as)
	{
		u8 components[4];
		LeadingComponents(in.operands[operand], count, components);
		return Read(in, in.operands[operand], components, count, as);
	}

	static u32 DestMask(const Operand &dest)
	{
		if (dest.type == OT_NULL)
			return 0;
		if (dest.components != 4)
			return 1;
		return dest.selection == SEL_MASK ? dest.mask : dest.selection == SEL_SELECT1 ? 1u << dest.swizzle[0] : 0xF;
	}

	bool Write(const Instruction &in, const Operand &dest, Value v)
	{
		if (dest.type == OT_OUTPUT_DEPTH || dest.type == OT_OUTPUT_DEPTH_GREATER_EQUAL ||
			dest.type == OT_OUTPUT_DEPTH_LESS_EQUAL)
		{
			if (!fragDepthVar || dest.type != (depthBound ? depthBound : u32(OT_OUTPUT_DEPTH)))
				return Fail("undeclared oDepth", in.offset);
			v = Cast(v, T_FLOAT);
			if (v.count > 1)
			{
				const u32 first = NewId();
				Emit(body, OpCompositeExtract, Scalar(T_FLOAT), first, v.id, 0);
				v = {first, T_FLOAT, 1};
			}
			if (in.saturate)
				v = Saturate(v);
			if (depthBound)
			{
				// conservative depth: a value on the wrong side of the interpolated depth is clamped to it
				const u32 coord = NewId(), z = NewId();
				Emit(body, OpLoad, Type(T_FLOAT, 4), coord, depthCoordVar);
				Emit(body, OpCompositeExtract, Scalar(T_FLOAT), z, coord, 2);
				v = Ext(depthBound == OT_OUTPUT_DEPTH_LESS_EQUAL ? GlslNMin : GlslNMax, T_FLOAT, 1, v.id, z);
			}
			Emit(body, OpStore, fragDepthVar, v.id);
			return true;
		}
		if (dest.type == OT_OUTPUT_COVERAGE_MASK)
		{
			if (!sampleMaskVar)
				return Fail("undeclared oMask", in.offset);
			if (in.saturate)
				return Fail("saturated oMask", in.offset);
			v = Cast(v, T_INT);
			if (v.count > 1)
			{
				const u32 first = NewId();
				Emit(body, OpCompositeExtract, Scalar(T_INT), first, v.id, 0);
				v = {first, T_INT, 1};
			}
			const u32 element = NewId();
			Emit(body, OpAccessChain, Pointer(ScOutput, Scalar(T_INT)), element, sampleMaskVar, Constant(T_UINT, 0));
			Emit(body, OpStore, element, v.id);
			return true;
		}
		const u32 mask = DestMask(dest);
		const u32 count = Popcount(mask);
		if (!count)
			return true;
		if (in.saturate)
			v = Saturate(Cast(v, T_FLOAT));
		u32 variable = 0;
		u32 outside = 0;  // an indexable temp written at a computed index: whether it was outside the array
		BaseType type = T_UINT;
		const u32 reg = dest.index[0].immediate;
		if (dest.type == OT_TEMP)
		{
			if (reg >= tempCount)
				return Fail("temp register out of range", in.offset);
			variable = tempVar[reg];
		}
		else if (dest.type == OT_OUTPUT && hull)
		{
			if (dest.dimension != 1 || dest.index[0].relative >= 0 || reg >= 32)
				return Fail("output register at a computed index", in.offset);
			type = T_FLOAT;
			if (phase == 1)  // this invocation's output control point
			{
				if (!cpOutputVar[reg])
					return Fail("undeclared output register", in.offset);
				variable = NewId();
				Emit(body, OpAccessChain, Pointer(ScOutput, Type(T_FLOAT, 4)), variable, cpOutputVar[reg], InvocationId());
			}
			else if (phase >= 2 && patchReg[reg])
				variable = patchReg[reg];
			else
				return Fail("undeclared output register", in.offset);
		}
		else if (dest.type == OT_OUTPUT)
		{
			if (reg >= 32 || !outputVar[reg])
				return Fail("undeclared output register", in.offset);
			variable = outputVar[reg];
			type = T_FLOAT;
		}
		else if (dest.type == OT_INDEXABLE_TEMP)
		{
			if (reg >= MAX_INDEXABLE || !indexable[reg].var || dest.dimension != 2)
				return Fail("undeclared indexable temp", in.offset);
			const u32 size = indexable[reg].size;
			if (dest.index[1].relative < 0 && dest.index[1].immediate >= size)
				return Fail("constant index outside the array", in.offset);
			Value index = Index(in, dest, 1);
			if (dest.index[1].relative >= 0)
			{
				// a computed index can be anything at run time: a write outside the array is dropped (as a read there
				// is zero, Element): the index is clamped and the element written back unchanged when it was outside
				const Value asUint = Cast(index, T_UINT);
				outside = NewId();
				Emit(body, OpUGreaterThanEqual, Scalar(T_BOOL), outside, asUint.id, Constant(T_UINT, size));
				index = Ext(GlslUMin, T_UINT, 1, asUint.id, Constant(T_UINT, size - 1));
			}
			variable = NewId();
			Emit(body, OpAccessChain, Pointer(ScFunction, Type(T_UINT, 4)), variable, indexable[reg].var, index.id);
		}
		else
			return Fail("operand type not handled as a destination", in.offset);
		v = Cast(v, type);
		if (v.count == 1 && count > 1)
			v = Splat(v, count);
		if (v.count != count)
			return Fail("internal: value width differs from the write mask", in.offset);
		u32 previous = 0;  // the register as it was, when the write may leave it so
		if (mask != 0xF || outside)
		{
			previous = NewId();
			Emit(body, OpLoad, Type(type, 4), previous, variable);
		}
		if (mask != 0xF)
		{
			const u32 old = previous;
			const u32 merged = NewId();
			if (count == 1)
			{
				u32 component = 0;
				while (!(mask & (1u << component)))
					++component;
				Emit(body, OpCompositeInsert, Type(type, 4), merged, v.id, old, component);
			}
			else
			{
				Push(body, (9u << 16) | OpVectorShuffle);
				Push(body, Type(type, 4));
				Push(body, merged);
				Push(body, old);
				Push(body, v.id);
				u32 next = 0;
				for (u32 i = 0; i < 4; ++i)
					Push(body, (mask & (1u << i)) ? 4 + next++ : i);
			}
			v.id = merged;
		}
		if (outside)
		{
			const u32 kept = NewId();
			Emit(body, OpSelect, Type(type, 4), kept, outside, previous, v.id);
			v.id = kept;
		}
		Emit(body, OpStore, variable, v.id);
		return true;
	}

	Value Condition(const Instruction &in, u32 operand)
	{
		const Value v = Scalar(in, operand, T_UINT);
		const u32 id = NewId();
		Emit(body, in.testNonZero ? OpINotEqual : OpIEqual, Scalar(T_BOOL), id, v.id, Constant(T_UINT, 0));
		return {id, T_BOOL, 1};
	}

	// ---- parsing ----
	bool ParseOperand(const u32 *&t, const u32 *end, Instruction &in, Operand &o, bool nested)
	{
		if (t >= end)
			return Fail("truncated operand", in.offset);
		u32 token = *t++;
		memset(&o, 0, sizeof(o));
		const u32 components = token & 3;
		o.components = components == 0 ? 0 : components == 1 ? 1 : 4;
		if (components == 3)
			return Fail("N-component operand", in.offset);
		o.selection = u8((token >> 2) & 3);
		if (o.components == 4)
		{
			if (o.selection == SEL_MASK)
				o.mask = u8((token >> 4) & 0xF);
			else if (o.selection == SEL_SWIZZLE)
				for (u32 i = 0; i < 4; ++i)
					o.swizzle[i] = u8((token >> (4 + 2 * i)) & 3);
			else if (o.selection == SEL_SELECT1)
				o.swizzle[0] = u8((token >> 4) & 3);
			else
				return Fail("operand selection mode", in.offset);
		}
		o.type = u8((token >> 12) & 0xFF);
		o.dimension = u8((token >> 20) & 3);
		bool extended = (token >> 31) != 0;
		while (extended)
		{
			if (t >= end)
				return Fail("truncated operand", in.offset);
			const u32 ext = *t++;
			if ((ext & 0x3F) == 1)
				o.modifier = u8((ext >> 6) & 0xFF);
			else if (ext & 0x3F)
				return Fail("extended operand type", in.offset);
			if (o.modifier > MOD_ABSNEG)
				return Fail("operand modifier", in.offset);
			extended = (ext >> 31) != 0;
		}
		if (o.type == OT_IMMEDIATE32)
		{
			const u32 n = o.components;
			if (u32(end - t) < n)
				return Fail("truncated immediate", in.offset);
			for (u32 i = 0; i < n; ++i)
				o.immediate[i] = *t++;
			return true;
		}
		for (u32 d = 0; d < o.dimension; ++d)
		{
			const u32 representation = (token >> (22 + 3 * d)) & 7;
			o.index[d].relative = -1;
			if (representation == 0 || representation == 3)
			{
				if (t >= end)
					return Fail("truncated index", in.offset);
				o.index[d].immediate = *t++;
			}
			else if (representation != 2)
				return Fail("64-bit operand index", in.offset);
			if (representation == 2 || representation == 3)
			{
				if (nested || in.relativeCount >= 4)
					return Fail("nested relative index", in.offset);
				const int slot = int(in.relativeCount++);
				o.index[d].relative = slot;
				Operand relative;
				if (!ParseOperand(t, end, in, relative, true))
					return false;
				in.relatives[slot] = relative;
			}
		}
		return true;
	}

	// One instruction at t (not a declaration or custom data); advances t past it.
	bool ParseInstruction(const u32 *base, const u32 *&t, const u32 *end, Instruction &in)
	{
		memset(&in, 0, sizeof(in));
		in.offset = u32(t - base);
		in.token = *t;
		in.opcode = in.token & 0x7FF;
		const u32 length = (in.token >> 24) & 0x7F;
		if (!length || u32(end - t) < length)
			return Fail("instruction length", in.offset);
		const u32 *stop = t + length;
		in.saturate = (in.token >> 13) & 1;
		in.testNonZero = (in.token >> 18) & 1;
		const u32 *p = t + 1;
		bool extended = (in.token >> 31) != 0;
		while (extended)
		{
			if (p >= stop)
				return Fail("truncated instruction", in.offset);
			const u32 ext = *p++;
			if ((ext & 0x3F) == 1)
			{
				in.hasOffsets = true;
				for (u32 i = 0; i < 3; ++i)
				{
					const int v = int((ext >> (9 + 4 * i)) & 0xF);
					in.texelOffset[i] = v >= 8 ? v - 16 : v;
				}
			}
			// Shader model 5 also tags resource instructions with the resource's dimension (2) and return type (3);
			// both repeat what the resource's declaration says, which is what the compiler uses.
			else if ((ext & 0x3F) != 2 && (ext & 0x3F) != 3 && (ext & 0x3F))
				return Fail("extended opcode type", in.offset);
			extended = (ext >> 31) != 0;
		}
		while (p < stop)
		{
			if (in.operandCount == MAX_OPERANDS)
				return Fail("too many operands", in.offset);
			if (!ParseOperand(p, stop, in, in.operands[in.operandCount], false))
				return false;
			++in.operandCount;
		}
		t = stop;
		return true;
	}

	bool Needs(const Instruction &in, u32 operands)
	{
		return in.operandCount == operands || Fail("operand count", in.offset);
	}

	// ---- declarations ----
	bool DeclareInput(u32 reg, u32 interpolation, bool position, const u8 *signatureTypes)
	{
		if (reg >= 32)
			return Fail("input register out of range", 0);
		if (inputVar[reg])
			return true;
		if (position)
		{
			// SV_Position: FragCoord with w turned back into w (Vulkan gives 1 / w), read once at the start
			const u32 fragCoord = Global(ScInput, Type(T_FLOAT, 4));
			Emit(decorations, OpDecorate, fragCoord, DecBuiltIn, BuiltInFragCoord);
			const u32 local = NewId();
			Emit(locals, OpVariable, Pointer(ScFunction, Type(T_FLOAT, 4)), local, ScFunction);
			const u32 loaded = NewId(), w = NewId(), inverse = NewId(), fixed = NewId();
			Emit(body, OpLoad, Type(T_FLOAT, 4), loaded, fragCoord);
			Emit(body, OpCompositeExtract, Scalar(T_FLOAT), w, loaded, 3);
			Emit(body, OpFDiv, Scalar(T_FLOAT), inverse, Constant(T_FLOAT, 0x3F800000u), w);
			Emit(body, OpCompositeInsert, Type(T_FLOAT, 4), fixed, inverse, loaded, 3);
			Emit(body, OpStore, local, fixed);
			inputVar[reg] = local;
			inputType[reg] = T_FLOAT;
			inputIsPosition[reg] = true;
			iface.readsFragCoord = true;
			return true;
		}
		BaseType type = T_FLOAT;
		u8 component = signatureTypes[reg];
		if (component == 1)
			type = T_UINT;
		else if (component == 2)
			type = T_INT;
		else
			component = 3;
		inputVar[reg] = Global(ScInput, Type(type, 4));
		inputType[reg] = type;
		Emit(decorations, OpDecorate, inputVar[reg], DecLocation, reg);
		if (pixel)
		{
			// D3D10_SB_INTERPOLATION_MODE: 1 constant, 2 linear, 3 centroid, 4 noperspective, 5 noperspective
			// centroid, 6 sample, 7 noperspective sample
			if (interpolation == 1 || type != T_FLOAT)
				Emit(decorations, OpDecorate, inputVar[reg], DecFlat);
			if (interpolation == 4 || interpolation == 5 || interpolation == 7)
				Emit(decorations, OpDecorate, inputVar[reg], DecNoPerspective);
			if (interpolation == 3 || interpolation == 5)
				Emit(decorations, OpDecorate, inputVar[reg], DecCentroid);
			if (interpolation == 6 || interpolation == 7)
				return Fail("per-sample interpolation", 0);
		}
		iface.inputRegisters |= 1u << reg;
		iface.inputComponentType[reg] = component;
		return true;
	}

	// SV_InstanceID: Direct3D counts from 0 in every draw; Vulkan's InstanceIndex includes the draw's first instance,
	// so the value is InstanceIndex - BaseInstance, held in a local as the register's x.
	// SV_VertexID is the same kind of value: Direct3D's doesn't include the draw's base vertex (or first vertex) and
	// Vulkan's VertexIndex does; BaseVertex is either one.
	bool DeclareVertexOrInstanceId(u32 reg, bool vertexId)
	{
		if (reg >= 32)
			return Fail("input register out of range", 0);
		if (inputVar[reg])
			return true;
		const u32 index = Global(ScInput, Scalar(T_INT)), base = Global(ScInput, Scalar(T_INT));
		Emit(decorations, OpDecorate, index, DecBuiltIn, vertexId ? BuiltInVertexIndex : BuiltInInstanceIndex);
		Emit(decorations, OpDecorate, base, DecBuiltIn, vertexId ? BuiltInBaseVertex : BuiltInBaseInstance);
		drawParameters = true;
		const u32 local = NewId();
		Emit(locals, OpVariable, Pointer(ScFunction, Type(T_UINT, 4)), local, ScFunction);
		const u32 i = NewId(), b = NewId(), diff = NewId(), value = NewId(), full = NewId();
		Emit(body, OpLoad, Scalar(T_INT), i, index);
		Emit(body, OpLoad, Scalar(T_INT), b, base);
		Emit(body, OpISub, Scalar(T_INT), diff, i, b);
		Emit(body, OpBitcast, Scalar(T_UINT), value, diff);
		const u32 zero = Constant(T_UINT, 0);
		Emit(body, OpCompositeConstruct, Type(T_UINT, 4), full, value, zero, zero, zero);
		Emit(body, OpStore, local, full);
		inputVar[reg] = local;
		inputType[reg] = T_UINT;
		return true;
	}

	// oMask: the pixel's coverage mask, written as the first word of SampleMask.
	bool DeclareCoverageMask()
	{
		if (sampleMaskVar)
			return true;
		const u32 array = NewId();
		Emit(globals, OpTypeArray, array, Scalar(T_INT), Constant(T_UINT, 1));
		sampleMaskVar = Global(ScOutput, array);
		Emit(decorations, OpDecorate, sampleMaskVar, DecBuiltIn, BuiltInSampleMask);
		return true;
	}

	// oDepth: the pixel's depth, replacing the interpolated one (the pipeline clamps it to the viewport's depth range,
	// as Direct3D does: ShaderInterface::writesDepth). oDepthGE / oDepthLE (type: the operand type) promise a value on
	// one side of the interpolated depth; Direct3D clamps one that isn't to the interpolated depth.
	bool DeclareDepth(u32 type)
	{
		if (fragDepthVar)
			return Fail("oDepth declared twice", 0);
		fragDepthVar = Global(ScOutput, Scalar(T_FLOAT));
		Emit(decorations, OpDecorate, fragDepthVar, DecBuiltIn, BuiltInFragDepth);
		if (type != OT_OUTPUT_DEPTH)
		{
			depthBound = type;
			depthCoordVar = Global(ScInput, Type(T_FLOAT, 4));
			Emit(decorations, OpDecorate, depthCoordVar, DecBuiltIn, BuiltInFragCoord);
		}
		iface.writesDepth = true;
		return true;
	}

	bool DeclareOutput(u32 reg, bool position)
	{
		if (reg >= 32)
			return Fail("output register out of range", 0);
		if (outputVar[reg])
			return true;
		outputVar[reg] = Global(ScOutput, Type(T_FLOAT, 4));
		if (position)
		{
			Emit(decorations, OpDecorate, outputVar[reg], DecBuiltIn, BuiltInPosition);
			Emit(decorations, OpDecorate, outputVar[reg], DecInvariant);
		}
		else
		{
			Emit(decorations, OpDecorate, outputVar[reg], DecLocation, reg);
			iface.outputRegisters |= 1u << reg;
		}
		return true;
	}

	bool DeclareConstantBuffer(u32 reg, u32 vec4s)
	{
		if (reg >= 14 || !vec4s || vec4s > 4096)
			return Fail("constant buffer register or size", 0);
		const u32 array = NewId(), block = NewId();
		Emit(globals, OpTypeArray, array, Type(T_FLOAT, 4), Constant(T_UINT, vec4s));
		Emit(decorations, OpDecorate, array, DecArrayStride, 16);
		Emit(globals, OpTypeStruct, block, array);
		Emit(decorations, OpDecorate, block, DecBlock);
		Emit(decorations, OpMemberDecorate, block, 0, DecOffset, 0);
		cbVar[reg] = Global(ScUniform, block);
		Emit(decorations, OpDecorate, cbVar[reg], DecDescriptorSet, bindings.constantSet);
		Emit(decorations, OpDecorate, cbVar[reg], DecBinding, bindings.constantBinding + reg);
		iface.constantBufferVec4s[reg] = uint16_t(vec4s);
		return true;
	}

	bool DeclareTexture(u32 reg, u32 dimension, u32 returnTypes, bool compared)
	{
		if (reg >= 32)
			return Fail("texture register out of range", 0);
		// float4, or uint4 (a stencil view, an integer format): those are only fetched, never filtered
		const u32 isUint = returnTypes == 0x4444;
		if (returnTypes != 0x5555 && !isUint)
			return Fail("texture with a return type other than float4 or uint4", 0);
		if (isUint && compared)
			return Fail("comparison with a uint texture", 0);
		u32 dim, multisampled = 0, arrayed = 0, kind;
		switch (dimension)
		{
		case SHADER_TEX_2D: dim = 1; break;
		case SHADER_TEX_2DMS: dim = 1; multisampled = 1; break;
		case SHADER_TEX_3D: dim = 2; break;
		case SHADER_TEX_CUBE: dim = 3; break;
		case SHADER_TEX_2DARRAY: dim = 1; arrayed = 1; break;  // the layer is the coordinate's last component
		default: return Fail("texture dimension", 0);
		}
		kind = arrayed ? 4 : dim;
		// one type per (uint, dimension, compared, multisampled): SPIR-V allows no duplicates
		u32 &imageType = imageTypes[isUint][kind][compared ? 1 : 0][multisampled];
		if (!imageType)
		{
			imageType = NewId();
			Emit(globals, OpTypeImage, imageType, Scalar(isUint ? T_UINT : T_FLOAT), dim, compared ? 1 : 0, arrayed, multisampled, 1, 0);
			sampledTypes[isUint][kind][compared ? 1 : 0][multisampled] = NewId();
			Emit(globals, OpTypeSampledImage, sampledTypes[isUint][kind][compared ? 1 : 0][multisampled], imageType);
		}
		texType[reg] = imageType;
		sampledImageTypes[reg] = sampledTypes[isUint][kind][compared ? 1 : 0][multisampled];
		texVar[reg] = Global(ScUniformConstant, texType[reg]);
		Emit(decorations, OpDecorate, texVar[reg], DecDescriptorSet, bindings.textureSet);
		Emit(decorations, OpDecorate, texVar[reg], DecBinding, bindings.textureBinding + reg);
		iface.textures |= 1u << reg;
		iface.textureDim[reg] = u8(dimension);
		if (compared)
			iface.compareTextures |= 1u << reg;
		iface.uintTextures |= isUint << reg;
		return true;
	}

	// ---- hull and domain shaders ----
	u32 ArrayOf(u32 element, u32 count)
	{
		const u32 id = NewId();
		Emit(globals, OpTypeArray, id, element, Constant(T_UINT, count));
		return id;
	}

	u32 BuiltIn(u32 storage, u32 type, u32 builtIn, bool patch = false)
	{
		const u32 id = Global(storage, type);
		Emit(decorations, OpDecorate, id, DecBuiltIn, builtIn);
		if (patch)
			Emit(decorations, OpDecorate, id, DecPatch);
		return id;
	}

	// Locations: control point register n at n, patch constant register n at LAST_PATCH_LOCATION - n, so the two grow
	// toward each other: the four-layer displaced world surfaces use patch constant registers up to 17 (on
	// mp_chasm), with control point registers up to 9. Validators differ on whether Patch variables have a location
	// space of their own (spirv-val: yes; glslang's linker: no), so the two may not overlap: tessLocations holds the
	// locations taken between the hull and domain stages. Each stage works the numbers out from its own registers
	// alone; the hull shader declares everything the domain shader reads, so it sees any overlap.
	static const u32 LAST_PATCH_LOCATION = 31;
	u32 tessLocations = 0;

	bool TakeTessLocation(u32 location)
	{
		if (tessLocations & (1u << location))
			return Fail("control point and patch constant registers overlap", 0);
		tessLocations |= 1u << location;
		return true;
	}

	// Control point register <reg> of the input patch: Input float4[cpInputCount] at Location reg.
	bool DeclareControlPointInput(u32 reg)
	{
		if (reg >= 32)
			return Fail("control point register out of range", 0);
		if (cpInputVar[reg])
			return true;
		if (!cpInputCount)
			return Fail("control point input before its count", 0);
		if (domain && !TakeTessLocation(reg))
			return false;
		cpInputVar[reg] = Global(ScInput, ArrayOf(Type(T_FLOAT, 4), cpInputCount));
		Emit(decorations, OpDecorate, cpInputVar[reg], DecLocation, reg);
		iface.inputRegisters |= 1u << reg;
		iface.inputComponentType[reg] = 3;
		return true;
	}

	// Control point register <reg> of the hull shader's output patch: Output float4[cpOutputCount] at Location reg.
	bool DeclareControlPointOutput(u32 reg)
	{
		if (reg >= 32)
			return Fail("control point register out of range", 0);
		if (cpOutputVar[reg])
			return true;
		if (!cpOutputCount)
			return Fail("control point output before its count", 0);
		if (!TakeTessLocation(reg))
			return false;
		cpOutputVar[reg] = Global(ScOutput, ArrayOf(Type(T_FLOAT, 4), cpOutputCount));
		Emit(decorations, OpDecorate, cpOutputVar[reg], DecLocation, reg);
		iface.outputRegisters |= 1u << reg;
		return true;
	}

	// Patch constant register <reg>. Hull: a Private float4 the fork and join phases write and read, and the Patch
	// output it is copied to. Domain: the Patch input.
	bool DeclarePatchConstant(u32 reg)
	{
		if (reg >= 32)
			return Fail("patch constant register out of range", 0);
		if (hull && !patchReg[reg])
		{
			patchReg[reg] = Global(ScPrivate, Type(T_FLOAT, 4));
		}
		return true;
	}

	bool DeclarePatchData(u32 reg)
	{
		if (!DeclarePatchConstant(reg))
			return false;
		if (patchVar[reg])
			return true;
		if (!TakeTessLocation(LAST_PATCH_LOCATION - reg))
			return false;
		patchVar[reg] = Global(hull ? ScOutput : ScInput, Type(T_FLOAT, 4));
		Emit(decorations, OpDecorate, patchVar[reg], DecLocation, LAST_PATCH_LOCATION - reg);
		Emit(decorations, OpDecorate, patchVar[reg], DecPatch);
		iface.patchConstants |= 1u << reg;
		return true;
	}

	// A fork or join phase output that is a tessellation factor: component <component> of patch register <reg>.
	bool DeclareFactor(u32 reg, u32 mask, u32 name)
	{
		if (!DeclarePatchConstant(reg))
			return false;
		if (Popcount(mask) != 1)
			return Fail("tessellation factor declared on more than one component", 0);
		if (factorCount == 8)
			return Fail("too many tessellation factors", 0);
		u32 component = 0;
		while (!(mask & (1u << component)))
			++component;
		for (u32 i = 0; i < factorCount; ++i)
			if (factors[i].name == name)
				return Fail("tessellation factor declared twice", 0);
		factors[factorCount++] = {u8(reg), u8(component), u8(name)};
		if (!tessOuterVar)
		{
			tessOuterVar = BuiltIn(ScOutput, ArrayOf(Scalar(T_FLOAT), 4), BuiltInTessLevelOuter, true);
			tessInnerVar = BuiltIn(ScOutput, ArrayOf(Scalar(T_FLOAT), 2), BuiltInTessLevelInner, true);
		}
		return true;
	}

	u32 InvocationId()
	{
		if (!invocationIdVar)
			invocationIdVar = BuiltIn(ScInput, Scalar(T_INT), BuiltInInvocationId);
		const u32 id = NewId();
		Emit(body, OpLoad, Scalar(T_INT), id, invocationIdVar);
		return id;
	}

	// a scalar system value as a register: x, then zeros
	Value ScalarRegister(u32 scalar, BaseType type)
	{
		const u32 zero = Constant(type, 0), id = NewId();
		Emit(body, OpCompositeConstruct, Type(type, 4), id, scalar, zero, zero, zero);
		return {id, type, 4};
	}

	// A StorageBuffer block of uint words, at (set, binding): t registers read-only, u registers read-write (a globally
	// coherent UAV's writes are seen by other thread groups: Coherent).
	u32 WordBlock(u32 set, u32 binding, bool writable, bool coherent)
	{
		const u32 array = NewId(), block = NewId();
		Emit(globals, OpTypeRuntimeArray, array, Scalar(T_UINT));
		Emit(decorations, OpDecorate, array, DecArrayStride, 4);
		Emit(globals, OpTypeStruct, block, array);
		Emit(decorations, OpDecorate, block, DecBlock);
		Emit(decorations, OpMemberDecorate, block, 0, DecOffset, 0);
		if (!writable)
			Emit(decorations, OpMemberDecorate, block, 0, DecNonWritable);
		const u32 var = Global(ScStorageBuffer, block);
		Emit(decorations, OpDecorate, var, DecDescriptorSet, set);
		Emit(decorations, OpDecorate, var, DecBinding, binding);
		if (coherent)
			Emit(decorations, OpDecorate, var, DecCoherent);
		return var;
	}

	// t<reg> as a raw buffer (ByteAddressBuffer, stride 0) or a structured one (StructuredBuffer): a read-only storage
	// buffer of uint.
	bool DeclareRawBuffer(u32 reg, u32 stride = 0)
	{
		if (reg >= 32)
			return Fail("raw buffer register out of range", 0);
		if (stride & 3)
			return Fail("structured buffer stride not a whole number of words", 0);
		rawStride[reg] = stride;
		if (rawVar[reg])
			return true;
		rawVar[reg] = WordBlock(bindings.bufferSet, bindings.bufferBinding + reg, false, false);
		iface.rawBuffers |= 1u << reg;
		return true;
	}

	// u<reg>: a raw (RWByteAddressBuffer) or structured (RWStructuredBuffer) unordered access view.
	bool DeclareUav(u32 reg, u32 stride, bool coherent)
	{
		if (!compute)
			return Fail("an unordered access view outside a compute shader", 0);
		if (reg >= 8 || uavVar[reg])
			return Fail("unordered access view register", 0);
		if (stride & 3)
			return Fail("structured buffer stride not a whole number of words", 0);
		uavStride[reg] = stride;
		uavVar[reg] = WordBlock(bindings.uavSet, bindings.uavBinding + reg, true, coherent);
		iface.uavBuffers |= 1u << reg;
		return true;
	}

	// g<reg>: thread group shared memory of `words` words (raw: stride 0).
	bool DeclareTgsm(u32 reg, u32 stride, u32 words)
	{
		if (!compute || reg >= 32 || tgsmVar[reg] || !words || words > 8192 || (stride & 3))
			return Fail("thread group shared memory declaration", 0);
		tgsmStride[reg] = stride;
		tgsmWords[reg] = words;
		tgsmVar[reg] = Global(ScWorkgroup, ArrayOf(Scalar(T_UINT), words));
		return true;
	}

	// vThreadID, vThreadGroupID, vThreadIDInGroup, vThreadIDInGroupFlattened.
	bool DeclareThreadInput(u32 type)
	{
		if (!compute || type < OT_INPUT_THREAD_ID || type > OT_INPUT_THREAD_ID_IN_GROUP_FLATTENED)
			return Fail("compute shader input", 0);
		const u32 k = type - OT_INPUT_THREAD_ID;
		static const u32 builtIns[4] = {BuiltInGlobalInvocationId, BuiltInWorkgroupId, BuiltInLocalInvocationId,
		                                BuiltInLocalInvocationIndex};
		if (!threadIdVar[k])
			threadIdVar[k] = BuiltIn(ScInput, k == 3 ? Scalar(T_UINT) : Type(T_UINT, 3), builtIns[k]);
		return true;
	}

	bool ThreadInput(const Instruction &in, u32 type, Value &out)
	{
		const u32 k = type - OT_INPUT_THREAD_ID;
		if (!threadIdVar[k])
			return Fail("undeclared thread id input", in.offset);
		const u32 id = NewId();
		if (k == 3)
		{
			Emit(body, OpLoad, Scalar(T_UINT), id, threadIdVar[k]);
			out = ScalarRegister(id, T_UINT);
			return true;
		}
		Emit(body, OpLoad, Type(T_UINT, 3), id, threadIdVar[k]);
		const u32 whole = NewId();
		Emit(body, OpCompositeConstruct, Type(T_UINT, 4), whole, Extract(id, 0), Extract(id, 1), Extract(id, 2),
		     Constant(T_UINT, 0));
		out = {whole, T_UINT, 4};
		return true;
	}

	u32 Extract(u32 vector, u32 component)
	{
		const u32 id = NewId();
		Emit(body, OpCompositeExtract, Scalar(T_UINT), id, vector, component);
		return id;
	}

	// ---- buffers of words: t, u and g registers ----
	struct WordBuffer
	{
		u32 var, storage, stride, words;  // words: g registers' size; storage buffers' comes from OpArrayLength
		bool writable;
	};

	bool BufferOperand(const Instruction &in, const Operand &o, bool write, WordBuffer &b)
	{
		const u32 reg = o.index[0].immediate;
		if (o.dimension != 1 || o.index[0].relative >= 0)
			return Fail("buffer register at a computed index", in.offset);
		if (o.type == OT_RESOURCE && !write && reg < 32 && rawVar[reg])
			b = {rawVar[reg], ScStorageBuffer, rawStride[reg], 0, false};
		else if (o.type == OT_UNORDERED_ACCESS_VIEW && reg < 8 && uavVar[reg])
			b = {uavVar[reg], ScStorageBuffer, uavStride[reg], 0, true};
		else if (o.type == OT_THREAD_GROUP_SHARED_MEMORY && reg < 32 && tgsmVar[reg])
			b = {tgsmVar[reg], ScWorkgroup, tgsmStride[reg], tgsmWords[reg], true};
		else
			return Fail(write ? "a write to something not declared as a writable raw or structured buffer"
			                  : "a read from something not declared as a raw or structured buffer", in.offset);
		return true;
	}

	u32 WordCount(const WordBuffer &b)
	{
		if (b.storage == ScWorkgroup)
			return Constant(T_UINT, b.words);
		const u32 length = NewId();
		Emit(body, OpArrayLength, Scalar(T_UINT), length, b.var, 0);
		return length;
	}

	u32 WordPointer(const WordBuffer &b, u32 index)
	{
		const u32 pointer = NewId();
		if (b.storage == ScWorkgroup)
			Emit(body, OpAccessChain, Pointer(ScWorkgroup, Scalar(T_UINT)), pointer, b.var, index);
		else
			Emit(body, OpAccessChain, Pointer(ScStorageBuffer, Scalar(T_UINT)), pointer, b.var, Constant(T_INT, 0),
			     index);
		return pointer;
	}

	// The first word an access reaches: a raw buffer's byte address / 4; a structured one's (index * stride + byte
	// offset) / 4, the index and offset in the operand's first two components (an atomic's address) or in two
	// operands (ld_structured, store_structured).
	Value FirstWord(const Instruction &in, const WordBuffer &b, u32 operand, bool twoOperands)
	{
		Value bytes;
		if (!b.stride)
			bytes = Scalar(in, operand, T_UINT);
		else
		{
			Value index, offset;
			if (twoOperands)
			{
				index = Scalar(in, operand, T_UINT);
				offset = Scalar(in, operand + 1, T_UINT);
			}
			else
			{
				const Value both = Leading(in, operand, 2, T_UINT);
				static const u8 x[1] = {0}, y[1] = {1};
				index = Shuffle(both, x, 1);
				offset = Shuffle(both, y, 1);
			}
			bytes = Binary(OpIAdd, T_UINT, Binary(OpIMul, T_UINT, index, {Constant(T_UINT, b.stride), T_UINT, 1}),
			               offset);
		}
		return Binary(OpShiftRightLogical, T_UINT, bytes, {Constant(T_UINT, 2), T_UINT, 1});
	}

	// if (index < the buffer's words) { ... }: what Direct3D does with an access past the end (reads give 0, writes
	// and atomics do nothing). Returns the merge label; the caller emits the guarded code, then EndInside.
	u32 BeginInside(const WordBuffer &b, u32 index)
	{
		const u32 inside = NewId(), taken = NewId(), next = NewId();
		Emit(body, OpULessThan, Scalar(T_BOOL), inside, index, WordCount(b));
		Emit(body, OpSelectionMerge, next, 0);
		Emit(body, OpBranchConditional, inside, taken, next);
		Label(taken);
		return next;
	}

	void EndInside(u32 next)
	{
		Branch(next);
		Label(next);
	}

	// `count` words from `first` + components[i] into a uint4's leading components (0 past the end)
	Value LoadWords(const WordBuffer &b, Value first, const u8 *components, u32 count)
	{
		const u32 words = NewId();
		Emit(locals, OpVariable, Pointer(ScFunction, Type(T_UINT, 4)), words, ScFunction);
		Emit(body, OpStore, words, Splat(T_UINT, 4, 0));
		for (u32 i = 0; i < count; ++i)
		{
			const Value index = Binary(OpIAdd, T_UINT, first, {Constant(T_UINT, components[i]), T_UINT, 1});
			const u32 next = BeginInside(b, index.id);
			const u32 word = NewId(), slot = NewId();
			Emit(body, OpLoad, Scalar(T_UINT), word, WordPointer(b, index.id));
			Emit(body, OpAccessChain, Pointer(ScFunction, Scalar(T_UINT)), slot, words, Constant(T_INT, i));
			Emit(body, OpStore, slot, word);
			EndInside(next);
		}
		const u32 loaded = NewId();
		Emit(body, OpLoad, Type(T_UINT, 4), loaded, words);
		return {loaded, T_UINT, 4};
	}

	// ld_raw / ld_structured dest, address..., buffer: the words at the first word + c for each destination
	// component, c the buffer operand's swizzle for that component.
	bool LoadBuffer(const Instruction &in, bool structured)
	{
		if (!Needs(in, structured ? 4 : 3))
			return false;
		const Operand &dest = in.operands[0];
		const Operand &resource = in.operands[structured ? 3 : 2];
		WordBuffer b;
		if (!BufferOperand(in, resource, false, b))
			return false;
		if ((b.stride != 0) != structured)
			return Fail(structured ? "ld_structured from a raw buffer" : "ld_raw from a structured buffer", in.offset);
		const u32 n = Popcount(DestMask(dest));
		if (!n)
			return true;
		u8 components[4];
		const u32 count = ComponentsForMask(resource, DestMask(dest), components);
		const Value first = FirstWord(in, b, 1, true);
		static const u8 leading[4] = {0, 1, 2, 3};
		return Write(in, dest, Shuffle(LoadWords(b, first, components, count), leading, count));
	}

	// store_raw / store_structured buffer (its mask: the words written), address..., value: word first + i gets the
	// value's next component for each component i of the mask.
	bool StoreBuffer(const Instruction &in, bool structured)
	{
		if (!Needs(in, structured ? 4 : 3))
			return false;
		const Operand &target = in.operands[0];
		WordBuffer b;
		if (!BufferOperand(in, target, true, b))
			return false;
		if ((b.stride != 0) != structured)
			return Fail(structured ? "store_structured to a raw buffer" : "store_raw to a structured buffer", in.offset);
		const u32 mask = target.components == 4 && target.selection == SEL_MASK ? target.mask : 0;
		if (!mask)
			return Fail("buffer store without a write mask", in.offset);
		const Value first = FirstWord(in, b, 1, true);
		const Value value = SourceFor(in, structured ? 3 : 2, target, T_UINT);
		u32 k = 0;
		for (u32 i = 0; i < 4; ++i)
		{
			if (!(mask & (1u << i)))
				continue;
			const Value index = Binary(OpIAdd, T_UINT, first, {Constant(T_UINT, i), T_UINT, 1});
			const u32 word = value.count == 1 ? value.id : Extract(value.id, k);
			++k;
			const u32 next = BeginInside(b, index.id);
			Emit(body, OpStore, WordPointer(b, index.id), word);
			EndInside(next);
		}
		return true;
	}

	// atomic_* buffer, address, value(s) and imm_atomic_* dest, buffer, address, value(s): one word, read, changed and
	// written without another thread between; imm_ returns what it held. Past the end: nothing changes and 0 is
	// returned.
	bool Atomic(const Instruction &in)
	{
		const bool immediate = in.opcode >= OP_IMM_ATOMIC_IADD;
		const u32 kind = immediate ? in.opcode - OP_IMM_ATOMIC_IADD : in.opcode - OP_ATOMIC_AND;
		// atomic_: and or xor cmp_store iadd imax imin umax umin; imm_atomic_: iadd and or xor exch cmp_exch imax
		// imin umax umin
		static const u32 plainOps[9] = {OpAtomicAnd, OpAtomicOr, OpAtomicXor, OpAtomicCompareExchange, OpAtomicIAdd,
		                                OpAtomicSMax, OpAtomicSMin, OpAtomicUMax, OpAtomicUMin};
		static const u32 immOps[10] = {OpAtomicIAdd, OpAtomicAnd, OpAtomicOr, OpAtomicXor, OpAtomicExchange,
		                               OpAtomicCompareExchange, OpAtomicSMax, OpAtomicSMin, OpAtomicUMax, OpAtomicUMin};
		const u32 op = immediate ? immOps[kind] : plainOps[kind];
		const bool compare = op == OpAtomicCompareExchange;
		const u32 first = immediate ? 1 : 0;  // the buffer operand
		if (!Needs(in, first + (compare ? 4 : 3)))
			return false;
		WordBuffer b;
		if (!BufferOperand(in, in.operands[first], true, b))
			return false;
		const Value index = FirstWord(in, b, first + 1, false);
		const Value value = Scalar(in, first + (compare ? 3 : 2), T_UINT);
		const Value comparator = compare ? Scalar(in, first + 2, T_UINT) : Value{0, T_UINT, 1};
		const u32 scope = Constant(T_UINT, b.storage == ScWorkgroup ? ScopeWorkgroup : ScopeDevice);
		const u32 relaxed = Constant(T_UINT, 0);
		u32 result = 0;
		if (immediate)
		{
			result = NewId();
			Emit(locals, OpVariable, Pointer(ScFunction, Scalar(T_UINT)), result, ScFunction);
			Emit(body, OpStore, result, Constant(T_UINT, 0));
		}
		const u32 next = BeginInside(b, index.id);
		const u32 pointer = WordPointer(b, index.id), original = NewId();
		if (compare)
			Emit(body, op, Scalar(T_UINT), original, pointer, scope, relaxed, relaxed, value.id, comparator.id);
		else
			Emit(body, op, Scalar(T_UINT), original, pointer, scope, relaxed, value.id);
		if (immediate)
			Emit(body, OpStore, result, original);
		EndInside(next);
		if (!immediate)
			return true;
		const Operand &dest = in.operands[0];
		const u32 n = Popcount(DestMask(dest));
		if (!n)
			return true;
		const u32 loaded = NewId();
		Emit(body, OpLoad, Scalar(T_UINT), loaded, result);
		return Write(in, dest, Splat({loaded, T_UINT, 1}, n));
	}

	// sync: a barrier for the thread group's threads (OpControlBarrier) and/or a memory barrier on shared memory
	// (thread group) and unordered access views (thread group or device scope).
	bool Sync(const Instruction &in)
	{
		const u32 flags = (in.token >> 11) & 0xF;  // threads in group, shared memory, UAVs (group), UAVs (global)
		if (!compute)
			return Fail("sync outside a compute shader", in.offset);
		u32 semantics = 0;
		if (flags & 2)
			semantics |= SemWorkgroupMemory;
		if (flags & 0xC)
			semantics |= SemUniformMemory;
		if (semantics)
			semantics |= SemAcquireRelease;
		const u32 memoryScope = Constant(T_UINT, (flags & 8) ? ScopeDevice : ScopeWorkgroup);
		if (flags & 1)
			Emit(body, OpControlBarrier, Constant(T_UINT, ScopeWorkgroup), memoryScope, Constant(T_UINT, semantics));
		else if (semantics)
			Emit(body, OpMemoryBarrier, memoryScope, Constant(T_UINT, semantics));
		return true;
	}

	// bufinfo dest, buffer: a raw buffer's size in bytes, a structured one's element count, in every written component
	bool BufInfo(const Instruction &in)
	{
		if (!Needs(in, 2))
			return false;
		WordBuffer b;
		if (!BufferOperand(in, in.operands[1], in.operands[1].type != OT_RESOURCE, b) || b.storage == ScWorkgroup)
			return Fail("bufinfo of something not a raw or structured buffer", in.offset);
		const u32 n = Popcount(DestMask(in.operands[0]));
		if (!n)
			return true;
		const Value bytes = Binary(OpShiftLeftLogical, T_UINT, {WordCount(b), T_UINT, 1}, {Constant(T_UINT, 2), T_UINT, 1});
		const Value info = b.stride ? Binary(OpUDiv, T_UINT, bytes, {Constant(T_UINT, b.stride), T_UINT, 1}) : bytes;
		return Write(in, in.operands[0], Splat(info, n));
	}

	// The compute shader instructions, and the integer ones its code uses. handled: the opcode is one of them.
	bool CompileCompute(const Instruction &in, bool &handled)
	{
		handled = true;
		const Operand &dest = in.operands[0];
		const u32 n = Popcount(DestMask(dest));
		const u8 c = u8(n);
		auto k = [&](u32 bits) { return Value{Splat(T_UINT, n, bits), T_UINT, c}; };
		switch (in.opcode)
		{
		case OP_LD_STRUCTURED:
			return LoadBuffer(in, true);
		case OP_STORE_RAW: case OP_STORE_STRUCTURED:
			return StoreBuffer(in, in.opcode == OP_STORE_STRUCTURED);
		case OP_SYNC:
			return Sync(in);
		case OP_BUFINFO:
			return BufInfo(in);
		case OP_IMM_ATOMIC_ALLOC: case OP_IMM_ATOMIC_CONSUME:
			return Fail("append / consume buffer counter", in.offset);
		case OP_LD_UAV_TYPED: case OP_STORE_UAV_TYPED:
			return Fail("typed unordered access view", in.offset);
		case OP_UDIV:
		{
			// udiv quotient, remainder, a, b: Direct3D gives 0xFFFFFFFF for both when b is 0
			if (!Needs(in, 4))
				return false;
			for (u32 which = 0; which < 2; ++which)
			{
				const Operand &out = in.operands[which];
				const u32 m = Popcount(DestMask(out));
				if (!m)
					continue;
				const Value a = SourceFor(in, 2, out, T_UINT), b = SourceFor(in, 3, out, T_UINT);
				const Value zero = {Splat(T_UINT, m, 0), T_UINT, u8(m)};
				const Value all = {Splat(T_UINT, m, 0xFFFFFFFFu), T_UINT, u8(m)};
				const Value byZero = Binary(OpIEqual, T_BOOL, b, zero);
				// a divisor of 1 where it is 0, so the division itself is defined
				const Value safe = Select(byZero, {Splat(T_UINT, m, 1), T_UINT, u8(m)}, b);
				const Value r = Binary(which ? OpUMod : OpUDiv, T_UINT, a, safe);
				if (!Write(in, out, Select(byZero, all, r)))
					return false;
			}
			return true;
		}
		case OP_UMUL:
		{
			// umul high, low, a, b
			if (!Needs(in, 4))
				return false;
			for (u32 which = 0; which < 2; ++which)
			{
				const Operand &out = in.operands[which];
				const u32 m = Popcount(DestMask(out));
				if (!m)
					continue;
				const Value a = SourceFor(in, 2, out, T_UINT), b = SourceFor(in, 3, out, T_UINT);
				if (which == 1)
				{
					if (!Write(in, out, Binary(OpIMul, T_UINT, a, b)))
						return false;
					continue;
				}
				const u32 pair = NewId(), type = NewId(), high = NewId();
				Emit(globals, OpTypeStruct, type, Type(T_UINT, m), Type(T_UINT, m));
				Emit(body, OpUMulExtended, type, pair, a.id, b.id);
				Emit(body, OpCompositeExtract, Type(T_UINT, m), high, pair, 1);
				if (!Write(in, out, {high, T_UINT, u8(m)}))
					return false;
			}
			return true;
		}
		case OP_UMAD:
		{
			if (!Needs(in, 4))
				return false;
			if (!n)
				return true;
			const Value product = Binary(OpIMul, T_UINT, Source(in, 1, T_UINT), Source(in, 2, T_UINT));
			return Write(in, dest, Binary(OpIAdd, T_UINT, product, Source(in, 3, T_UINT)));
		}
		case OP_COUNTBITS: case OP_BFREV:
		{
			if (!Needs(in, 2))
				return false;
			if (!n)
				return true;
			return Write(in, dest, Unary(in.opcode == OP_COUNTBITS ? OpBitCount : OpBitReverse, T_UINT,
			                             Source(in, 1, T_UINT)));
		}
		case OP_FIRSTBIT_LO:
		{
			// the lowest set bit's index, 0xFFFFFFFF for 0 (FindILsb's -1)
			if (!Needs(in, 2))
				return false;
			if (!n)
				return true;
			return Write(in, dest, Cast(Ext(GlslFindILsb, T_INT, n, Source(in, 1, T_UINT).id), T_UINT));
		}
		case OP_FIRSTBIT_HI: case OP_FIRSTBIT_SHI:
		{
			// Counted from the most significant bit: the first set bit (hi), or the first bit that differs from the
			// sign (shi); 0xFFFFFFFF when there is none (0; for shi also 0xFFFFFFFF). FindUMsb / FindSMsb count from
			// the least significant bit and give -1 for none.
			if (!Needs(in, 2))
				return false;
			if (!n)
				return true;
			const bool sign = in.opcode == OP_FIRSTBIT_SHI;
			const Value v = Source(in, 1, sign ? T_INT : T_UINT);
			const Value msb = Cast(Ext(sign ? GlslFindSMsb : GlslFindUMsb, T_INT, n, v.id), T_UINT);
			const Value none = Binary(OpIEqual, T_BOOL, msb, k(0xFFFFFFFFu));
			return Write(in, dest, Select(none, k(0xFFFFFFFFu), Binary(OpISub, T_UINT, k(31), msb)));
		}
		case OP_IBFE:
		{
			// ibfe dest, width, offset, source (Direct3D's definition): 0 if width & 31 is 0; else if width + offset
			// < 32, (source << (32 - (width + offset))) >> (32 - width) arithmetic; else source >> offset arithmetic
			if (!Needs(in, 4))
				return false;
			if (!n)
				return true;
			const Value five = k(31), thirtyTwo = k(32);
			const Value width = Binary(OpBitwiseAnd, T_UINT, Source(in, 1, T_UINT), five);
			const Value offset = Binary(OpBitwiseAnd, T_UINT, Source(in, 2, T_UINT), five);
			const Value source = Source(in, 3, T_INT);
			const Value sum = Binary(OpIAdd, T_UINT, width, offset);
			const Value left = Binary(OpBitwiseAnd, T_UINT, Binary(OpISub, T_UINT, thirtyTwo, sum), five);
			const Value right = Binary(OpBitwiseAnd, T_UINT, Binary(OpISub, T_UINT, thirtyTwo, width), five);
			const Value inside = Binary(OpShiftRightArithmetic, T_INT,
				Binary(OpShiftLeftLogical, T_INT, source, left), right);
			const Value past = Binary(OpShiftRightArithmetic, T_INT, source, offset);
			const Value fits = Binary(OpULessThan, T_BOOL, sum, thirtyTwo);
			const Value empty = Binary(OpIEqual, T_BOOL, width, k(0));
			return Write(in, dest, Select(empty, k(0), Cast(Select(fits, inside, past), T_UINT)));
		}
		}
		if ((in.opcode >= OP_ATOMIC_AND && in.opcode <= OP_ATOMIC_UMIN) ||
			(in.opcode >= OP_IMM_ATOMIC_IADD && in.opcode <= OP_IMM_ATOMIC_UMIN))
			return Atomic(in);
		handled = false;
		return false;
	}

	// The hull shader's entry point: the control point phase (or a pass-through) for this invocation's control point;
	// then, once every invocation has written its control point, invocation 0 runs the fork and join phases and
	// writes the patch constants and the tessellation factors.
	bool HullMain(const u8 *inputTypes)
	{
		if (!cpInputCount || !cpOutputCount || !iface.tessDomain || !iface.tessPartitioning || !iface.tessOutput)
			return Fail("hull shader without its control point counts or tessellator setup", 0);
		if (iface.tessPartitioning == SHADER_PARTITION_POW2)
			return Fail("pow2 partitioning (no Vulkan spacing rounds to powers of two)", 0);
		if ((iface.tessDomain == SHADER_DOMAIN_ISOLINE) != (iface.tessOutput == SHADER_OUTPUT_LINE) &&
			iface.tessOutput != SHADER_OUTPUT_POINT)
			return Fail("tessellator output primitive for the domain", 0);
		locals.count = body.count = 0;
		terminated = false;
		u32 cpPhase = 0;
		bool patchPhases = false;
		for (u32 i = 0; i < phaseCount; ++i)
		{
			if (phaseKind[i] == 1)
				cpPhase = phaseFunction[i];
			patchPhases |= phaseKind[i] >= 2;
		}
		if (cpPhase)
		{
			const u32 id = NewId();
			Emit(body, OpFunctionCall, typeVoid, id, cpPhase);
		}
		else
		{
			// no control point phase: the input control points pass through (Direct3D requires the counts to match),
			// every register of the input signature
			if (cpInputCount != cpOutputCount)
				return Fail("pass-through hull shader with different control point counts", 0);
			for (u32 reg = 0; reg < 32; ++reg)
			{
				if (!inputTypes[reg])
					continue;
				if (!DeclareControlPointInput(reg) || !DeclareControlPointOutput(reg))
					return false;
				const u32 invocation = InvocationId();
				const u32 from = NewId(), value = NewId(), to = NewId();
				Emit(body, OpAccessChain, Pointer(ScInput, Type(T_FLOAT, 4)), from, cpInputVar[reg], invocation);
				Emit(body, OpLoad, Type(T_FLOAT, 4), value, from);
				Emit(body, OpAccessChain, Pointer(ScOutput, Type(T_FLOAT, 4)), to, cpOutputVar[reg], invocation);
				Emit(body, OpStore, to, value);
			}
		}
		if (patchPhases)
		{
			Emit(body, OpControlBarrier, Constant(T_UINT, 2), Constant(T_UINT, 4), Constant(T_UINT, 0));  // workgroup
			const u32 first = NewId(), taken = NewId(), next = NewId();
			Emit(body, OpIEqual, Scalar(T_BOOL), first, InvocationId(), Constant(T_INT, 0));
			Emit(body, OpSelectionMerge, next, 0);
			Emit(body, OpBranchConditional, first, taken, next);
			Label(taken);
			for (u32 i = 0; i < phaseCount; ++i)
			{
				if (phaseKind[i] < 2)
					continue;
				for (u32 instance = 0; instance < phaseInstances[i]; ++instance)
				{
					if (forkInstanceVar)
						Emit(body, OpStore, forkInstanceVar, Constant(T_UINT, instance));
					const u32 id = NewId();
					Emit(body, OpFunctionCall, typeVoid, id, phaseFunction[i]);
				}
			}
			for (u32 reg = 0; reg < 32; ++reg)
				if (patchVar[reg])
				{
					const u32 value = NewId();
					Emit(body, OpLoad, Type(T_FLOAT, 4), value, patchReg[reg]);
					Emit(body, OpStore, patchVar[reg], value);
				}
			// factors, clamped to the declared maximum (64 when none is declared); a NaN stays a NaN (the patch is
			// culled, in Direct3D and Vulkan alike)
			float maxFactor = iface.maxTessFactor ? iface.maxTessFactor : 64.0f;
			u32 maxBits;
			memcpy(&maxBits, &maxFactor, 4);
			for (u32 i = 0; i < factorCount; ++i)
			{
				static const u8 outer[12] = {0, 1, 2, 3, 0xFF, 0xFF, 0, 1, 2, 0xFF, 1, 0};  // names 11..22
				static const u8 inner[12] = {0xFF, 0xFF, 0xFF, 0xFF, 0, 1, 0xFF, 0xFF, 0xFF, 0, 0xFF, 0xFF};
				const u32 k = factors[i].name - NAME_FINAL_QUAD_U_EQ_0_EDGE;
				const bool isOuter = outer[k] != 0xFF;
				const u32 reg = factors[i].reg;
				const u32 vec = NewId(), f = NewId(), above = NewId(), clamped = NewId(), to = NewId();
				Emit(body, OpLoad, Type(T_FLOAT, 4), vec, patchReg[reg]);
				Emit(body, OpCompositeExtract, Scalar(T_FLOAT), f, vec, factors[i].component);
				Emit(body, OpFOrdGreaterThan, Scalar(T_BOOL), above, f, Constant(T_FLOAT, maxBits));
				Emit(body, OpSelect, Scalar(T_FLOAT), clamped, above, Constant(T_FLOAT, maxBits), f);
				Emit(body, OpAccessChain, Pointer(ScOutput, Scalar(T_FLOAT)), to, isOuter ? tessOuterVar : tessInnerVar,
				     Constant(T_INT, isOuter ? outer[k] : inner[k]));
				Emit(body, OpStore, to, clamped);
			}
			Branch(next);
			Label(next);
		}
		Emit(body, OpReturn);
		terminated = true;
		return true;
	}

	// dcl_input / dcl_output in a hull or domain shader
	bool DeclareTessellationIO(bool input, const Operand &o, bool named, u32 name, u32 offset)
	{
		if (hull && phase == 0)
			return Fail("input or output declared outside a phase", offset);
		if (!input)
		{
			if (o.type != OT_OUTPUT || o.dimension != 1)
				return Fail("output declaration operand", offset);
			const u32 reg = o.index[0].immediate;
			if (domain)
			{
				if (named && name != NAME_POSITION)
					return Fail("domain shader system-value output other than the position", offset);
				return DeclareOutput(reg, named);
			}
			if (phase == 1)
				return named ? Fail("system-value output control point", offset) : DeclareControlPointOutput(reg);
			if (!named)
				return DeclarePatchData(reg);
			if (name < NAME_FINAL_QUAD_U_EQ_0_EDGE || name > NAME_FINAL_LINE_DENSITY)
				return Fail("patch constant system value other than a tessellation factor", offset);
			return DeclareFactor(reg, o.mask, name);
		}
		switch (o.type)
		{
		case OT_INPUT:
			if (!hull || phase != 1 || o.dimension != 2 || named)
				return Fail("input declaration operand", offset);
			return DeclareControlPointInput(o.index[1].immediate);
		case OT_INPUT_CONTROL_POINT:
			if (o.dimension != 2 || named)
				return Fail("input control point declaration", offset);
			return DeclareControlPointInput(o.index[1].immediate);
		case OT_OUTPUT_CONTROL_POINT:
			if (!hull || phase < 2 || o.dimension != 2 || named)
				return Fail("output control point declaration", offset);
			return DeclareControlPointOutput(o.index[1].immediate);
		case OT_OUTPUT_CONTROL_POINT_ID:
			if (!hull || phase != 1)
				return Fail("output control point id outside the control point phase", offset);
			return true;
		case OT_INPUT_PRIMITIVEID:
			if (!primitiveIdVar)
				primitiveIdVar = BuiltIn(ScInput, Scalar(T_INT), BuiltInPrimitiveId);
			return true;
		case OT_INPUT_FORK_INSTANCE_ID: case OT_INPUT_JOIN_INSTANCE_ID:
			if (!hull || phase != (o.type == OT_INPUT_FORK_INSTANCE_ID ? 2u : 3u))
				return Fail("fork or join instance id outside its phase", offset);
			if (!forkInstanceVar)
				forkInstanceVar = Global(ScPrivate, Scalar(T_UINT));
			return true;
		case OT_INPUT_PATCH_CONSTANT:
			if (o.dimension != 1)
				return Fail("patch constant declaration", offset);
			if (hull)
			{
				// a join phase reads what the fork phases wrote
				if (phase != 3 || !patchReg[o.index[0].immediate & 31])
					return Fail("patch constant read before it is written", offset);
				return true;
			}
			if (named)
				return Fail("domain shader reads a tessellation factor", offset);
			return DeclarePatchData(o.index[0].immediate);
		case OT_INPUT_DOMAIN_POINT:
			if (!domain)
				return Fail("domain point outside a domain shader", offset);
			if (!tessCoordVar)
				tessCoordVar = BuiltIn(ScInput, Type(T_FLOAT, 3), BuiltInTessCoord);
			return true;
		}
		return Fail("input declaration operand", offset);
	}

	// Phases. Each control point, fork or join phase is a function: its temps are its own, `ret` returns from it.
	void FinishFunction()
	{
		if (!phaseCount || phaseKind[phaseCount - 1] == 0)
			return;
		if (scopeCount)
		{
			Fail("unclosed if or loop", 0);
			return;
		}
		if (!terminated)
			Emit(body, OpReturn);
		Emit(functions, OpFunction, typeVoid, phaseFunction[phaseCount - 1], 0, typeFunction);
		Emit(functions, OpLabel, NewId());
		Words *const parts[2] = {&locals, &body};
		for (Words *w : parts)
			for (u32 i = 0; i < w->count; ++i)
				Push(functions, w->data[i]);
		Emit(functions, OpFunctionEnd);
		locals.count = body.count = 0;
	}

	bool BeginPhase(u32 kind)
	{
		FinishFunction();
		if (phaseCount == 64)
			return Fail("too many phases", 0);
		if (kind == 1 && phaseCount && phaseKind[phaseCount - 1] != 0)
			return Fail("control point phase after a fork or join phase", 0);
		if (kind == 2 && phaseCount && phaseKind[phaseCount - 1] == 3)
			return Fail("fork phase after a join phase", 0);
		phase = kind;
		phaseKind[phaseCount] = kind;
		phaseInstances[phaseCount] = 1;
		phaseFunction[phaseCount] = kind ? NewId() : 0;
		++phaseCount;
		tempCount = 0;
		memset(indexable, 0, sizeof(indexable));
		terminated = false;
		return true;
	}

	bool DeclareSampler(u32 reg, bool comparison)
	{
		if (reg >= 32)
			return Fail("sampler register out of range", 0);
		if (!typeSampler)
		{
			typeSampler = NewId();
			Emit(globals, OpTypeSampler, typeSampler);
		}
		sampVar[reg] = Global(ScUniformConstant, typeSampler);
		Emit(decorations, OpDecorate, sampVar[reg], DecDescriptorSet, bindings.samplerSet);
		Emit(decorations, OpDecorate, sampVar[reg], DecBinding, bindings.samplerBinding + reg);
		iface.samplers |= 1u << reg;
		if (comparison)
			iface.compareSamplers |= 1u << reg;
		return true;
	}

	bool DeclareImmediateConstantBuffer(const u32 *data, u32 vec4s)
	{
		if (icbVar || !vec4s)
			return Fail("immediate constant buffer", 0);
		const u32 array = NewId();
		Emit(globals, OpTypeArray, array, Type(T_UINT, 4), Constant(T_UINT, vec4s));
		u32 *rows = static_cast<u32 *>(ArenaAlloc(*arena, size_t(vec4s) * 4));
		if (!rows)
			return Fail("out of arena memory", 0);
		for (u32 i = 0; i < vec4s; ++i)
			rows[i] = ConstantVector(T_UINT, 4, data + 4 * i);
		const u32 value = NewId();
		Push(globals, ((3 + vec4s) << 16) | OpConstantComposite);
		Push(globals, array);
		Push(globals, value);
		for (u32 i = 0; i < vec4s; ++i)
			Push(globals, rows[i]);
		icbVar = NewId();
		Emit(globals, OpVariable, Pointer(ScPrivate, array), icbVar, ScPrivate, value);
		Interface(icbVar);
		icbCount = vec4s;
		return true;
	}

	// ---- instructions ----
	u32 SampledImage(const Instruction &in, u32 texture, u32 sampler)
	{
		if (texture >= 32 || !texVar[texture] || sampler >= 32 || !sampVar[sampler])
		{
			Fail("undeclared texture or sampler", in.offset);
			return 0;
		}
		const u32 image = NewId(), state = NewId(), combined = NewId();
		Emit(body, OpLoad, texType[texture], image, texVar[texture]);
		Emit(body, OpLoad, typeSampler, state, sampVar[sampler]);
		Emit(body, OpSampledImage, sampledImageTypes[texture], combined, image, state);
		return combined;
	}

	u32 CoordinateCount(u32 texture) const
	{
		const u32 dim = iface.textureDim[texture];
		return dim == SHADER_TEX_2D || dim == SHADER_TEX_2DMS ? 2 : 3;
	}

	u32 OffsetConstant(const Instruction &in, u32 texture)
	{
		u32 bits[3];
		for (u32 i = 0; i < 3; ++i)
			bits[i] = u32(in.texelOffset[i]);
		return ConstantVector(T_INT, iface.textureDim[texture] == SHADER_TEX_3D ? 3 : 2, bits);
	}

	bool Sample(const Instruction &in)
	{
		// dest, coordinate, texture, sampler[, lod | bias | reference | ddx, ddy]
		const u32 opcode = in.opcode;
		const u32 extra = opcode == OP_SAMPLE ? 0 : opcode == OP_SAMPLE_D ? 2 : 1;
		if (!Needs(in, 4 + extra))
			return false;
		const Operand &dest = in.operands[0];
		const u32 texture = in.operands[2].index[0].immediate, sampler = in.operands[3].index[0].immediate;
		const u32 combined = SampledImage(in, texture, sampler);
		if (failed)
			return false;
		const bool compare = opcode == OP_SAMPLE_C || opcode == OP_SAMPLE_C_LZ;
		if (iface.uintTextures >> texture & 1)
			return Fail("sample from a uint texture", in.offset);
		const bool implicit = opcode == OP_SAMPLE || opcode == OP_SAMPLE_B || opcode == OP_SAMPLE_C;
		if (implicit && !pixel)
			return Fail("implicit-derivative sample outside a pixel shader", in.offset);
		if (in.hasOffsets && iface.textureDim[texture] == SHADER_TEX_CUBE)
			return Fail("texel offset on a cube texture", in.offset);
		const u32 coords = CoordinateCount(texture);
		const Value coordinate = Leading(in, 1, coords, T_FLOAT);
		u32 operands[8], count = 0, imageMask = 0;
		u32 ordered[4], orderedCount = 0;  // image operands follow in the order of their mask bits
		if (opcode == OP_SAMPLE_B)
		{
			imageMask |= ImgBias;
			ordered[orderedCount++] = Scalar(in, 4, T_FLOAT).id;
		}
		if (opcode == OP_SAMPLE_L)
		{
			imageMask |= ImgLod;
			ordered[orderedCount++] = Scalar(in, 4, T_FLOAT).id;
		}
		if (opcode == OP_SAMPLE_C_LZ)
		{
			imageMask |= ImgLod;
			ordered[orderedCount++] = Constant(T_FLOAT, 0);
		}
		if (opcode == OP_SAMPLE_D)
		{
			imageMask |= ImgGrad;
			ordered[orderedCount++] = Leading(in, 4, coords, T_FLOAT).id;
			ordered[orderedCount++] = Leading(in, 5, coords, T_FLOAT).id;
		}
		if (in.hasOffsets)
		{
			imageMask |= ImgConstOffset;
			ordered[orderedCount++] = OffsetConstant(in, texture);
		}
		const u32 id = NewId();
		const u32 reference = compare ? Scalar(in, 4, T_FLOAT).id : 0;
		u32 op;
		if (compare)
			op = implicit ? OpImageSampleDrefImplicitLod : OpImageSampleDrefExplicitLod;
		else
			op = implicit ? OpImageSampleImplicitLod : OpImageSampleExplicitLod;
		operands[count++] = compare ? Scalar(T_FLOAT) : Type(T_FLOAT, 4);
		operands[count++] = id;
		operands[count++] = combined;
		operands[count++] = coordinate.id;
		if (compare)
			operands[count++] = reference;
		Push(body, ((1 + count + (imageMask ? 1 + orderedCount : 0)) << 16) | op);
		for (u32 i = 0; i < count; ++i)
			Push(body, operands[i]);
		if (imageMask)
		{
			Push(body, imageMask);
			for (u32 i = 0; i < orderedCount; ++i)
				Push(body, ordered[i]);
		}
		if (compare)
			return Write(in, dest, {id, T_FLOAT, 1});
		u8 components[4];
		const u32 n = ComponentsForMask(in.operands[2], DestMask(dest), components);
		if (!n)
			return true;
		return Write(in, dest, Shuffle({id, T_FLOAT, 4}, components, n));
	}

	bool Gather(const Instruction &in)
	{
		// gather4 dest, coordinate, texture, sampler.c: component c of the four texels bilinear filtering would use,
		// in the same order in Direct3D and Vulkan: (0, 1), (1, 1), (1, 0), (0, 0)
		if (!Needs(in, 4))
			return false;
		const Operand &dest = in.operands[0];
		const u32 texture = in.operands[2].index[0].immediate, sampler = in.operands[3].index[0].immediate;
		const u32 combined = SampledImage(in, texture, sampler);
		if (failed)
			return false;
		const u8 dim = iface.textureDim[texture];
		if (dim != SHADER_TEX_2D && dim != SHADER_TEX_2DARRAY && dim != SHADER_TEX_CUBE)
			return Fail("gather4 from this texture dimension", in.offset);
		if (in.hasOffsets && dim == SHADER_TEX_CUBE)
			return Fail("texel offset on a cube texture", in.offset);
		const BaseType type = iface.uintTextures >> texture & 1 ? T_UINT : T_FLOAT;
		u8 select[4];
		LeadingComponents(in.operands[3], 1, select);
		const Value coordinate = Leading(in, 1, CoordinateCount(texture), T_FLOAT);
		const u32 component = Constant(T_UINT, select[0]), id = NewId();
		if (in.hasOffsets)
			Emit(body, OpImageGather, Type(type, 4), id, combined, coordinate.id, component, ImgConstOffset,
			     OffsetConstant(in, texture));
		else
			Emit(body, OpImageGather, Type(type, 4), id, combined, coordinate.id, component);
		u8 components[4];
		const u32 n = ComponentsForMask(in.operands[2], DestMask(dest), components);
		if (!n)
			return true;
		return Write(in, dest, Shuffle({id, type, 4}, components, n));
	}

	bool Fetch(const Instruction &in)
	{
		// ld dest, address, texture; ld2dms dest, address, texture, sample
		const bool multisampled = in.opcode == OP_LD_MS;
		if (!Needs(in, multisampled ? 4 : 3))
			return false;
		const Operand &dest = in.operands[0];
		const u32 texture = in.operands[2].index[0].immediate;
		if (texture >= 32 || !texVar[texture])
			return Fail("undeclared texture", in.offset);
		if ((iface.textureDim[texture] == SHADER_TEX_2DMS) != multisampled || iface.textureDim[texture] == SHADER_TEX_CUBE)
			return Fail("fetch from this texture dimension", in.offset);
		if (in.hasOffsets && multisampled)
			return Fail("texel offset on a multisampled fetch", in.offset);
		const BaseType type = iface.uintTextures >> texture & 1 ? T_UINT : T_FLOAT;
		const Value address = Leading(in, 1, CoordinateCount(texture), T_INT);
		u32 detail;
		if (multisampled)
			detail = Scalar(in, 3, T_INT).id;
		else
		{
			// the mip level is the address's fourth component as written
			u8 component[4];
			LeadingComponents(in.operands[1], 4, component);
			detail = Read(in, in.operands[1], component + 3, 1, T_INT).id;
		}
		const u32 image = NewId(), id = NewId();
		Emit(body, OpLoad, texType[texture], image, texVar[texture]);
		if (in.hasOffsets)
			Emit(body, OpImageFetch, Type(type, 4), id, image, address.id, ImgLod | ImgConstOffset, detail,
			     OffsetConstant(in, texture));
		else
			Emit(body, OpImageFetch, Type(type, 4), id, image, address.id, multisampled ? ImgSample : ImgLod, detail);
		u8 components[4];
		const u32 n = ComponentsForMask(in.operands[2], DestMask(dest), components);
		if (!n)
			return true;
		return Write(in, dest, Shuffle({id, type, 4}, components, n));
	}

	Value FloatToInt(Value f)
	{
		// ftoi: toward zero, saturating, 0 for a NaN
		const u32 nan = NewId();
		Emit(body, OpIsNan, Type(T_BOOL, f.count), nan, f.id);
		const Value clamped = Ext(GlslNClamp, T_FLOAT, f.count, f.id, Splat(T_FLOAT, f.count, 0xCF000000u),
		                          Splat(T_FLOAT, f.count, 0x4EFFFFFFu));
		const Value converted = Unary(OpConvertFToS, T_INT, clamped);
		return Select({nan, T_BOOL, f.count}, {Splat(T_INT, f.count, 0), T_INT, f.count}, converted);
	}

	Value FloatToUInt(Value f)
	{
		// ftou: toward zero, saturating to [0, 2^32 - 1], 0 for a NaN (4294967040 is the largest float below 2^32)
		const u32 nan = NewId();
		Emit(body, OpIsNan, Type(T_BOOL, f.count), nan, f.id);
		const Value clamped = Ext(GlslNClamp, T_FLOAT, f.count, f.id, Splat(T_FLOAT, f.count, 0),
		                          Splat(T_FLOAT, f.count, 0x4F7FFFFFu));
		const Value converted = Unary(OpConvertFToU, T_UINT, clamped);
		return Select({nan, T_BOOL, f.count}, {Splat(T_UINT, f.count, 0), T_UINT, f.count}, converted);
	}

	bool QueryLod(const Instruction &in)
	{
		// lod dest, coordinate, texture, sampler: x the clamped level of detail, y the unclamped one, z and w 0
		if (!Needs(in, 4))
			return false;
		if (!pixel)
			return Fail("lod outside a pixel shader", in.offset);
		const Operand &dest = in.operands[0];
		const u32 texture = in.operands[2].index[0].immediate, sampler = in.operands[3].index[0].immediate;
		const u32 combined = SampledImage(in, texture, sampler);
		if (failed)
			return false;
		const Value coordinate = Leading(in, 1, CoordinateCount(texture), T_FLOAT);
		const u32 lod = NewId(), x = NewId(), y = NewId(), full = NewId();
		Emit(body, OpImageQueryLod, Type(T_FLOAT, 2), lod, combined, coordinate.id);
		Emit(body, OpCompositeExtract, Scalar(T_FLOAT), x, lod, 0);
		Emit(body, OpCompositeExtract, Scalar(T_FLOAT), y, lod, 1);
		const u32 zero = Constant(T_FLOAT, 0);
		Emit(body, OpCompositeConstruct, Type(T_FLOAT, 4), full, x, y, zero, zero);
		imageQuery = true;
		u8 components[4];
		const u32 n = ComponentsForMask(in.operands[2], DestMask(dest), components);
		if (!n)
			return true;
		return Write(in, dest, Shuffle({full, T_FLOAT, 4}, components, n));
	}

	bool QuerySize(const Instruction &in)
	{
		// resinfo[_uint | _rcpFloat] dest, mip, texture: width, height, depth or layers (else 0), mip count, as floats
		// or uints; _rcpFloat gives 1 / size for the sizes and not for the layers or the mip count. A mip past the
		// last gives 0 sizes.
		if (!Needs(in, 3))
			return false;
		const u32 returned = (in.token >> 11) & 3, texture = in.operands[2].index[0].immediate;
		if (texture >= 32 || !texVar[texture])
			return Fail("undeclared texture", in.offset);
		const u8 dim = iface.textureDim[texture];
		if (dim == SHADER_TEX_2DMS || returned == 3)
			return Fail("resinfo of this texture dimension", in.offset);
		const u32 sizes = dim == SHADER_TEX_3D || dim == SHADER_TEX_2DARRAY ? 3 : 2;
		const u32 image = NewId(), size = NewId(), levels = NewId(), zero = Constant(T_UINT, 0);
		const Value mip = Scalar(in, 1, T_UINT);
		Emit(body, OpLoad, texType[texture], image, texVar[texture]);
		Emit(body, OpImageQueryLevels, Scalar(T_UINT), levels, image);
		imageQuery = true;
		const Value inside = Binary(OpULessThan, T_BOOL, mip, {levels, T_UINT, 1});
		const Value valid = Select(inside, mip, {zero, T_UINT, 1});  // asking for another is undefined in Vulkan
		Emit(body, OpImageQuerySizeLod, Type(T_UINT, u8(sizes)), size, image, valid.id);
		u32 parts[4] = {0, 0, zero, levels};
		for (u32 i = 0; i < sizes; ++i)
		{
			const Value one = {NewId(), T_UINT, 1};
			Emit(body, OpCompositeExtract, Scalar(T_UINT), one.id, size, i);
			parts[i] = Select(inside, one, {zero, T_UINT, 1}).id;
		}
		if (returned != 2)
			for (u32 i = 0; i < 4; ++i)
			{
				Value f = Unary(OpConvertUToF, T_FLOAT, {parts[i], T_UINT, 1});
				if (returned == 1 && i < (dim == SHADER_TEX_3D ? 3u : 2u))
					f = Binary(OpFDiv, T_FLOAT, {Constant(T_FLOAT, 0x3F800000u), T_FLOAT, 1}, f);
				parts[i] = f.id;
			}
		const BaseType type = returned == 2 ? T_UINT : T_FLOAT;
		const u32 full = NewId();
		Emit(body, OpCompositeConstruct, Type(type, 4), full, parts[0], parts[1], parts[2], parts[3]);
		u8 components[4];
		const u32 n = ComponentsForMask(in.operands[2], DestMask(in.operands[0]), components);
		if (!n)
			return true;
		return Write(in, in.operands[0], Shuffle({full, type, 4}, components, n));
	}

	bool Compile(const Instruction &in)
	{
		const Operand &dest = in.operands[0];
		const u32 n = Popcount(DestMask(dest));
		switch (in.opcode)
		{
		case OP_NOP:
			return true;
		// ---- float arithmetic ----
		case OP_ADD: case OP_MUL: case OP_DIV: case OP_MIN: case OP_MAX:
		{
			if (!Needs(in, 3))
				return false;
			if (!n)
				return true;
			const Value a = Source(in, 1, T_FLOAT), b = Source(in, 2, T_FLOAT);
			if (in.opcode == OP_MIN || in.opcode == OP_MAX)
				return Write(in, dest, Ext(in.opcode == OP_MIN ? GlslNMin : GlslNMax, T_FLOAT, n, a.id, b.id));
			const u32 op = in.opcode == OP_ADD ? OpFAdd : in.opcode == OP_MUL ? OpFMul : OpFDiv;
			return Write(in, dest, Binary(op, T_FLOAT, a, b, true));
		}
		case OP_MAD:
		{
			if (!Needs(in, 4))
				return false;
			if (!n)
				return true;
			const Value product = Binary(OpFMul, T_FLOAT, Source(in, 1, T_FLOAT), Source(in, 2, T_FLOAT), true);
			return Write(in, dest, Binary(OpFAdd, T_FLOAT, product, Source(in, 3, T_FLOAT), true));
		}
		case OP_DP2: case OP_DP3: case OP_DP4:
		{
			if (!Needs(in, 3))
				return false;
			const u32 width = in.opcode == OP_DP2 ? 2 : in.opcode == OP_DP3 ? 3 : 4;
			const Value a = Leading(in, 1, width, T_FLOAT), b = Leading(in, 2, width, T_FLOAT);
			const u32 id = NewId();
			Emit(body, OpDot, Scalar(T_FLOAT), id, a.id, b.id);
			if (!pixel)
				Emit(decorations, OpDecorate, id, DecNoContraction);
			return Write(in, dest, {id, T_FLOAT, 1});
		}
		case OP_RCP:
		{
			// 1 / x: Direct3D allows 1 ULP (rcp(+-0) = +-inf, rcp(+-inf) = +-0)
			if (!Needs(in, 2))
				return false;
			if (!n)
				return true;
			const Value one = {Splat(T_FLOAT, n, 0x3F800000u), T_FLOAT, u8(n)};
			return Write(in, dest, Binary(OpFDiv, T_FLOAT, one, Source(in, 1, T_FLOAT), true));
		}
		case OP_SQRT: case OP_RSQ: case OP_EXP: case OP_LOG: case OP_FRC: case OP_ROUND_NE: case OP_ROUND_NI:
		case OP_ROUND_PI: case OP_ROUND_Z:
		{
			if (!Needs(in, 2))
				return false;
			if (!n)
				return true;
			u32 ext;
			switch (in.opcode)
			{
			case OP_SQRT: ext = GlslSqrt; break;
			case OP_RSQ: ext = GlslInverseSqrt; break;
			case OP_EXP: ext = GlslExp2; break;
			case OP_LOG: ext = GlslLog2; break;
			case OP_FRC: ext = GlslFract; break;
			case OP_ROUND_NE: ext = GlslRoundEven; break;
			case OP_ROUND_NI: ext = GlslFloor; break;
			case OP_ROUND_PI: ext = GlslCeil; break;
			default: ext = GlslTrunc; break;
			}
			return Write(in, dest, Ext(ext, T_FLOAT, n, Source(in, 1, T_FLOAT).id));
		}
		case OP_DERIV_RTX: case OP_DERIV_RTY:
		case OP_DERIV_RTX_COARSE: case OP_DERIV_RTY_COARSE: case OP_DERIV_RTX_FINE: case OP_DERIV_RTY_FINE:
		{
			if (!Needs(in, 2) || (!pixel && Fail("derivative outside a pixel shader", in.offset)))
				return false;
			if (!n)
				return true;
			u32 op;
			switch (in.opcode)
			{
			case OP_DERIV_RTX: op = OpDPdx; break;
			case OP_DERIV_RTY: op = OpDPdy; break;
			case OP_DERIV_RTX_COARSE: op = OpDPdxCoarse; break;
			case OP_DERIV_RTY_COARSE: op = OpDPdyCoarse; break;
			case OP_DERIV_RTX_FINE: op = OpDPdxFine; break;
			default: op = OpDPdyFine; break;
			}
			if (op != OpDPdx && op != OpDPdy)
				derivativeControl = true;
			return Write(in, dest, Unary(op, T_FLOAT, Source(in, 1, T_FLOAT)));
		}
		case OP_SINCOS:
		{
			// sincos destSin, destCos, source: either destination may be null
			if (!Needs(in, 3))
				return false;
			for (u32 which = 0; which < 2; ++which)
			{
				const Operand &d = in.operands[which];
				const u32 count = Popcount(DestMask(d));
				if (!count)
					continue;
				const Value angle = SourceFor(in, 2, d, T_FLOAT);
				if (!Write(in, d, Ext(which ? GlslCos : GlslSin, T_FLOAT, count, angle.id)))
					return false;
			}
			return true;
		}
		// ---- comparisons ----
		case OP_LT: case OP_GE: case OP_EQ: case OP_NE:
		{
			if (!Needs(in, 3))
				return false;
			if (!n)
				return true;
			const u32 op = in.opcode == OP_LT ? OpFOrdLessThan : in.opcode == OP_GE ? OpFOrdGreaterThanEqual
			             : in.opcode == OP_EQ ? OpFOrdEqual : OpFUnordNotEqual;
			return Write(in, dest, MaskFromBool(Binary(op, T_BOOL, Source(in, 1, T_FLOAT), Source(in, 2, T_FLOAT))));
		}
		case OP_IEQ: case OP_INE: case OP_IGE: case OP_ILT: case OP_ULT: case OP_UGE:
		{
			if (!Needs(in, 3))
				return false;
			if (!n)
				return true;
			const bool isSigned = in.opcode == OP_IGE || in.opcode == OP_ILT;
			const u32 op = in.opcode == OP_IEQ ? OpIEqual : in.opcode == OP_INE ? OpINotEqual
			             : in.opcode == OP_IGE ? OpSGreaterThanEqual : in.opcode == OP_ILT ? OpSLessThan
			             : in.opcode == OP_ULT ? OpULessThan : OpUGreaterThanEqual;
			const BaseType type = isSigned ? T_INT : T_UINT;
			return Write(in, dest, MaskFromBool(Binary(op, T_BOOL, Source(in, 1, type), Source(in, 2, type))));
		}
		// ---- moves ----
		case OP_MOV:
		{
			if (!Needs(in, 2))
				return false;
			if (!n)
				return true;
			// untyped unless something makes it a float operation
			const bool asFloat = in.saturate || in.operands[1].modifier != MOD_NONE || dest.type == OT_OUTPUT;
			return Write(in, dest, Source(in, 1, asFloat ? T_FLOAT : T_UINT));
		}
		case OP_MOVC:
		{
			if (!Needs(in, 4))
				return false;
			if (!n)
				return true;
			const Value test = Source(in, 1, T_UINT);
			const u32 condition = NewId();
			Emit(body, OpINotEqual, Type(T_BOOL, n), condition, test.id, Splat(T_UINT, n, 0));
			const bool asFloat = in.saturate || in.operands[2].modifier != MOD_NONE || in.operands[3].modifier != MOD_NONE;
			const BaseType type = asFloat ? T_FLOAT : T_UINT;
			return Write(in, dest, Select({condition, T_BOOL, u8(n)}, Source(in, 2, type), Source(in, 3, type)));
		}
		// ---- integers ----
		case OP_AND: case OP_OR: case OP_XOR: case OP_IADD: case OP_UMIN: case OP_UMAX:
		{
			if (!Needs(in, 3))
				return false;
			if (!n)
				return true;
			const Value a = Source(in, 1, T_UINT), b = Source(in, 2, T_UINT);
			if (in.opcode == OP_UMIN || in.opcode == OP_UMAX)
				return Write(in, dest, Ext(in.opcode == OP_UMIN ? GlslUMin : GlslUMax, T_UINT, n, a.id, b.id));
			const u32 op = in.opcode == OP_AND ? OpBitwiseAnd : in.opcode == OP_OR ? OpBitwiseOr
			             : in.opcode == OP_XOR ? OpBitwiseXor : OpIAdd;
			return Write(in, dest, Binary(op, T_UINT, a, b));
		}
		case OP_IMIN: case OP_IMAX:
		{
			if (!Needs(in, 3))
				return false;
			if (!n)
				return true;
			return Write(in, dest, Ext(in.opcode == OP_IMIN ? GlslSMin : GlslSMax, T_INT, n, Source(in, 1, T_INT).id,
			                           Source(in, 2, T_INT).id));
		}
		case OP_NOT: case OP_INEG:
		{
			if (!Needs(in, 2))
				return false;
			if (!n)
				return true;
			if (in.opcode == OP_NOT)
				return Write(in, dest, Unary(OpNot, T_UINT, Source(in, 1, T_UINT)));
			return Write(in, dest, Unary(OpSNegate, T_INT, Source(in, 1, T_INT)));
		}
		case OP_ISHL: case OP_ISHR: case OP_USHR:
		{
			if (!Needs(in, 3))
				return false;
			if (!n)
				return true;
			const BaseType type = in.opcode == OP_ISHR ? T_INT : T_UINT;
			const Value count = Binary(OpBitwiseAnd, T_UINT, Source(in, 2, T_UINT), {Splat(T_UINT, n, 31), T_UINT, u8(n)});
			const u32 op = in.opcode == OP_ISHL ? OpShiftLeftLogical : in.opcode == OP_ISHR ? OpShiftRightArithmetic
			             : OpShiftRightLogical;
			return Write(in, dest, Binary(op, type, Source(in, 1, type), count));
		}
		case OP_IMUL:
		{
			// imul destHigh, destLow, a, b
			if (!Needs(in, 4))
				return false;
			if (DestMask(in.operands[0]))
				return Fail("imul with a high result", in.offset);
			const Operand &low = in.operands[1];
			if (!DestMask(low))
				return true;
			return Write(in, low, Binary(OpIMul, T_UINT, SourceFor(in, 2, low, T_UINT), SourceFor(in, 3, low, T_UINT)));
		}
		case OP_IMAD:
		{
			if (!Needs(in, 4))
				return false;
			if (!n)
				return true;
			const Value product = Binary(OpIMul, T_UINT, Source(in, 1, T_UINT), Source(in, 2, T_UINT));
			return Write(in, dest, Binary(OpIAdd, T_UINT, product, Source(in, 3, T_UINT)));
		}
		case OP_ITOF: case OP_UTOF: case OP_FTOI: case OP_FTOU:
		{
			if (!Needs(in, 2))
				return false;
			if (!n)
				return true;
			if (in.opcode == OP_FTOI)
				return Write(in, dest, FloatToInt(Source(in, 1, T_FLOAT)));
			if (in.opcode == OP_FTOU)
				return Write(in, dest, FloatToUInt(Source(in, 1, T_FLOAT)));
			if (in.opcode == OP_ITOF)
				return Write(in, dest, Unary(OpConvertSToF, T_FLOAT, Source(in, 1, T_INT)));
			return Write(in, dest, Unary(OpConvertUToF, T_FLOAT, Source(in, 1, T_UINT)));
		}
		// ---- textures ----
		case OP_SAMPLE: case OP_SAMPLE_B: case OP_SAMPLE_L: case OP_SAMPLE_D: case OP_SAMPLE_C: case OP_SAMPLE_C_LZ:
			return Sample(in);
		case OP_LD: case OP_LD_MS:
			return Fetch(in);
		case OP_LOD:
			return QueryLod(in);
		case OP_GATHER4:
			return Gather(in);
		case OP_RESINFO:
			return QuerySize(in);
		case OP_BFI:
		{
			// bfi dest, width, offset, insert, base (Direct3D's definition, which SPIR-V's OpBitFieldInsert leaves
			// undefined past bit 31): mask = ((1 << (width & 31)) - 1) << (offset & 31);
			// dest = ((insert << offset) & mask) | (base & ~mask)
			if (!Needs(in, 5))
				return false;
			if (!n)
				return true;
			const Value five = {Splat(T_UINT, n, 31), T_UINT, u8(n)}, one = {Splat(T_UINT, n, 1), T_UINT, u8(n)};
			const Value width = Binary(OpBitwiseAnd, T_UINT, Source(in, 1, T_UINT), five);
			const Value offset = Binary(OpBitwiseAnd, T_UINT, Source(in, 2, T_UINT), five);
			const Value ones = Binary(OpISub, T_UINT, Binary(OpShiftLeftLogical, T_UINT, one, width), one);
			const Value mask = Binary(OpShiftLeftLogical, T_UINT, ones, offset);
			const Value inserted = Binary(OpBitwiseAnd, T_UINT,
				Binary(OpShiftLeftLogical, T_UINT, Source(in, 3, T_UINT), offset), mask);
			const Value kept = Binary(OpBitwiseAnd, T_UINT, Source(in, 4, T_UINT), Unary(OpNot, T_UINT, mask));
			return Write(in, dest, Binary(OpBitwiseOr, T_UINT, inserted, kept));
		}
		case OP_UBFE:
		{
			// ubfe dest, width, offset, source (Direct3D's definition): 0 if width & 31 is 0; else if width + offset
			// < 32, (source << (32 - (width + offset))) >> (32 - width); else source >> offset
			if (!Needs(in, 4))
				return false;
			if (!n)
				return true;
			const u8 c = u8(n);
			const Value five = {Splat(T_UINT, n, 31), T_UINT, c}, thirtyTwo = {Splat(T_UINT, n, 32), T_UINT, c};
			const Value width = Binary(OpBitwiseAnd, T_UINT, Source(in, 1, T_UINT), five);
			const Value offset = Binary(OpBitwiseAnd, T_UINT, Source(in, 2, T_UINT), five);
			const Value source = Source(in, 3, T_UINT);
			const Value sum = Binary(OpIAdd, T_UINT, width, offset);
			const Value left = Binary(OpBitwiseAnd, T_UINT, Binary(OpISub, T_UINT, thirtyTwo, sum), five);
			const Value right = Binary(OpBitwiseAnd, T_UINT, Binary(OpISub, T_UINT, thirtyTwo, width), five);
			const Value inside = Binary(OpShiftRightLogical, T_UINT,
				Binary(OpShiftLeftLogical, T_UINT, source, left), right);
			const Value past = Binary(OpShiftRightLogical, T_UINT, source, offset);
			const Value fits = Binary(OpULessThan, T_BOOL, sum, thirtyTwo);
			const Value empty = Binary(OpIEqual, T_BOOL, width, {Splat(T_UINT, n, 0), T_UINT, c});
			return Write(in, dest, Select(empty, {Splat(T_UINT, n, 0), T_UINT, c}, Select(fits, inside, past)));
		}
		case OP_F32TOF16:
		{
			// Each component's half-precision bits in the low 16 bits. Direct3D converts to another float format
			// rounding toward zero (its data conversion rules); GLSL.std.450's PackHalf2x16 leaves the rounding to
			// the implementation, so the conversion is done here on the bits:
			//   NaN -> a NaN (0x7E00); infinity -> infinity; a finite value past the largest half -> 65504 (0x7BFF:
			//   round toward zero never reaches infinity); a normal half -> the exponent rebiased, the mantissa
			//   truncated; below 2^-14 -> a half denormal, truncated (an f32 denormal input flushes to zero); the
			//   sign kept throughout.
			if (!Needs(in, 2))
				return false;
			if (!n)
				return true;
			const u8 c = u8(n);
			auto k = [&](u32 bits) { return Value{Splat(T_UINT, n, bits), T_UINT, c}; };
			const Value bits = Source(in, 1, T_UINT);
			const Value sign = Binary(OpBitwiseAnd, T_UINT, Binary(OpShiftRightLogical, T_UINT, bits, k(16)), k(0x8000));
			const Value a = Binary(OpBitwiseAnd, T_UINT, bits, k(0x7FFFFFFF));
			const Value normal = Binary(OpShiftRightLogical, T_UINT, Binary(OpISub, T_UINT, a, k(0x38000000)), k(13));
			// denormal half: (1.m * 2^24) >> (126 - e), the shift kept below 32 (anything past 24 is 0 anyway, which
			// also flushes an f32 denormal, e = 0)
			const Value e = Binary(OpShiftRightLogical, T_UINT, a, k(23));
			const Value full = Binary(OpBitwiseOr, T_UINT, Binary(OpBitwiseAnd, T_UINT, a, k(0x7FFFFF)), k(0x800000));
			const Value below = Binary(OpISub, T_UINT, k(126), Ext(GlslUMin, T_UINT, n, e.id, k(126).id));
			const Value shift = Ext(GlslUMin, T_UINT, n, below.id, k(31).id);
			const Value small = Binary(OpShiftRightLogical, T_UINT, full, shift);
			Value h = Select(Binary(OpULessThan, T_BOOL, a, k(0x38800000)), small, normal);
			h = Select(Binary(OpUGreaterThanEqual, T_BOOL, a, k(0x477FE000)), k(0x7BFF), h);
			h = Select(Binary(OpIEqual, T_BOOL, a, k(0x7F800000)), k(0x7C00), h);
			h = Select(Binary(OpULessThan, T_BOOL, k(0x7F800000), a), k(0x7E00), h);
			return Write(in, dest, Binary(OpBitwiseOr, T_UINT, h, sign));
		}
		case OP_F16TOF32:
		{
			// From each component's low 16 bits. Every half value, denormals included, is exact as a float32, so
			// GLSL.std.450's UnpackHalf2x16 on (x, 0) is exact, one component at a time.
			if (!Needs(in, 2))
				return false;
			if (!n)
				return true;
			const Value src = Source(in, 1, T_UINT);
			u32 parts[4];
			for (u32 i = 0; i < n; ++i)
			{
				u32 component = src.id;
				if (n > 1)
				{
					component = NewId();
					Emit(body, OpCompositeExtract, Scalar(T_UINT), component, src.id, i);
				}
				const u32 out = NewId(), low = NewId(), pair = NewId();
				Emit(body, OpBitwiseAnd, Scalar(T_UINT), low, component, Constant(T_UINT, 0xFFFF));
				Emit(body, OpExtInst, Type(T_FLOAT, 2), pair, glsl, GlslUnpackHalf2x16, low);
				Emit(body, OpCompositeExtract, Scalar(T_FLOAT), out, pair, 0);
				parts[i] = out;
			}
			if (n == 1)
				return Write(in, dest, {parts[0], T_FLOAT, 1});
			const u32 v = NewId();
			Push(body, ((3 + n) << 16) | OpCompositeConstruct);
			Push(body, Type(T_FLOAT, n));
			Push(body, v);
			for (u32 i = 0; i < n; ++i)
				Push(body, parts[i]);
			return Write(in, dest, {v, T_FLOAT, u8(n)});
		}
		// ---- control flow ----
		case OP_IF:
		{
			if (!Needs(in, 1) || scopeCount == MAX_NEST)
				return Fail("if nesting", in.offset);
			const Value condition = Condition(in, 0);
			Scope &scope = scopes[scopeCount++];
			scope = {Scope::IF, false, NewId(), NewId(), 0, 0};
			const u32 thenLabel = NewId();
			Emit(body, OpSelectionMerge, scope.mergeLabel, 0);
			Emit(body, OpBranchConditional, condition.id, thenLabel, scope.elseLabel);
			Label(thenLabel);
			return true;
		}
		case OP_ELSE:
		{
			if (!scopeCount || scopes[scopeCount - 1].kind != Scope::IF || scopes[scopeCount - 1].hasElse)
				return Fail("else without if", in.offset);
			Scope &scope = scopes[scopeCount - 1];
			if (!terminated)
				Branch(scope.mergeLabel);
			scope.hasElse = true;
			Label(scope.elseLabel);
			return true;
		}
		case OP_ENDIF:
		{
			if (!scopeCount || scopes[scopeCount - 1].kind != Scope::IF)
				return Fail("endif without if", in.offset);
			const Scope scope = scopes[--scopeCount];
			if (!terminated)
				Branch(scope.mergeLabel);
			if (!scope.hasElse)
			{
				Label(scope.elseLabel);
				Branch(scope.mergeLabel);
			}
			Label(scope.mergeLabel);
			return true;
		}
		case OP_LOOP:
		{
			if (scopeCount == MAX_NEST)
				return Fail("loop nesting", in.offset);
			Scope &scope = scopes[scopeCount++];
			scope = {Scope::LOOP, false, 0, NewId(), NewId(), NewId()};
			const u32 first = NewId();
			Branch(scope.headerLabel);
			Label(scope.headerLabel);
			Emit(body, OpLoopMerge, scope.mergeLabel, scope.continueLabel, 0);
			Branch(first);
			Label(first);
			return true;
		}
		case OP_ENDLOOP:
		{
			if (!scopeCount || scopes[scopeCount - 1].kind != Scope::LOOP)
				return Fail("endloop without loop", in.offset);
			const Scope scope = scopes[--scopeCount];
			if (!terminated)
				Branch(scope.continueLabel);
			Label(scope.continueLabel);
			Branch(scope.headerLabel);
			Label(scope.mergeLabel);
			return true;
		}
		case OP_BREAK: case OP_BREAKC: case OP_CONTINUE: case OP_CONTINUEC:
		{
			int loop = int(scopeCount) - 1;
			while (loop >= 0 && scopes[loop].kind != Scope::LOOP)
				--loop;
			if (loop < 0)
				return Fail("break or continue outside a loop", in.offset);
			const bool isBreak = in.opcode == OP_BREAK || in.opcode == OP_BREAKC;
			const u32 target = isBreak ? scopes[loop].mergeLabel : scopes[loop].continueLabel;
			if (in.opcode == OP_BREAK || in.opcode == OP_CONTINUE)
			{
				Branch(target);
				return true;
			}
			if (!Needs(in, 1))
				return false;
			const Value condition = Condition(in, 0);
			const u32 taken = NewId(), next = NewId();
			Emit(body, OpSelectionMerge, next, 0);
			Emit(body, OpBranchConditional, condition.id, taken, next);
			Label(taken);
			Branch(target);
			Label(next);
			return true;
		}
		case OP_LD_RAW:
			// ld_raw dest, byte address, t# / u# / g#: the words at address / 4 + c (c the buffer swizzle's component
			// for each destination component); a word past the buffer's end reads 0 (Direct3D's rule for
			// out-of-range reads).
			return LoadBuffer(in, false);
		case OP_RET:
			Emit(body, OpReturn);
			terminated = true;
			return true;
		case OP_RETC:
		{
			if (!Needs(in, 1))
				return false;
			const Value condition = Condition(in, 0);
			const u32 taken = NewId(), next = NewId();
			Emit(body, OpSelectionMerge, next, 0);
			Emit(body, OpBranchConditional, condition.id, taken, next);
			Label(taken);
			Emit(body, OpReturn);
			Label(next);
			return true;
		}
		case OP_DISCARD:
		{
			if (!Needs(in, 1) || (!pixel && Fail("discard outside a pixel shader", in.offset)))
				return false;
			const Value condition = Condition(in, 0);
			const u32 taken = NewId(), next = NewId();
			Emit(body, OpSelectionMerge, next, 0);
			Emit(body, OpBranchConditional, condition.id, taken, next);
			Label(taken);
			Emit(body, OpDemoteToHelperInvocation);
			Branch(next);
			Label(next);
			iface.discards = true;
			return true;
		}
		}
		bool handled = false;
		const bool compiled = CompileCompute(in, handled);
		if (handled)
			return compiled;
		return Fail("instruction not handled", in.offset);
	}
};

struct Chunk
{
	const u8 *data;
	u32 size;
};

u32 Read32(const u8 *p)
{
	u32 v;
	memcpy(&v, p, 4);
	return v;
}

bool FindChunk(const u8 *dxbc, size_t size, u32 fourcc, Chunk &chunk)
{
	const u32 count = Read32(dxbc + 28);
	if (count > 64 || 32 + size_t(count) * 4 > size)
		return false;
	for (u32 i = 0; i < count; ++i)
	{
		const u32 offset = Read32(dxbc + 32 + 4 * i);
		if (offset > size || size - offset < 8)
			return false;
		const u32 length = Read32(dxbc + offset + 4);
		if (length > size - offset - 8)
			return false;
		if (Read32(dxbc + offset) == fourcc)
		{
			chunk = {dxbc + offset + 8, length};
			return true;
		}
	}
	return false;
}

// Per register, the component type of the signature elements in it (1 unsigned, 2 signed, 3 float).
void SignatureTypes(const Chunk &chunk, u8 *types)
{
	memset(types, 0, 32);
	if (chunk.size < 8)
		return;
	const u32 count = Read32(chunk.data);
	for (u32 i = 0; i < count && 8 + size_t(i + 1) * 24 <= chunk.size; ++i)
	{
		const u8 *element = chunk.data + 8 + i * 24;
		const u32 reg = Read32(element + 16);
		if (reg < 32)
			types[reg] = u8(Read32(element + 12));
	}
}

constexpr u32 FourCC(char a, char b, char c, char d)
{
	return u32(u8(a)) | u32(u8(b)) << 8 | u32(u8(c)) << 16 | u32(u8(d)) << 24;
}

}  // namespace

bool DxbcToSpirv(const void *dxbcData, size_t size, const ShaderBindings &bindings, Arena &arena, ShaderResult &result)
{
	memset(&result, 0, sizeof(result));
	const u8 *dxbc = static_cast<const u8 *>(dxbcData);
	Chunk code, inputs;
	if (size < 36 || Read32(dxbc) != FourCC('D', 'X', 'B', 'C') || Read32(dxbc + 24) > size)
	{
		result.error = "not a DXBC container";
		return false;
	}
	size = Read32(dxbc + 24);
	// Ghosts' shaders are shader model 5 (SHEX); the token format of what they use is shader model 4's (SHDR).
	if ((!FindChunk(dxbc, size, FourCC('S', 'H', 'E', 'X'), code) &&
			!FindChunk(dxbc, size, FourCC('S', 'H', 'D', 'R'), code)) || code.size < 8 || (code.size & 3))
	{
		result.error = "no shader code (SHEX or SHDR) chunk";
		return false;
	}
	if (!FindChunk(dxbc, size, FourCC('I', 'S', 'G', 'N'), inputs))
		inputs = {nullptr, 0};
	u8 inputTypes[32];
	SignatureTypes(inputs, inputTypes);

	const u32 tokenCount = code.size / 4;
	u32 *tokens = static_cast<u32 *>(ArenaAlloc(arena, code.size));  // aligned copy
	Compiler *c = static_cast<Compiler *>(ArenaAlloc(arena, sizeof(Compiler)));
	if (!tokens || !c)
	{
		result.error = "out of arena memory";
		return false;
	}
	memcpy(tokens, code.data, code.size);
	memset(c, 0, sizeof(*c));
	c->arena = &arena;
	c->bindings = bindings;
	c->nextId = 1;
	Words *const sections[5] = {&c->decorations, &c->globals, &c->locals, &c->body, &c->functions};
	for (Words *w : sections)
	{
		w->arena = &arena;
		w->failed = &c->failed;
	}
	const u32 version = tokens[0];
	const u32 program = version >> 16;
	const u32 major = (version >> 4) & 0xF;
	// D3D10_SB_TOKENIZED_PROGRAM_TYPE: 0 pixel, 1 vertex, 2 geometry, 3 hull, 4 domain, 5 compute
	if (program == 2 || program > 5 || (major != 4 && major != 5) || (program >= 3 && major != 5) ||
		tokens[1] > tokenCount || tokens[1] < 2)
	{
		result.error = "not a vertex, pixel, hull, domain or compute shader of shader model 4 or 5";
		return false;
	}
	c->vertex = program == 1;
	c->pixel = program == 0;
	c->hull = program == 3;
	c->domain = program == 4;
	c->compute = program == 5;
	c->tessellation = c->hull || c->domain;
	c->iface.stage = c->vertex ? SHADER_STAGE_VERTEX : c->pixel ? SHADER_STAGE_PIXEL : c->hull ? SHADER_STAGE_HULL
	               : c->domain ? SHADER_STAGE_DOMAIN : SHADER_STAGE_COMPUTE;
	const u32 *begin = tokens + 2, *end = tokens + tokens[1];

	c->glsl = c->NewId();
	c->typeVoid = c->NewId();
	Emit(c->globals, OpTypeVoid, c->typeVoid);
	c->typeFunction = c->NewId();
	Emit(c->globals, OpTypeFunction, c->typeFunction, c->typeVoid);
	const u32 entry = c->NewId();

	// Which textures are sampled with a comparison: their image type says so.
	u32 compared = 0;
	for (const u32 *t = begin; t < end;)
	{
		const u32 opcode = *t & 0x7FF;
		const u32 length = opcode == OP_CUSTOMDATA ? (t + 1 < end ? t[1] : 0) : (*t >> 24) & 0x7F;
		if (!length || u32(end - t) < length)
		{
			result.error = "instruction length";
			result.errorToken = u32(t - tokens);
			return false;
		}
		if (opcode == OP_SAMPLE_C || opcode == OP_SAMPLE_C_LZ)
		{
			Instruction in;
			const u32 *p = t;
			if (c->ParseInstruction(tokens, p, end, in) && in.operandCount >= 3 && in.operands[2].index[0].immediate < 32)
				compared |= 1u << in.operands[2].index[0].immediate;
		}
		t += length;
	}

	// Declarations come first; the first other instruction starts the code.
	for (const u32 *t = begin; t < end && !c->failed;)
	{
		const u32 token = *t;
		const u32 opcode = token & 0x7FF;
		const u32 offset = u32(t - tokens);
		if (opcode == OP_CUSTOMDATA)
		{
			const u32 length = t[1];
			if (length < 2 || u32(end - t) < length)
			{
				c->Fail("custom data length", offset);
				break;
			}
			if ((token >> 11) == CUSTOMDATA_IMMEDIATE_CONSTANT_BUFFER)
			{
				if ((length - 2) & 3)
					c->Fail("immediate constant buffer size", offset);
				else
					c->DeclareImmediateConstantBuffer(t + 2, (length - 2) / 4);
			}
			t += length;
			continue;
		}
		const u32 length = (token >> 24) & 0x7F;
		if (opcode >= OP_HS_DECLS && opcode <= OP_HS_JOIN_PHASE)
		{
			if (!c->hull || length != 1)
				c->Fail("hull shader phase outside a hull shader", offset);
			else
				c->BeginPhase(opcode - OP_HS_DECLS);
			t += 1;
			continue;
		}
		const bool declaration = (opcode >= OP_DCL_RESOURCE && opcode <= OP_DCL_GLOBAL_FLAGS) ||
		                         (opcode >= OP_DCL_INPUT_CONTROL_POINT_COUNT && opcode <= OP_DCL_HS_JOIN_PHASE_INSTANCE_COUNT) ||
		                         (opcode >= OP_DCL_THREAD_GROUP && opcode <= OP_DCL_RESOURCE_STRUCTURED);
		if (!declaration)
		{
			if (c->hull && c->phase == 0)
			{
				c->Fail("hull shader code outside a phase", offset);
				break;
			}
			Instruction in;
			if (!c->ParseInstruction(tokens, t, end, in))
				break;
			c->Reachable();
			c->Compile(in);
			continue;
		}
		// operand-carrying declarations: parse the operand(s) with the instruction parser, minus a trailing name token
		const bool named = opcode == OP_DCL_INPUT_SGV || opcode == OP_DCL_INPUT_SIV || opcode == OP_DCL_INPUT_PS_SGV
		                || opcode == OP_DCL_INPUT_PS_SIV || opcode == OP_DCL_OUTPUT_SGV || opcode == OP_DCL_OUTPUT_SIV;
		switch (opcode)
		{
		case OP_DCL_GLOBAL_FLAGS:
			break;  // refactoring allowed: no effect here
		case OP_DCL_INPUT_CONTROL_POINT_COUNT: case OP_DCL_OUTPUT_CONTROL_POINT_COUNT:
		{
			const u32 count = (token >> 11) & 0x3F;
			if (!c->tessellation || length != 1 || !count || count > 32 ||
				(opcode == OP_DCL_OUTPUT_CONTROL_POINT_COUNT && !c->hull))
			{
				c->Fail("control point count", offset);
				break;
			}
			if (opcode == OP_DCL_INPUT_CONTROL_POINT_COUNT)
				c->cpInputCount = c->iface.inputControlPoints = u8(count);
			else
				c->cpOutputCount = c->iface.outputControlPoints = u8(count);
			break;
		}
		case OP_DCL_TESS_DOMAIN:
			if (!c->tessellation || length != 1 || ((token >> 11) & 3) == 0)
				c->Fail("tessellator domain", offset);
			else
				c->iface.tessDomain = ShaderTessDomain((token >> 11) & 3);
			break;
		case OP_DCL_TESS_PARTITIONING:
			if (!c->hull || length != 1 || ((token >> 11) & 7) == 0 || ((token >> 11) & 7) > 4)
				c->Fail("tessellator partitioning", offset);
			else
				c->iface.tessPartitioning = ShaderTessPartitioning((token >> 11) & 7);
			break;
		case OP_DCL_TESS_OUTPUT_PRIMITIVE:
			if (!c->hull || length != 1 || ((token >> 11) & 7) == 0 || ((token >> 11) & 7) > 4)
				c->Fail("tessellator output primitive", offset);
			else
				c->iface.tessOutput = ShaderTessOutput((token >> 11) & 7);
			break;
		case OP_DCL_HS_MAX_TESSFACTOR:
		{
			float factor;
			memcpy(&factor, t + 1, 4);
			if (!c->hull || length != 2 || !(factor >= 1.0f && factor <= 64.0f))
				c->Fail("maximum tessellation factor", offset);
			else
				c->iface.maxTessFactor = factor;
			break;
		}
		case OP_DCL_HS_FORK_PHASE_INSTANCE_COUNT: case OP_DCL_HS_JOIN_PHASE_INSTANCE_COUNT:
			if (!c->hull || length != 2 || !t[1] || t[1] > 128 ||
				c->phase != (opcode == OP_DCL_HS_FORK_PHASE_INSTANCE_COUNT ? 2u : 3u))
				c->Fail("phase instance count", offset);
			else
				c->phaseInstances[c->phaseCount - 1] = t[1];
			break;
		case OP_DCL_RESOURCE_RAW:
			if (length != 3 || ((t[1] >> 12) & 0xFF) != OT_RESOURCE || ((t[1] >> 20) & 3) != 1)
				c->Fail("raw buffer declaration", offset);
			else
				c->DeclareRawBuffer(t[2]);
			break;
		case OP_DCL_RESOURCE_STRUCTURED:
			if (length != 4 || ((t[1] >> 12) & 0xFF) != OT_RESOURCE || ((t[1] >> 20) & 3) != 1 || !t[3])
				c->Fail("structured buffer declaration", offset);
			else
				c->DeclareRawBuffer(t[2], t[3]);
			break;
		case OP_DCL_THREAD_GROUP:
			if (!c->compute || length != 4 || !t[1] || !t[2] || !t[3] || t[1] > 1024 || t[2] > 1024 || t[3] > 64 ||
				t[1] * t[2] * t[3] > 1024)
				c->Fail("thread group size", offset);
			else
				for (u32 i = 0; i < 3; ++i)
					c->iface.threadGroup[i] = t[1 + i];
			break;
		case OP_DCL_UAV_RAW: case OP_DCL_UAV_STRUCTURED:
		{
			// the opcode token's bit 16: globally coherent; bit 23: a hidden counter (append / consume), not handled
			const bool structured = opcode == OP_DCL_UAV_STRUCTURED;
			if (length != (structured ? 4u : 3u) || ((t[1] >> 12) & 0xFF) != OT_UNORDERED_ACCESS_VIEW ||
				((t[1] >> 20) & 3) != 1 || (structured && !t[3]) || (token & (1u << 23)))
				c->Fail("unordered access view declaration", offset);
			else
				c->DeclareUav(t[2], structured ? t[3] : 0, (token >> 16) & 1);
			break;
		}
		case OP_DCL_TGSM_RAW:
			// g<reg>, its size in bytes
			if (length != 4 || ((t[1] >> 12) & 0xFF) != OT_THREAD_GROUP_SHARED_MEMORY || (t[3] & 3))
				c->Fail("thread group shared memory declaration", offset);
			else
				c->DeclareTgsm(t[2], 0, t[3] / 4);
			break;
		case OP_DCL_TGSM_STRUCTURED:
			// g<reg>, the stride, the element count
			if (length != 5 || ((t[1] >> 12) & 0xFF) != OT_THREAD_GROUP_SHARED_MEMORY || !t[3] || (t[3] & 3) ||
				t[4] > 8192 * 4 / t[3])
				c->Fail("thread group shared memory declaration", offset);
			else
				c->DeclareTgsm(t[2], t[3], t[3] / 4 * t[4]);
			break;
		case OP_DCL_UAV_TYPED:
			c->Fail("typed unordered access view", offset);
			break;
		case OP_DCL_TEMPS:
		{
			c->tempCount = t[1];
			if (c->tempCount > MAX_TEMPS)
			{
				c->Fail("too many temps", offset);
				break;
			}
			for (u32 i = 0; i < c->tempCount; ++i)
			{
				c->tempVar[i] = c->NewId();
				Emit(c->locals, OpVariable, c->Pointer(ScFunction, c->Type(T_UINT, 4)), c->tempVar[i], ScFunction);
			}
			break;
		}
		case OP_DCL_INDEXABLE_TEMP:
		{
			const u32 reg = t[1], count = t[2], components = t[3];
			if (reg >= MAX_INDEXABLE || !count || count > 4096 || components > 4)
			{
				c->Fail("indexable temp", offset);
				break;
			}
			const u32 array = c->NewId();
			Emit(c->globals, OpTypeArray, array, c->Type(T_UINT, 4), c->Constant(T_UINT, count));
			c->indexable[reg].var = c->NewId();
			c->indexable[reg].size = count;
			Emit(c->locals, OpVariable, c->Pointer(ScFunction, array), c->indexable[reg].var, ScFunction);
			break;
		}
		case OP_DCL_CONSTANT_BUFFER:
			// operand cb<reg>[size]
			if (length != 4 || ((t[1] >> 12) & 0xFF) != OT_CONSTANT_BUFFER)
				c->Fail("constant buffer declaration", offset);
			else
				c->DeclareConstantBuffer(t[2], t[3]);
			break;
		case OP_DCL_SAMPLER:
			if (length != 3)
				c->Fail("sampler declaration", offset);
			else if (((token >> 11) & 0xF) > 1)
				c->Fail("sampler mode", offset);
			else
				c->DeclareSampler(t[2], ((token >> 11) & 0xF) == 1);
			break;
		case OP_DCL_RESOURCE:
			if (length != 4)
				c->Fail("resource declaration", offset);
			else
				c->DeclareTexture(t[2], (token >> 11) & 0x1F, t[3], t[2] < 32 && (compared >> t[2]) & 1);
			break;
		case OP_DCL_INPUT: case OP_DCL_INPUT_PS: case OP_DCL_INPUT_SIV: case OP_DCL_INPUT_PS_SIV:
		case OP_DCL_INPUT_SGV: case OP_DCL_OUTPUT: case OP_DCL_OUTPUT_SIV:
		{
			Instruction in;
			memset(&in, 0, sizeof(in));
			in.offset = offset;
			const u32 *p = t + 1, *stop = t + length - (named ? 1 : 0);
			Operand o;
			if (!c->ParseOperand(p, stop, in, o, false) || p != stop)
			{
				c->Fail("input or output declaration", offset);
				break;
			}
			const u32 name = named ? t[length - 1] : 0;
			if (c->compute)
			{
				if (opcode != OP_DCL_INPUT || o.dimension != 0)
					c->Fail("compute shader input declaration", offset);
				else
					c->DeclareThreadInput(o.type);
				break;
			}
			if (c->tessellation)
			{
				c->DeclareTessellationIO(opcode != OP_DCL_OUTPUT && opcode != OP_DCL_OUTPUT_SIV, o, named, name, offset);
				break;
			}
			if (opcode == OP_DCL_INPUT_SGV && (name == NAME_INSTANCE_ID || name == NAME_VERTEX_ID) && c->vertex &&
				o.type == OT_INPUT && o.dimension == 1)
			{
				c->DeclareVertexOrInstanceId(o.index[0].immediate, name == NAME_VERTEX_ID);
				break;
			}
			if (named && name != NAME_POSITION)
			{
				c->Fail("system value other than the position, vertex id and instance id", offset);
				break;
			}
			const bool input = opcode != OP_DCL_OUTPUT && opcode != OP_DCL_OUTPUT_SIV;
			if (!input && !c->vertex && o.type == OT_OUTPUT_COVERAGE_MASK && o.dimension == 0)
			{
				c->DeclareCoverageMask();
				break;
			}
			if (!input && c->pixel && o.dimension == 0 && (o.type == OT_OUTPUT_DEPTH ||
				o.type == OT_OUTPUT_DEPTH_GREATER_EQUAL || o.type == OT_OUTPUT_DEPTH_LESS_EQUAL))
			{
				c->DeclareDepth(o.type);
				break;
			}
			if (o.type != (input ? OT_INPUT : OT_OUTPUT) || o.dimension != 1)
			{
				c->Fail("input or output declaration operand", offset);
				break;
			}
			if (input)
			{
				if (named && c->vertex)
					c->Fail("vertex shader system-value input", offset);
				else
					c->DeclareInput(o.index[0].immediate, c->vertex ? 0 : (token >> 11) & 0xF, named, inputTypes);
			}
			else
			{
				if (named && !c->vertex)
					c->Fail("pixel shader system-value output", offset);
				else
					c->DeclareOutput(o.index[0].immediate, named);
			}
			break;
		}
		default:
			c->Fail("declaration not handled", offset);
		}
		t += length;
	}
	if (c->hull)
	{
		if (!c->failed)
			c->FinishFunction();
		if (!c->failed)
			c->HullMain(inputTypes);
	}
	else
	{
		if (!c->failed && c->scopeCount)
			c->Fail("unclosed if or loop", tokens[1]);
		if (!c->failed && !c->terminated)
			Emit(c->body, OpReturn);
	}
	if (!c->failed && c->tessellation && !c->iface.tessDomain)
		c->Fail("tessellator domain not declared", 0);
	if (!c->failed && c->domain && !c->cpInputCount)
		c->Fail("domain shader without an input control point count", 0);
	if (!c->failed && c->compute && !c->iface.threadGroup[0])
		c->Fail("compute shader without a thread group size", 0);
	if (c->failed)
	{
		result.error = c->error ? c->error : "out of arena memory";
		result.errorToken = c->errorToken;
		return false;
	}

	// Assemble: header, capabilities, entry point, decorations, types and globals, the function.
	Words out = {&arena, &c->failed, nullptr, 0, 0};
	Push(out, 0x07230203u);
	Push(out, 0x00010600u);  // SPIR-V 1.6
	Push(out, 0);
	Push(out, c->nextId);
	Push(out, 0);
	Emit(out, OpCapability, 1);  // Shader
	if (bindings.flags & SHADER_FLAG_FLUSH_DENORMS)
		Emit(out, OpCapability, 4465);  // DenormFlushToZero
	if (c->iface.discards)
		Emit(out, OpCapability, 5379);  // DemoteToHelperInvocation
	if (c->derivativeControl)
		Emit(out, OpCapability, 51);  // DerivativeControl
	if (c->imageQuery)
		Emit(out, OpCapability, 50);  // ImageQuery
	if (c->drawParameters)
		Emit(out, OpCapability, 4427);  // DrawParameters
	if (c->tessellation)
		Emit(out, OpCapability, 3);  // Tessellation
	Emit(out, OpExtInstImport, c->glsl, 0x4C534C47u, 0x6474732Eu, 0x3035342Eu, 0u);  // "GLSL.std.450"
	Emit(out, OpMemoryModel, 0, 1);
	Push(out, ((5 + c->interfaceCount) << 16) | OpEntryPoint);
	Push(out, c->vertex ? ExecVertex : c->pixel ? ExecFragment : c->hull ? ExecTessControl
	        : c->domain ? ExecTessEvaluation : ExecGLCompute);
	Push(out, entry);
	Push(out, 0x6E69616Du);  // "main"
	Push(out, 0);
	for (u32 i = 0; i < c->interfaceCount; ++i)
		Push(out, c->interfaceIds[i]);
	if (c->pixel)
		Emit(out, OpExecutionMode, entry, ModeOriginUpperLeft);
	if (bindings.flags & SHADER_FLAG_FLUSH_DENORMS)
		Emit(out, OpExecutionMode, entry, 4460u, 32u);  // DenormFlushToZero, 32-bit floats
	if (c->fragDepthVar)
		Emit(out, OpExecutionMode, entry, ModeDepthReplacing);
	if (c->depthBound)
		Emit(out, OpExecutionMode, entry, c->depthBound == OT_OUTPUT_DEPTH_LESS_EQUAL ? ModeDepthLess : ModeDepthGreater);
	if (c->compute)
		Emit(out, OpExecutionMode, entry, ModeLocalSize, c->iface.threadGroup[0], c->iface.threadGroup[1],
		     c->iface.threadGroup[2]);
	if (c->tessellation)
	{
		const ShaderTessDomain d = c->iface.tessDomain;
		Emit(out, OpExecutionMode, entry, d == SHADER_DOMAIN_TRI ? ModeTriangles : d == SHADER_DOMAIN_QUAD ? ModeQuads
		                                                                                                  : ModeIsolines);
	}
	if (c->hull)
	{
		// partitioning and output primitive are the hull shader's, as in Direct3D
		Emit(out, OpExecutionMode, entry, ModeOutputVertices, c->cpOutputCount);
		const ShaderTessPartitioning p = c->iface.tessPartitioning;
		Emit(out, OpExecutionMode, entry, p == SHADER_PARTITION_FRACTIONAL_ODD ? ModeSpacingFractionalOdd
		                                  : p == SHADER_PARTITION_FRACTIONAL_EVEN ? ModeSpacingFractionalEven
		                                                                          : ModeSpacingEqual);
		const ShaderTessOutput o = c->iface.tessOutput;
		if (o == SHADER_OUTPUT_TRIANGLE_CW || o == SHADER_OUTPUT_TRIANGLE_CCW)
			Emit(out, OpExecutionMode, entry, o == SHADER_OUTPUT_TRIANGLE_CW ? ModeVertexOrderCw : ModeVertexOrderCcw);
		else if (o == SHADER_OUTPUT_POINT)
			Emit(out, OpExecutionMode, entry, ModePointMode);
	}
	for (u32 section = 0; section < 2; ++section)
		for (u32 i = 0; i < sections[section]->count; ++i)
			Push(out, sections[section]->data[i]);
	Emit(out, OpFunction, c->typeVoid, entry, 0, c->typeFunction);
	Emit(out, OpLabel, c->NewId());
	for (u32 section = 2; section < 4; ++section)
		for (u32 i = 0; i < sections[section]->count; ++i)
			Push(out, sections[section]->data[i]);
	Emit(out, OpFunctionEnd);
	for (u32 i = 0; i < c->functions.count; ++i)  // a hull shader's phases
		Push(out, c->functions.data[i]);
	if (c->failed)
	{
		result.error = "out of arena memory";
		return false;
	}
	out.data[3] = c->nextId;  // the bound, now that the entry label has its id
	result.words = out.data;
	result.wordCount = out.count;
	result.info = c->iface;
	return true;
}

}  // namespace gfxvk
