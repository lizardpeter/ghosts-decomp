// P0137. End each range at a protected page and make all inputs read-only.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <sys/mman.h>
#include <unistd.h>
#define __forceinline inline __attribute__((always_inline))
#include "xanim/bone_matrices.h"
#include "axis.inl"
#include "r_skin_range.h"

#ifdef IW6_TEST_MS_ABI
extern "C" __attribute__((ms_abi)) void SkinTestAxis(const float (*m)[4], float *q)
{
	Axis4ToQuat(m, q);
}
extern "C" __attribute__((ms_abi)) void SkinTestMS(DObjSkelMat *, DObjSkelDQ *, const DObjAnimMat *,
                                                   const DObjAnimMat *, const int *, int, int, int, int);
#endif

template <typename T> struct Guard
{
	size_t page = sysconf(_SC_PAGESIZE);
	size_t size;
	unsigned char *region;
	Guard(size_t n) : size((n * sizeof(T) + 64 + page - 1) / page * page)
	{
		region = (unsigned char *)mmap(nullptr, size + 2 * page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (region == MAP_FAILED) std::abort();
		writable(true);
	}
	~Guard()
	{
		munmap(region, size + 2 * page);
	}
	void writable(bool on)
	{
		if (mprotect(region + page, size, on ? PROT_READ | PROT_WRITE : PROT_READ)) std::abort();
	}
	T *get(int n)
	{
		return reinterpret_cast<T *>(region + page + size - sizeof(T) * n);
	}
	T *poison(int n)
	{
		auto p = get(n);
		std::memset((unsigned char *)p - 64, 0xcd, sizeof(T) * n + 64);
		return p;
	}
	bool matches(const T *expected, int n)
	{
		if (std::memcmp(get(n), expected, n * sizeof(T))) return false;
		for (int i = 1; i <= 64; ++i)
			if (((unsigned char *)get(n))[-i] != 0xcd) return false;
		return true;
	}
};

static DObjAnimMat randomBone(std::mt19937 &rng)
{
	DObjAnimMat m;
	float len = 0;
	for (float &x : m.quat)
	{
		x = (int)rng() * 0x1p-31f;
		len += x * x;
	}
	m.transWeight = 2.0f / len;
	for (float &x : m.trans)
		x = (int)rng() * 0x1p-23f;
	return m;
}

__attribute__((noinline)) static void run(DObjSkelMat *m, DObjSkelDQ *q, const DObjAnimMat *base,
                                          const DObjAnimMat *pose, const int *bits, int first, int count, int mode)
{
#ifdef IW6_TEST_MS_ABI
	SkinTestMS(m, q, base, pose, bits, first, count, mode, 3);
#else
	if (!mode)
		SkinRange<false>(base, pose, bits, first, count, m + first, q + first, true, true, true);
	else
		SkinRange<true>(base, pose, bits, first, count, mode == 1 ? nullptr : m, q, true, true, true);
#endif
}

int main()
{
	if (!IW6_HasAVX2()) return 77;
	Guard<int> maskGuard(8);
	Guard<DObjAnimMat> baseGuard(256), poseGuard(256);
	Guard<DObjSkelMat> matGuard(256);
	Guard<DObjSkelDQ> dqGuard(256);
	DObjSkelMat refM[256], scratch;
	DObjSkelDQ refQ[256];
	std::mt19937 rng(137);
	unsigned comparisons = 0, partial = 0, clipped = 0, multi = 0;
	for (int first = 0; first < 64; ++first)
		for (int count :
		     {0,  1,  2,  3,  4,   5,   6,   7,   8,   9,   10,  11,  15,  16,  17,  23,          24,         25, 29,
		      30, 31, 32, 33, 34,  35,  39,  40,  47,  48,  49,  61,  62,  63,  64,  65,          66,         71, 72,
		      73, 95, 96, 97, 127, 128, 129, 159, 160, 161, 191, 192, 193, 223, 224, 255 - first, 256 - first})
		{
			int end = first + count;
			if (end > 256) continue;
			int words = count ? (end + 31) / 32 : 0;
			baseGuard.writable(true);
			poseGuard.writable(true);
			auto base = baseGuard.get(count);
			auto pose = poseGuard.get(end);
			for (int i = 0; i < count; ++i)
				base[i] = randomBone(rng);
			for (int i = 0; i < end; ++i)
				pose[i] = randomBone(rng);
			if (count && (first % 4 == 0)) pose[end - 1].trans[0] = 0x1p32f;
			if (count > 7 && first % 7 == 0) base[7].trans[1] = -0x1p35f;
			baseGuard.writable(false);
			poseGuard.writable(false);
			for (int pattern = 0; pattern < 20; ++pattern)
			{
				maskGuard.writable(true);
				int *bits = maskGuard.get(words);
				// All bits before and after the model in the two boundary words remain set.
				std::fill_n(bits, words, -1);
				bool active[256] = {};
				if (pattern <= 9)
				{
					int n = std::min(count, pattern);
					for (int j = 0; j < n; ++j)
						active[n == 1 ? count - 1 : j * (count - 1) / (n - 1)] = true;
				}
				else
					for (int i = 0; i < count; ++i)
					{
						int b = first + i;
						switch (pattern)
						{
						case 10:
							active[i] = true;
							break;
						case 11:
							active[i] = i % 2;
							break;
						case 12:
							active[i] = i % 5 == 0 || i == count - 1;
							break;
						case 13:
							active[i] = (b % 32 == 31 || b % 32 == 0);
							break;
						case 14:
							active[i] = i < 2 || i >= count - 6;
							break;
						case 15:
							active[i] = (b % 32 >= 28 || b % 32 < 4);
							break;
						case 16:
							active[i] = i == 0 || i == 2 || i == 32 || i == 90 || i == 96 || i == 127 || i == 161 ||
							            i == 219 || i >= count - 2;
							break;
						case 17:
							active[i] = rng() % 8 == 1;
							break;
						case 18:
							active[i] = rng() % 3 == 0;
							break;
						case 19:
							active[i] = rng() % 2;
							break;
						}
					}
				int n = 0, left = -1, right = -1;
				for (int i = 0; i < count; ++i)
				{
					int b = first + i;
					if (!active[i])
						bits[b / 32] &= ~(0x80000000u >> (b % 32));
					else
					{
						if (left < 0) left = b / 32;
						right = b / 32;
						++n;
					}
				}
				maskGuard.writable(false);
				for (int mode = 0; mode < 3; ++mode)
				{
					const int outCount = mode ? count : end;
					auto m = matGuard.poison(outCount);
					auto q = dqGuard.poison(outCount);
					std::memset(refM, 0xcd, sizeof refM);
					std::memset(refQ, 0xcd, sizeof refQ);
					// Independent selection and model-local indexing, no mask extraction from the kernel.
					for (int i = 0; i < count; ++i)
						if (active[i])
						{
							int j = mode ? i : first + i;
							R_SkinBone(base + i, pose + first + i, mode == 1 ? &scratch : refM + j, refQ + j);
						}
					run(m, q, base, pose, bits, first, count, mode);
					if (!matGuard.matches(refM, outCount) || !dqGuard.matches(refQ, outCount))
					{
						fprintf(stderr, "FAIL first=%d count=%d mode=%d pattern=%d n=%d\n", first, count, mode, pattern,
						        n);
						return 1;
					}
					++comparisons;
					if (n >= 4 && n < 8 && right > left) ++partial;
					if (count && end % 32) ++clipped;
					if (left >= 0 && left < right) ++multi;
				}
			}
		}
	printf("%u matches, %u live past-end masks, %u multiword masks, %u multiword 4-7 active comparisons\n", comparisons,
	       clipped, multi, partial);
}
