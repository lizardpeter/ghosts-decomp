// P0126, P0129, P0132 / B0088. From the repo root on x86-64 Linux:
// g++ -std=c++17 -O2 -ffp-contract=off -fno-strict-aliasing -Ienhanced/include -Iinclude tests/enhanced/smodel_native.cpp -o /tmp/smodel && /tmp/smodel
#include <algorithm>
#include <cassert>
#include <ctime>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include "../../enhanced/gfx_d3d/r_draw_staticmodel.cpp"

DxGlobals dx;
static GfxWorld world;
void *unk_14A34B558 = &world;
GfxWorldDraw *g_worldDraw = &world.draw;
const __m128 g_keepXYZ = _mm_castsi128_ps(_mm_set_epi32(0, -1, -1, -1));
static GfxStaticModelDrawInst models[4096];
static GfxTexture probes[256];
static unsigned short ids[513];
static unsigned mode, remaining, cursor, draws;
static bool useProbe;
static const GfxTexture *active;
alignas(32) static float matrices[128 * 16 + 2], lights[128 * 4 + 2];

static unsigned callbacks;
static bool checking = true;

// Keep an out-of-line call in the lit benchmark, as in the renderer.
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((noipa))
#else
__attribute__((noinline))
#endif
void R_SetModelLightingCoords(unsigned int handle, float *out)
{
	if (checking)
	{
		assert(mode == 1 && callbacks < remaining && callbacks < 128);
		const auto &m = models[ids[cursor + callbacks]];
		assert(handle == m.lightingHandle && out == lights + 1 + 4 * callbacks);
		__m128 ref[4];
		R_GetStaticModelWorldMat(&m, ref);
		const float *row = matrices + 1 + 16 * callbacks;
		const unsigned sentinel = 0xabababab;
		assert(!memcmp(ref, row, 64) && !memcmp(row + 16, &sentinel, 4));
		++callbacks;
	}
	for (unsigned i = 0; i < 4; ++i) out[i] = float(handle + i);
}

static HRESULT mapBuffer(const void *, ID3D11Resource *resource, unsigned, D3D11_MAP type, unsigned,
                         D3D11_MAPPED_SUBRESOURCE *out)
{
	assert(type == D3D11_MAP_WRITE_DISCARD);
	const bool matrix = resource == (ID3D11Resource *)dx.smodelWorldMatrixConstantBuffer;
	assert(matrix || mode != 2);
	// Offset by one float to exercise unaligned stores.
	out->pData = (matrix ? matrices : lights) + 1;
	memset(matrix ? matrices : lights, 0xab, matrix ? sizeof matrices : sizeof lights);
	return 0;
}

static void unmapBuffer(const void *, ID3D11Resource *, unsigned) {}

static void bind(const void *, unsigned slot, unsigned count, ID3D11ShaderResourceView *const *view)
{
	assert(mode == 1 && useProbe && slot == 1 && count == 1);
	auto *next = probes + models[ids[cursor]].reflectionProbeIndex;
	assert(active != next && view == &next->shaderView);
	active = next;
}

static void draw(const void *, unsigned indices, unsigned n, unsigned, int, unsigned)
{
	assert(indices == 9 && n <= 128 && n <= remaining);
	unsigned want = std::min(remaining, 128u);
	if (mode == 1 && useProbe)
	{
		assert(active == probes + models[ids[cursor]].reflectionProbeIndex);
		for (unsigned i = 1; i < want; ++i)
			if (active != probes + models[ids[cursor + i]].reflectionProbeIndex) want = i;
	}
	assert(n == want && callbacks == (mode == 1 ? n : 0));
	callbacks = 0;
	for (unsigned i = 0; i < n; ++i)
	{
		const auto &m = models[ids[cursor + i]];
		__m128 ref[4];
		R_GetStaticModelWorldMat(&m, ref);
		assert(!memcmp(ref, matrices + 1 + 16 * i, 64));
		float row[4];
		for (unsigned j = 0; j < 4; ++j) row[j] = float(m.lightingHandle + j);
		if (mode != 2) assert(!memcmp(mode == 1 ? row : m.groundLighting, lights + 1 + 4 * i, 16));
	}
	const unsigned sentinel = 0xabababab;
	assert(!memcmp(matrices, &sentinel, 4) && !memcmp(matrices + 1 + n * 16, &sentinel, 4));
	if (mode != 2) assert(!memcmp(lights, &sentinel, 4) && !memcmp(lights + 1 + n * 4, &sentinel, 4));
	cursor += n;
	remaining -= n;
	++draws;
}

template<int N>
static unsigned reference(const GfxStaticModelDrawInst *src, const unsigned short *list, unsigned count,
                          float *dst, float *light, unsigned probe)
{
	for (unsigned i = 0; i < count; ++i)
	{
		const auto &m = src[list[i]];
		if (N == 1 && &probes[m.reflectionProbeIndex] != &probes[probe]) return i;
		R_GetStaticModelWorldMat(&m, (__m128 *)(dst + i * 16));
		if (N == 3) memcpy(light + i * 4, m.groundLighting, 16);
		if (N == 1) R_SetModelLightingCoords(m.lightingHandle, light + 4 * i);
	}
	return count;
}

template<int N>
static void benchmark(unsigned count, unsigned locality)
{
	// Mode 0 keeps source reads contiguous, 1 reuses a random list, and 2
	// cycles through 32 lists to include the cost of fetching more placements.
	unsigned short lists[32][128];
	std::mt19937 rng(132);
	for (auto &list : lists)
		for (unsigned i = 0; i < count; ++i)
			list[i] = locality ? rng() % 4096 : i;
	const unsigned mask = locality == 2 ? 31 : 0;
	double times[2][9];
	for (unsigned trial = 0; trial < 18; ++trial)
	{
		const unsigned fast = (trial ^ (trial >> 1)) & 1;
		auto fn = fast ? R_FillStaticInstances<N> : reference<N>;
		const auto t = std::clock();
		const unsigned loops = 500000 / count;
		for (unsigned j = 0; j < loops; ++j)
			fn(models, lists[j & mask], count, matrices, lights, 2);
		times[fast][trial / 2] = double(std::clock() - t) * 1e9 / CLOCKS_PER_SEC / loops / count;
	}
	for (auto &t : times) std::sort(t, t + 9);
	printf("mode=%d n=%u locality=%u SSE %.3f dispatched %.3f ns/instance\n", N, count, locality, times[0][4], times[1][4]);
}

int main()
{
	std::mt19937 rand(126);
	void *table[32] = {};
	table[CTX_Map] = (void *)mapBuffer;
	table[CTX_Unmap] = (void *)unmapBuffer;
	table[CTX_DrawIndexedInstanced] = (void *)draw;
	table[CTX_PSSetShaderResources] = (void *)bind;
	void **vtable = table;
	GfxCmdBufPrimState state = {};
	state.device = (ID3D11DeviceContext *)&vtable;
	world.dpvs.smodelDrawInsts = models;
	world.draw.reflectionProbeTextures = probes;
	dx.smodelWorldMatrixConstantBuffer = (ID3D11Buffer *)matrices;
	dx.smodelLightingOrAmbientConstantBuffer = (ID3D11Buffer *)lights;
	XSurface surface = {};
	surface.triCount = 3;
	const unsigned saved = _mm_getcsr();
	for (unsigned pass = 0; pass < 256; ++pass)
	{
		// Exercise all four rounding modes, including zero sums rounded down.
		_MM_SET_ROUNDING_MODE(((pass / 4) % 4) << 13);
		for (auto &m : models)
		{
			for (float &v : m.placement) v = (int)rand() * 0x1p-24f;
			for (float &v : m.groundLighting) v = (int)rand() * 0x1p-20f;
			m.lightingHandle = rand();
			m.reflectionProbeIndex = pass % 2 ? rand() % 5 : 255;
			const float special[] = {0.0f, -0.0f, INFINITY, -INFINITY, NAN, 0x1p-149f};
			if (pass % 4 == 0) m.placement[rand() % 13] = special[rand() % 6];
		}
		// Force the last model through all three paths with signed origins.
		models[4095].placement[0] = -0.0f;
		models[4095].placement[1] = pass % 2 ? -0.0f : 0x1p-149f;
		models[4095].placement[2] = pass % 2 ? -0x1p-149f : -0.0f;
		for (auto &id : ids) id = rand() % 4096;
		ids[0] = ids[1] = 4095;
		for (unsigned n : {0, 1, 7, 8, 9, 15, 16, 17, 127, 128, 129, 256, 513})
		for (unsigned variant : {1, 2, 3, 4})
		{
			GfxStaticModelDrawStream stream = {};
			stream.localSurf = &surface;
			stream.smodelCount = remaining = n;
			stream.smodelList = ids;
			mode = variant == 4 ? 1 : variant;
			useProbe = variant == 4;
			stream.customSamplerFlags = useProbe;
			stream.reflectionProbeTexture = active = probes + pass % 5;
			cursor = draws = 0;
			if (mode == 1) R_DrawStaticModelArray_Instanced<1>(&stream, &state);
			if (mode == 2) R_DrawStaticModelArray_Instanced<2>(&stream, &state);
			if (mode == 3) R_DrawStaticModelArray_Instanced<3>(&stream, &state);
			assert(cursor == n && !remaining && draws && active == stream.reflectionProbeTexture);
		}
	}
	_mm_setcsr(saved);
	printf("13312 streams passed, AVX2=%d\n", IW6_HasAVX2());
#ifdef IW6_VERIFY_ONLY
	return 0;
#endif
	checking = false;
	for (auto &m : models) m.reflectionProbeIndex = 2;
	for (unsigned locality : {0, 1, 2})
	for (unsigned n : {8, 16, 64, 128})
	{
		benchmark<1>(n, locality);
		benchmark<2>(n, locality);
		benchmark<3>(n, locality);
	}
}
