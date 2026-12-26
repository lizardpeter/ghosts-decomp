#include <algorithm>
#include <ctime>
#include <cstring>
#include <cstdio>
#include <random>
#include <vector>
#if defined(__linux__)
#include <sys/mman.h>
#include <unistd.h>
#endif

#if defined(__linux__) && defined(IW6_CHECK_PREFETCH)
#include <immintrin.h>
// A bad x86 prefetch may not fault. In a separate build check its address and count.
static const unsigned char *firstHint, *pastHint;
static unsigned hints;
static bool badHint;
static inline void checkPrefetch(const void *p, size_t stride)
{
	if (!firstHint) return;
	const size_t offset = (64 + hints/2)*stride + (hints&1)*64;
	if (offset >= (size_t)(pastHint-firstHint) || p != firstHint+offset) badHint = true;
	++hints;
}
#define __builtin_prefetch(p) checkPrefetch(p, sizeof(GfxModelLightingUpdate))
#endif
#include "gfx_d3d/r_lighting_updates.h"
#if defined(__linux__) && defined(IW6_CHECK_PREFETCH)
#undef __builtin_prefetch
#endif

static const GfxModelLightingUpdate *base;
static unsigned char storage[8*1024*1024];
static unsigned char *image = storage;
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
		std::memset(dest, u->kind, 32);
	}
	sum += (unsigned)(dest - image) + u->kind;
}

// Device shims for the faithful, Direct3D and Vulkan function bodies.
struct GfxImage { struct { struct { unsigned resource; } basemap; } texture; };
struct Mapping { unsigned char *pData; unsigned RowPitch, DepthPitch; };
using D3D11_MAPPED_SUBRESOURCE = Mapping;
static Mapping nextMapping;
static int mapResult;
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
template<class T>
static T ComCall(unsigned, unsigned op, unsigned id, unsigned arg, unsigned mode, unsigned flags, Mapping *out)
{
	trace.insert(trace.end(), {op,id,arg,mode,flags});
	*out = nextMapping;
	return mapResult;
}
template<class T>
static void ComCall(unsigned, unsigned op, unsigned id, unsigned arg)
{
	trace.insert(trace.end(), {op,id,arg});
}
static HRESULT VkMap(unsigned, unsigned id, unsigned arg, unsigned mode, Mapping *out)
{
	return ComCall<HRESULT>(0,CTX_Map,id,arg,mode,0,out);
}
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
		nextMapping = {mapped.data(),pitch,depth};
		State initial{(int)(rng()&1),{(int)(rng()%16),16},{(int)(rng()%13),-1},
		              {images,images+1},images+2,{},16,image};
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
				    want.lockedBox.pData != modelLightGlob.lockedBox.pData ||
				    want.lockedBox.RowPitch != modelLightGlob.lockedBox.RowPitch ||
				    want.lockedBox.DepthPitch != modelLightGlob.lockedBox.DepthPitch) return false;
				for (int i = 0; i < 2; ++i)
					if (want.updateRowStart[i] != modelLightGlob.updateRowStart[i] ||
					    want.updateRowEnd[i] != modelLightGlob.updateRowEnd[i]) return false;
			}
		}
	}
	return true;
}

// A rejected map cannot advance rotation or consume the previous successful upload's dirty rows.
static bool failedUpdates()
{
	GfxImage images[3]{};
	for (unsigned i = 0; i < 3; ++i) images[i].texture.basemap.resource = i;
	constexpr unsigned pitch = 4096, depth = pitch*16;
	std::vector<unsigned char> mapped(depth*4);
	const GfxModelLightingUpdate record{256, 255, {}};
	base = &record;
	for (auto f : {d3d, vk})
	for (unsigned current : {0u,1u})
	for (unsigned failure = 0; failure < 5; ++failure)
	{
		const unsigned next = current ^ 1;
		State initial{(int)current,{0,4},{0,4},{images,images+1},images+2,{nullptr,123,456},16,image};
		modelLightGlob = initial;
		std::fill(mapped.begin(),mapped.end(),0xbd);
		std::fill(image,image+mapped.size(),0xcd);
		mapResult = failure < 2 ? -1 : 0;
		// A failed call may clear all outputs or leave what looks like a valid mapping.
		nextMapping = {mapped.data(),pitch,depth};
		if (failure == 0) nextMapping = {};
		if (failure == 2) nextMapping.pData = nullptr;
		if (failure == 3) --nextMapping.RowPitch;
		if (failure == 4) --nextMapping.DepthPitch;
		trace.clear();
		f(base,1);
		std::vector<unsigned> expected{Lock,CTX_Map,next,0,2,0};
		if (mapResult >= 0) expected.insert(expected.end(), {CTX_Unmap,next,0});
		expected.push_back(Unlock);
		if (trace != expected || modelLightGlob.currentImage != initial.currentImage ||
		    modelLightGlob.lockedBox.pData || modelLightGlob.lockedBox.RowPitch != 123 ||
		    modelLightGlob.lockedBox.DepthPitch != 456) return false;
		for (int i = 0; i < 2; ++i)
			if (modelLightGlob.updateRowStart[i] != initial.updateRowStart[i] ||
			    modelLightGlob.updateRowEnd[i] != initial.updateRowEnd[i]) return false;
		for (unsigned i = 0; i < mapped.size(); ++i)
			if (mapped[i] != 0xbd || image[i] != 0xcd) return false;

		mapResult = 0;
		nextMapping = {mapped.data(),pitch,depth};
		trace.clear();
		f(base,1);
		expected = {Lock,CTX_Map,next,0,2,0,Pitch,pitch,depth,0,8*pitch,CTX_Unmap,next,0,CTX_CopyResource,2,next,Unlock};
		if (trace != expected || modelLightGlob.currentImage != (int)next ||
		    modelLightGlob.updateRowStart[next] != 8 || modelLightGlob.updateRowEnd[next] != 8) return false;
		for (unsigned i = 0; i < mapped.size(); ++i)
		{
			const unsigned row = (i%depth)/pitch;
			if (mapped[i] != (row >= current*4 && row < 12 ? image[i] : 0xbd)) return false;
		}
	}
	return true;
}

#if defined(__linux__)
// Put the exact record range against either guard page. Keep records read-only
// during the scan and end texel 65535's 32-byte destination at another guard.
struct Guard
{
	const size_t page = sysconf(_SC_PAGESIZE);
	const size_t bytes;
	unsigned char *region;
	Guard(size_t n) : bytes((n+page-1)/page*page)
	{
		region = (unsigned char *)mmap(nullptr,bytes+2*page,PROT_NONE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
	}
	~Guard() { if (region != MAP_FAILED) munmap(region,bytes+2*page); }
	bool protect(int prot)
	{
		return region != MAP_FAILED && (!bytes || !mprotect(region+page,bytes,prot));
	}
};

static bool guardedScans(bool avx2)
{
	constexpr unsigned pitch = 4096, extent = 2045*pitch;
	Guard output(extent);
	if (!output.protect(PROT_READ | PROT_WRITE)) return false;
	image = output.region+output.page+output.bytes-extent;
	std::mt19937 rng(131);
	std::vector<unsigned> sizes{0,1,2,7,8,15,16,22,23,24,25,30,31,32,33,63,64,65,255,256,511,512,7167,7168,7169};
	for (unsigned cut : {3072,6144})
		for (unsigned n = cut-2; n <= cut+34; ++n) sizes.push_back(n);
	for (bool atEnd : {false,true})
	for (unsigned n : sizes)
	{
		const size_t bytes = n*sizeof(GfxModelLightingUpdate);
		Guard input(bytes);
		if (!input.protect(PROT_READ | PROT_WRITE)) return false;
		auto *records = (GfxModelLightingUpdate *)(input.region+input.page+(atEnd ? input.bytes-bytes : 0));
		base = records;
		for (unsigned pattern = 0; pattern < 36; ++pattern)
		{
			if (!input.protect(PROT_READ | PROT_WRITE)) return false;
			int lo = 2048, hi = -1;
			std::vector<unsigned> events;
			events.reserve(2*n);
			for (unsigned i = 0; i < n; ++i)
			{
				auto &r = records[i];
				r.lightingTexel = i+1 == n || i%53 == 4 ? 65535 : i == 0 ? 0 : rng()%65536;
				// Exactly 0..31 activity transitions in the first mask, then random activity.
				bool active;
				if (pattern < 32) active = i < 32 ? (std::min(i,pattern)&1) : (rng()&1);
				else if (pattern == 32) active = false;
				else if (pattern == 33) active = true;
				else if (pattern == 34) active = i&1;
				else active = i+1 == n;
				r.kind = active ? 1+rng()%255 : 0;
				r.rest[0] = 0xff;
				if (r.kind)
				{
					const int row = (r.lightingTexel >> 5) & 0x7fffffc;
					lo = std::min(lo,row);
					hi = std::max(hi,row);
					events.push_back(i);
					events.push_back(pitch*row + 32*(r.lightingTexel & 127));
				}
			}
			if (!input.protect(PROT_READ)) return false;
			// Also exercise the stream helper directly around the lookahead boundary.
			for (int path : {-1,1,2})
			{
				if (path > 0 && !avx2) continue;
				if (path == 2 && n > 65) continue;
				__atomic_store_n(&iw6Avx2State,path > 0 ? 1 : -1,__ATOMIC_RELAXED);
				int a = 2048, b = -1;
				trace.clear();
#ifdef IW6_CHECK_PREFETCH
				firstHint = (unsigned char *)records;
				pastHint = firstHint+bytes;
				hints = 0;
				badHint = false;
#endif
				if (path == 2) R_StreamLights(records,n,image,pitch,a,b);
				else R_WriteLights(records,n,image,pitch,a,b);
				if (a != lo || b != hi || trace != events) return false;
#ifdef IW6_CHECK_PREFETCH
				firstHint = nullptr;
				bool stream = path == 2 || (path == 1 && n >= 6144 && pattern >= 13 && pattern <= 19);
				if (badHint || hints != (stream && n > 64 ? 2u*(n-64) : 0u)) return false;
#endif
			}
		}
	}
	image = storage;
	return true;
}
#endif

using Write = void(*)(const GfxModelLightingUpdate *, unsigned, unsigned char *, unsigned, int &, int &);

int main()
{
	if (!failedUpdates()) return 4;
	puts("20 rejected maps and retries matched");
	const bool avx2 = IW6_HasAVX2();
#if defined(__linux__)
	if (!guardedScans(avx2)) return 5;
	puts(avx2 ? "15552 guard-page scans matched" : "7128 baseline guard-page scans matched");
#endif
	if (!avx2) return 77;
	sum = 0;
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
