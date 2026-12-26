#include <algorithm>
#include <ctime>
#include <cstring>
#include <cstdio>
#include <random>
#include <vector>

#include "gfx_d3d/r_lighting_updates.h"

static const GfxModelLightingUpdate *base;
static unsigned char image[8*1024*1024];
static std::vector<unsigned> trace;
static bool checking = true;
static unsigned sum;

__attribute__((noinline))
void sub_140680790(const GfxModelLightingUpdate *u, unsigned char *dest)
{
	if (checking)
	{
		trace.push_back(u - base);
		trace.push_back(dest - image);
		*dest = u->kind;
	}
	sum += (unsigned)(dest - image) + u->kind;
}

// Device shims for the faithful, Direct3D and Vulkan function bodies.
struct GfxImage { struct { struct { unsigned resource; } basemap; } texture; };
struct Mapping { unsigned char *pData; unsigned RowPitch, DepthPitch; };
struct State
{
	int currentImage, updateRowStart[2], updateRowEnd[2];
	GfxImage *updateImages[2], *lightImage;
	Mapping lockedBox;
	unsigned imageHeight;
	unsigned char *updateBuffer;
};
static State modelLightGlob;
static struct { unsigned immediateContext; } dx;
enum { CTX_Map = 10000000, CTX_Unmap, CTX_CopyResource, Lock, Unlock, Pitch };
using HRESULT = int;

static void R_LockImmediateContext() { trace.push_back(Lock); }
static void R_UnlockImmediateContext() { trace.push_back(Unlock); }
static void sub_140685880(int a, int b) { trace.insert(trace.end(), {Pitch,(unsigned)a,(unsigned)b}); }
template<class T, class... Args>
static void ComCall(unsigned, unsigned op, unsigned id, unsigned arg, Args...)
{
	trace.insert(trace.end(), {op,id,arg});
}
static void VkMap(unsigned, unsigned id, unsigned arg, unsigned, Mapping *) { ComCall<int>(0,CTX_Map,id,arg); }
static void VkUnmap(unsigned, unsigned id, unsigned arg) { ComCall<void>(0,CTX_Unmap,id,arg); }
static unsigned VkResource(unsigned x) { return x; }
static unsigned VkList(unsigned x) { return x; }
static void GfxVkCmd_CopyResource(unsigned, unsigned dst, unsigned src) { ComCall<void>(0,CTX_CopyResource,dst,src); }

#include "lighting.inl"

static bool fullUpdates(std::mt19937 &rng)
{
	GfxImage images[3]{};
	for (unsigned i = 0; i < 3; ++i) images[i].texture.basemap.resource = i;
	const unsigned sizes[] = {0,1,7,8,31,32,33,3071,3072,3073,4096,6143,6144,6145,7168};
	for (unsigned k = 0; k < 300; ++k)
	{
		std::vector<GfxModelLightingUpdate> records(sizes[(k/5)%15]);
		base = records.data();
		for (auto &r : records)
		{
			r.lightingTexel = rng()%512;
			r.kind = k%5 == 0 ? 0 : k%5 == 1 ? 255 : (rng()&1) ? (unsigned char)rng() : 0;
			r.rest[0] = rng();
		}
		// Guarantee both sides of the mixed-list dispatch threshold are exercised.
		if (k%5 == 2 && records.size() >= 32)
			for (unsigned j = 0; j < 32; ++j) records[j].kind = (j & 2) ? 255 : 0;
		const unsigned pitch = 4096 + (rng()%8)*128, depth = pitch*16 + 1024;
		std::vector<unsigned char> mapped(depth*4), expected;
		std::vector<unsigned> events;
		State want{};
		State initial{(int)(rng()&1),{(int)(rng()%16),16},{(int)(rng()%13),-1},
		              {images,images+1},images+2,{mapped.data(),pitch,depth},16,image};
		for (auto f : {stock,d3d,vk})
		{
			modelLightGlob = initial;
			std::fill(mapped.begin(),mapped.end(),0xbd);
			std::fill(image,image+mapped.size(),0xcd);
			trace.clear();
			f(base, records.size());
			if (f == stock)
			{
				want = modelLightGlob;
				expected = mapped;
				events = trace;
			}
			else
			{
				if (expected != mapped || events != trace || want.currentImage != modelLightGlob.currentImage ||
				    want.lockedBox.pData != modelLightGlob.lockedBox.pData) return false;
				for (int i = 0; i < 2; ++i)
					if (want.updateRowStart[i] != modelLightGlob.updateRowStart[i] ||
					    want.updateRowEnd[i] != modelLightGlob.updateRowEnd[i]) return false;
			}
		}
	}
	return true;
}

using Write = void(*)(const GfxModelLightingUpdate *, unsigned, unsigned char *, unsigned, int &, int &);

int main()
{
	if (!IW6_HasAVX2()) return 77;
	// Check the exact lane order and distinguish every nonzero kind, even
	// with high bits set and unrelated bytes around the activity field.
	GfxModelLightingUpdate lanes[32];
	std::memset(lanes,0xff,sizeof(lanes));
	for (auto &lane : lanes) lane.kind = 0;
	for (unsigned i = 0; i < 32; ++i)
	{
		for (unsigned k = 1; k <= 255; ++k)
		{
			lanes[i].kind = (unsigned char)k;
			if (R_LightMask32(lanes) != (1u << i)) return 3;
		}
		lanes[i].kind = 0;
	}
	std::mt19937 rng(125);
	for (unsigned k = 0; k < 2000; ++k)
	{
		const unsigned count = k < 256 ? k : rng() % 7500;
		const unsigned pitch = 1024u + rng()%3073;
		const int height = rng() % 2049;
		std::vector<GfxModelLightingUpdate> records(count);
		base = records.data();
		for (auto &r : records)
		{
			r.lightingTexel = rng();
			r.kind = k%7 == 0 ? 0 : k%7 == 1 ? 255 : (rng()&1) ? (unsigned char)rng() : 0;
			r.rest[0] = rng();
		}
		int lo = height, hi = -1;
		trace.clear();
		for (unsigned i = 0; i < count; ++i)
		{
			const auto &r = base[i];
			if (r.kind)
			{
				int row = (r.lightingTexel >> 5) & 0x7fffffc;
				sub_140680790(base + i, image + (pitch * row + 0x20*(r.lightingTexel & 0x7f)));
				lo = std::min(lo, row);
				hi = std::max(hi, row);
			}
		}
		auto expected = trace;
		for (Write f : {R_WriteLightTail, R_StreamLights, R_WriteLightsAVX2, R_WriteLights})
		{
			trace.clear();
			int gotLo = height, gotHi = -1;
			f(base, count, image, pitch, gotLo, gotHi);
			if (gotLo != lo || gotHi != hi || trace != expected) return 1;
		}
	}
	puts("8160 lane checks and 8000 update scans matched");
	if (!fullUpdates(rng)) return 2;
	puts("600 full update comparisons matched");
#ifdef IW6_VERIFY_ONLY
	return 0;
#endif
	checking = false;
	for (unsigned n : {256,3072,4096,6144,7168})
	for (unsigned percent : {0,10,25,50,75,90,100})
	{
		std::vector<GfxModelLightingUpdate> records(n * 16);
		for (auto &r : records)
		{
			r.lightingTexel = rng();
			r.kind = rng()%100 < percent;
		}
		double times[2][9];
		Write funcs[] = {R_WriteLightTail, R_WriteLights};
		for (unsigned trial = 0; trial < 18; ++trial)
		{
			unsigned which = (trial ^ (trial >> 1)) & 1;
			auto t = std::clock();
			unsigned reps = 524288 / n;
			for (unsigned j = 0; j < reps; ++j)
			{
				int lo = 2048, hi = -1;
				funcs[which](records.data() + (j%16)*n, n, image, 4096, lo, hi);
				sum += lo + hi;
			}
			times[which][trial/2] = 1.0e9 * (std::clock()-t) / CLOCKS_PER_SEC / reps;
		}
		for (auto &row : times) std::sort(row,row+9);
		printf("%4u %3u%% %.0f ns / %.0f ns, %.2fx\n",n,percent,times[0][4],times[1][4],times[0][4]/times[1][4]);
	}
	printf("sum %u\n",sum);
}
