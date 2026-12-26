// P0133. Build with tests/enhanced/subdiv_native.py on an x86-64 Linux host.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>
#define __declspec(x)
#include "../../enhanced/gfx_d3d/r_subdiv.cpp"
#undef __declspec

static dvar_t load;
const dvar_t *r_loadForRenderer = &load;
static unsigned uploads;
static const void *firstFlags;
static unsigned firstBytes;
static unsigned firstValue;

// The native test runs the original buffer creation loop. Only resource calls
// are fakes. A flag-buffer observer checks that conversion precedes upload.
using IndexBufferWithName = void (*)(ID3D11Buffer **, int, const void *, const char *);
static void sub_140601970(ID3D11Buffer **, int, const void *, const char *) {}
static void sub_1401AC3F0(ID3D11Buffer *, const char *, ID3D11ShaderResourceView **) {}
static void sub_1401AC5B0(ID3D11Buffer **) {}
static void sub_1401AC0E0(ID3D11ShaderResourceView **) {}
static void sub_1401AC310(unsigned bytes, unsigned, D3D11_USAGE, const void *data, const char *, ID3D11Buffer **buffer)
{
	*buffer = nullptr;
	if (!uploads++)
	{
		firstFlags = data;
		firstBytes = bytes;
		firstValue = *(const unsigned *)data;
	}
}
__attribute__((noinline))
#include "loader.inl"

static bool check(bool wide)
{
	std::mt19937 rng(133);
	__atomic_store_n(&iw6Avx2State, wide ? 1 : -1, __ATOMIC_RELAXED);
	for (unsigned pass = 0; pass < 6000; ++pass)
	{
		const unsigned n = pass < 1025 ? pass : rng()%8193;
		const unsigned offset = 1 + rng()%8;
		std::vector<unsigned> in(n + offset + 1);
		for (unsigned &v : in) v = rng();
		if (pass == 1024)
			for (unsigned i = 0; i < n; ++i) in[offset+i] = i | 0xfffffc00u;
		unsigned second[] = {0xabc00100,0xdef00200};
		XSurfaceSubdivLevel levels[2] = {};
		XSurfaceSubdivInfo info = {};
		XSurface surf = {};
		surf.subdiv = &info;
		surf.subdivLevelCount = pass < 1025 ? 2 : rng()%3;
		info.levels = levels;
		levels[0].regularPatchCount = n;
		levels[1].regularPatchCount = 2;
		levels[1].regularPatchFlags = second;
		bool enabled = pass < 1025 || (rng() & 1);
		load.current.enabled = enabled;
		const unsigned original = pass < 1025 ? 0 : rng() & 0xff;
		info.flags = original;
		auto expected = in;
		levels[0].regularPatchFlags = expected.data()+offset;
		uploads = 0;
		sub_1401B4100(&surf);
		const auto flags = info.flags;
		const unsigned total = uploads;
		const unsigned bytes = firstBytes, first = firstValue;
		info.flags = original;
		levels[0].regularPatchFlags = in.data()+offset;
		uploads = 0;
		sub_1401B3DC0(nullptr, &surf);
		if (expected != in || flags != info.flags || total != uploads ||
		    second[0] != 0xabc00100 || second[1] != 0xdef00200) return false;
		if (total && (bytes != firstBytes || first != firstValue || firstFlags != (n ? in.data()+offset : second)))
			return false;
	}
	return true;
}

static double measure(XSurface *s, bool enhanced)
{
	const int reps = 1048576/s->subdiv->levels->regularPatchCount;
	auto start = std::chrono::steady_clock::now();
	for (int i = 0; i < reps; ++i)
	{
		s->subdiv->flags = 0;
		if (enhanced) sub_1401B3DC0(nullptr,s);
		else sub_1401B4100(s);
	}
	return std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-start).count()/reps;
}

int main()
{
	const bool wide = IW6_HasAVX2();
	if (!check(false) || (wide && !check(true))) return 1;
	std::printf("%u subdivision uploads matched\n", wide ? 12000 : 6000);
#ifdef IW6_VERIFY_ONLY
	return 0;
#endif
	if (!wide) return 77;
	std::mt19937 rng(313);
	for (unsigned n : {8,16,32,64,128,256,512,1024,4096,8192})
	{
		std::vector<unsigned> flags(n);
		for (auto &v : flags) v = rng();
		XSurfaceSubdivInfo info = {};
		XSurfaceSubdivLevel level = {};
		XSurface surf = {};
		surf.subdiv = &info;
		surf.subdivLevelCount = 1;
		info.levels = &level;
		level.regularPatchFlags = flags.data();
		level.regularPatchCount = n;
		load.current.enabled = true;
		double time[2][11];
		for (int i = 0; i < 22; ++i)
		{
			const int j = (i+i/2)&1;
			time[j][i/2] = measure(&surf,j);
		}
		for (auto &row : time) std::sort(row,row+11);
		std::printf("%u patches, current %.1f ns, dispatched %.1f ns\n",n,time[0][5],time[1][5]);
	}
}
