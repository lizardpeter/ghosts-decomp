// Standalone experiment for CG_BuildItemList, Store 1402D2300. Measures the
// prediction candidate list only, without running a trace or testing a pickup.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>

#include <immintrin.h>

// Parse a Windows TLS declaration unrelated to this test in cg_local_mp.h.
#define __declspec(x)
#include "cgame_mp/cg_local_mp.h"
#undef __declspec

centity_s cg_entitiesArray[1][2048];
static int cg_itemEntityCount, cg_itemLocalClientNum;
static centity_s *cg_itemEntities[256];
static bool useAvx2;
#include "reference.inl"

static_assert(__builtin_offsetof(snapshot_s, numEntities) == 0x3C80, "Store entity count");
static_assert(__builtin_offsetof(snapshot_s, entities) == 0x3C88, "Store entities");

static inline centity_s *ItemEntity(LocalClientNum_t local, const unsigned char *entities, int i)
{
	return CG_GetEntity(local, *(const int *)(entities + 0x108 * i));
}

static inline int ItemTail(LocalClientNum_t local, const unsigned char *entities, int n, int i, int count)
{
	for (; i < n; ++i)
	{
		centity_s *cent = ItemEntity(local, entities, i);
		if (cent->nextState.eType == 3 && (unsigned char)cent->nextState.weapon.data)
			cg_itemEntities[count++] = cent;
	}
	return count;
}

// Snapshots and local entities have different strides. Load the eight types
// independently before the vector comparison so no gather depends on another.
__attribute__((target("avx2")))
static int FilterItems(LocalClientNum_t local, const unsigned char *entities, int n)
{
	int i = 0, count = 0;
	for (; i <= n - 8; i += 8)
	{
		const __m256i types = _mm256_setr_epi32(
			ItemEntity(local, entities, i + 0)->nextState.eType, ItemEntity(local, entities, i + 1)->nextState.eType,
			ItemEntity(local, entities, i + 2)->nextState.eType, ItemEntity(local, entities, i + 3)->nextState.eType,
			ItemEntity(local, entities, i + 4)->nextState.eType, ItemEntity(local, entities, i + 5)->nextState.eType,
			ItemEntity(local, entities, i + 6)->nextState.eType, ItemEntity(local, entities, i + 7)->nextState.eType);
		const __m256i items = _mm256_cmpeq_epi32(types, _mm256_set1_epi32(3));
		unsigned mask = _mm256_movemask_ps(_mm256_castsi256_ps(items));
		// With three or more item candidates go back to scalar for this group and the rest.
		const unsigned rest = mask & (mask - 1);
		if (rest & (rest - 1))
			break;
		while (mask)
		{
			centity_s *cent = ItemEntity(local, entities, i + __builtin_ctz(mask));
			if ((unsigned char)cent->nextState.weapon.data)
				cg_itemEntities[count++] = cent;
			mask &= mask - 1;
		}
	}
	return ItemTail(local, entities, n, i, count);
}

static void TestBuildItemList(LocalClientNum_t localClientNum, const snapshot_s *nextSnap)
{
	const int n = nextSnap->numEntities;
	const unsigned char *entities = (const unsigned char *)nextSnap + 0x3C88;
	cg_itemEntityCount = 0;
	cg_itemLocalClientNum = localClientNum;
	cg_itemEntityCount = n >= 64 && useAvx2 ? FilterItems(localClientNum, entities, n)
	                                             : ItemTail(localClientNum, entities, n, 0, 0);
}

struct Frame
{
	snapshot_s snap;
	unsigned char extra[255][0x108];

	void setNumber(int i, int id)
	{
		std::memcpy((unsigned char *)this + 0x3C88 + 0x108 * i, &id, sizeof id);
	}
};
static Frame frames[32];

using Build = void (*)(LocalClientNum_t, const snapshot_s *);
__attribute__((noinline)) static double measure(Build build, int sets)
{
	const auto start = std::chrono::steady_clock::now();
	for (unsigned i = 0; i < 4096; ++i)
	{
		build(LOCAL_CLIENT_0, &frames[i & (sets - 1)].snap);
		__asm__ volatile("" ::: "memory");
	}
	return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / 4096;
}

int main()
{
	std::mt19937 rng(128);
	const bool wide = __builtin_cpu_supports("avx2");
	for (int t = 0; t < 12000; ++t)
	{
		Frame &frame = frames[t % 32];
		const int count = t % 258 - 1;
		frame.snap.numEntities = count;
		for (int i = 0; i < count; ++i)
		{
			const int n = i % 13 ? rng() % 2048 : 2047;
			frame.setNumber(i, n);
			auto &s = cg_entitiesArray[0][n].nextState;
			s.eType = t % 5 == 0 || rng() % 100 < (unsigned)(t % 4) * 9 ? 3 : 0x103;
			s.weapon.data = t % 3 == 0 ? 0x100 : rng();
		}
		const auto local = t & 1 ? LOCAL_CLIENT_0 : LOCAL_CLIENT_COUNT;
		centity_s *expected[256];
		std::fill_n(cg_itemEntities, 256, nullptr);
		OriginalBuildItemList(local, &frame.snap);
		const int want = cg_itemEntityCount;
		std::memcpy(expected, cg_itemEntities, sizeof expected);
		for (int mode = 0; mode <= (int)wide; ++mode)
		{
			useAvx2 = mode != 0;
			std::fill_n(cg_itemEntities, 256, nullptr);
			cg_itemEntityCount = cg_itemLocalClientNum = -1;
			TestBuildItemList(local, &frame.snap);
			if (cg_itemEntityCount != want || cg_itemLocalClientNum != local ||
			    std::memcmp(cg_itemEntities, expected, sizeof expected))
			{
				std::printf("different list for count %d, trial %d, mode %d\n", count, t, mode);
				return 1;
			}
		}
	}
	std::printf("12000 snapshots passed (%d paths)\n", 1 + (int)wide);
	if (!wide) return 77;
	useAvx2 = true;
	// Each timing snapshot has unique entity IDs. The parity tests above
	// also exercise repeated IDs and low-byte-only weapon checks.
	int ids[2048];
	for (int i = 0; i < 2048; ++i) ids[i] = i;
	for (auto &frame : frames)
	{
		std::shuffle(ids, ids + 2048, rng);
		for (int j = 0; j < 256; ++j) frame.setNumber(j, ids[j]);
	}
	std::puts("Target item density, snapshot sets, entity count, median ns per call (9 samples)");
	for (unsigned density : {0u, 5u, 20u, 50u, 100u})
	{
		for (auto &e : cg_entitiesArray[0])
		{
			e.nextState.eType = rng() % 100 < density ? 3 : 2;
			e.nextState.weapon.data = rng();
		}
		for (int sets : {1, 32})
			for (int n : {32, 128, 256})
			{
				for (auto &frame : frames) frame.snap.numEntities = n;
				double samples[2][9];
				for (int i = 0; i < 18; ++i)
				{
					const int k = (i ^ (i >> 1)) & 1;
					samples[k][i / 2] = measure(k ? TestBuildItemList : OriginalBuildItemList, sets);
				}
				for (auto &s : samples) std::sort(s, s + 9);
				std::printf("%3u%% %2d sets %3d entities original %.1f prototype %.1f ns\n",
				            density, sets, n, samples[0][4], samples[1][4]);
			}
	}
}
