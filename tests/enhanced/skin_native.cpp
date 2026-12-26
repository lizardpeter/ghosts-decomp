// Native differential test and microbenchmark for P0123, P0124, P0128, P0134 and P0137.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#define __forceinline inline __attribute__((always_inline))
#include "xanim/bone_matrices.h"
#include <cmath>
#include "axis.inl"
#include "r_skin_range.h"

struct Output { DObjSkelMat m[256]; DObjSkelDQ q[256]; };
static DObjAnimMat base[256], pose[256];
static int bits[8];
static Output ref, got;

#ifdef IW6_TEST_MS_ABI
extern "C" __attribute__((ms_abi)) void SkinTestAxis(const float (*m)[4], float *q) { Axis4ToQuat(m, q); }
extern "C" __attribute__((ms_abi)) void SkinTestMS(DObjSkelMat *, DObjSkelDQ *, const DObjAnimMat *,
                                                  const DObjAnimMat *, const int *, int, int, int, int);
static void run(Output &o, int first, int n, int mode, int path)
{
	SkinTestMS(o.m, o.q, base, pose, bits, first, n, mode, path);
}
#else
__attribute__((noinline)) static void run(Output &o, int first, int n, int mode, int path)
{
	if (!mode)
		SkinRange<false>(base, pose, bits, first, n, o.m + first, o.q + first, path != 0, path >= 2, path == 3);
	else
		SkinRange<true>(base, pose, bits, first, n, mode == 1 ? nullptr : o.m, o.q, path != 0, path >= 2, path == 3);
}

#endif

// Independent single-bone walk. A shared indexing bug in both vector paths
// must not be able to make a comparison pass.
static void reference(Output &o, int first, int count, int mode)
{
	for (int i = 0; i < count; ++i)
	{
		int index = first + i;
		if (!(bits[index / 32] & (0x80000000u >> (index % 32)))) continue;
		DObjSkelMat scratch;
		R_SkinBone(&base[i], &pose[index], mode == 1 ? &scratch : &o.m[mode ? i : index],
		           &o.q[mode ? i : index]);
	}
}

int main()
{
	if (IW6_HasAVX2() != !!__builtin_cpu_supports("avx2")) return 2;
	if (!IW6_HasAVX2()) return 77;
	std::mt19937 rng(96);
	for (int k = 0; k < 4000; ++k)
	{
		for (auto m : {base, pose})
			for (int i = 0; i < 256; ++i)
			{
				float len = 0;
				for (float &x : m[i].quat) { x = (int)rng() * 0x1p-31f; len += x*x; }
				m[i].transWeight = 2.0f / len;
				for (float &x : m[i].trans) x = (int)rng() * 0x1p-23f;
				if (k % 13 == 0) m[i] = {{0,-0.0f,0,1},{0,0,0},2};
			}
		for (int &x : bits) x = k%3 == 0 ? -1 : k%3 == 1 ? (int)rng() : 0x55555555;
		int first = rng()%254, n = rng()%(255-first);
		if (k < 256)
		{
			// Force all four Axis4ToQuat choices in the same batch, including
			// signed zero and a final batch ending exactly at the mask boundary.
			for (int &x : bits) x = -1;
			first = k % 32;
			n = 256 - first;
			for (int j = 0; j < n; ++j)
			{
				base[j] = {{0,0,0,1},{0,0,0},2};
				pose[first+j] = {{0,-0.0f,0,0},{1,2,3},2};
				pose[first+j].quat[j%4] = 1;
			}
		}
		for (int mode = 0; mode < 3; ++mode)
		{
			memset(&ref, 0xcd, sizeof ref);
			reference(ref, first, n, mode);
			for (int path = 0; path < 4; ++path)
			{
				memset(&got, 0xcd, sizeof got);
				run(got, first, n, mode, path);
				if (memcmp(&ref, &got, sizeof got))
				{
					printf("failure case %d mode %d path %d\n",k,mode,path);
					return 1;
				}
			}
		}
	}
	// Cover every initial bit position and 0..9 selected bones, including
	// empty intervening words, a partial vector and a full vector plus a tail.
	// A set bit just past the last bone must never contribute a lane.
	const int positions[] = {0, 2, 32, 90, 96, 127, 161, 219, 223, 224};
	for (int first = 0; first < 32; ++first)
	for (int selected = 0; selected <= 9; ++selected)
	{
		memset(bits, 0, sizeof bits);
		if (first) bits[0] = (int)(~0u << (32 - first));
		for (int offset : positions)
		{
			const int bit = first + offset;
			bits[bit >> 5] |= (int)(0x80000000u >> (bit & 31));
		}
		for (int mode = 0; mode < 3; ++mode)
		{
			memset(&ref, 0xcd, sizeof ref);
			memset(&got, 0xcd, sizeof got);
			reference(ref, first, positions[selected], mode);
			run(got, first, positions[selected], mode, 3);
			if (memcmp(&ref, &got, sizeof got))
			{
				printf("sparse failure first %d selected %d mode %d\n", first, selected, mode);
				return 4;
			}
		}
	}
	// Overflow-generated NaNs can carry different sign bits under different
	// compiler ABIs. Compare every vector path to its own ABI's SSE code.
	// Preserve the ordinary benchmark inputs after the stress cases.
	DObjAnimMat savedBase[256], savedPose[256];
	memcpy(savedBase, base, sizeof base);
	memcpy(savedPose, pose, sizeof pose);
	for (int k = 0; k < 320; ++k)
	{
		for (auto m : {base, pose})
			for (int i = 0; i < 256; ++i)
			{
				const unsigned values[] = {0x80000000u, 0, 0x00800000u, 0x7f7fffffu, 0xff7fffffu,
				                           1, 0x80000001u, 0x3f800000u, 0xbf800000u, 0x7fc00055u, 0x7f800000u};
				unsigned raw[8];
				for (auto &v : raw) v = values[rng() % 11];
				if (i % (1 + k%13) == 0) memcpy(&m[i], raw, sizeof raw);
				else m[i] = {{0,0,0,1},{1,2,3},2};
			}
		for (int &x : bits)
			x = k < 256 ? (k%3 == 0 ? -1 : k%3 == 1 ? (int)rng() : 0x55555555) :
			              (k < 288 ? 0x10101010 : 0x01000000);
		for (int mode = 0; mode < 3; ++mode)
		{
			memset(&ref, 0xcd, sizeof ref);
			run(ref, k%32, 256-k%32, mode, 0);
			for (int path = 1; path < 4; ++path)
			{
				memset(&got, 0xcd, sizeof got);
				run(got, k%32, 256-k%32, mode, path);
				if (memcmp(&ref, &got, sizeof got))
				{
					printf("extreme input failure %d mode %d path %d\n",k,mode,path);
					return 3;
				}
			}
		}
	}
	memcpy(base, savedBase, sizeof base);
	memcpy(pose, savedPose, sizeof pose);
	puts("48000 ordinary, 960 mask boundary and 2880 extreme input comparisons passed");
#ifdef IW6_VERIFY_ONLY
	return 0;
#endif
	for (int mask : {-1, (int)0xcccc3333u, 0x55555555, 0x11111111, 0x10101010, (int)0x80008000u, 0x01000000, (int)0xfff0fff0u, 0})
	for (int mode = 0; mode < 3; ++mode)
	{
		for (int &x : bits) x = mask;
		double times[4][9];
		for (int i = 0; i < 36; ++i)
		{
			int path = (i+i/4)%4;
			auto start = std::chrono::steady_clock::now();
			for (int j = 0; j < 3000; ++j) run(got, 0, 128, mode, path && IW6_HasAVX2() ? path : 0);
			times[path][i/4] = std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-start).count()/3000;
		}
		for (auto &t : times) std::sort(t,t+9);
		printf("%08x mode %d SSE %.0f pairs %.0f batch %.0f sparse %.0f ns\n",(unsigned)mask,mode,times[0][4],times[1][4],times[2][4],times[3][4]);
	}
}
