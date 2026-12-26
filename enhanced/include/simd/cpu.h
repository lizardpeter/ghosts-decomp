#pragma once

// Freestanding DLL: no CRT feature initializer. Concurrent first calls may
// repeat the probe. No other data depends on the cache becoming visible.
static inline bool IW6_ProbeAVX2()
{
	unsigned a, b, c, d;
	__asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "0"(0u), "2"(0u));
	if (a < 7) return false;
	__asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "0"(1u), "2"(0u));
	if ((c & 0x1c000000u) != 0x1c000000u) return false; // XSAVE, OSXSAVE, AVX
	__asm__ volatile("xgetbv" : "=a"(a), "=d"(d) : "c"(0u));
	if ((a & 6) != 6) return false; // XMM and YMM state
	__asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "0"(7u), "2"(0u));
	return (b & 32) != 0;
}

inline int iw6Avx2State = 0;

static inline bool IW6_HasAVX2()
{
	int value = __atomic_load_n(&iw6Avx2State, __ATOMIC_RELAXED);
	if (!value)
	{
		value = IW6_ProbeAVX2() ? 1 : -1;
		__atomic_store_n(&iw6Avx2State, value, __ATOMIC_RELAXED);
	}
	return value > 0;
}

// The freestanding baseline cannot assume POPCNT or link a compiler runtime
// population-count helper. Sum the four byte counts with unsigned arithmetic.
static inline unsigned IW6_CountBits(unsigned x)
{
	x -= (x >> 1) & 0x55555555u;
	x = (x & 0x33333333u) + ((x >> 2) & 0x33333333u);
	x = (x + (x >> 4)) & 0x0f0f0f0fu;
	return (x * 0x01010101u) >> 24;
}
