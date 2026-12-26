// P0130. Native spectrum and water pixel test. No renderer, FFT or graphics device needed.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <random>
#include <immintrin.h>

#define WATER_SIN_TABLE_SIZE 1024
#define WATER_COS_OFFSET 255

struct water_t
{
	float *H0X, *H0Y, *wTerm;
	int M, N;
	struct { float floatTime; } writable;
};

static __m128 g_fltMin, g_negativeZero, g_one;
#include "gfx_d3d/r_water_samples.h"

static float h0x[4097], h0y[4097], freq[4097], table[1024];
static float ax[4097], ay[4097], bx[4097], by[4097];
static unsigned char a[4098], b[4098];
static water_t water{h0x + 1, h0y + 1, freq + 1, 0, 1, {0}};

// Use fmod to compute the wrapped low bits without an out-of-range float-to-unsigned conversion.
static void reference(float *x, float *y, float time)
{
	for (int i = 0; i < water.M; ++i)
	{
		float w = water.wTerm[i];
		float phase = time * w;
		unsigned k = std::isfinite(phase) ? (unsigned)(int)std::fmod(phase,1024.0f) & 1023 : 0;
		x[i] = w == 0 ? 0.0f : table[(k + 255) & 1023] * water.H0X[i];
		y[i] = w == 0 ? 0.0f : table[k] * water.H0Y[i];
	}
}

static void setup(std::mt19937 &rng, int n, unsigned zeros)
{
	water.M = n;
	auto randFloat = [&]() { return (int)rng() * 0x1p-31f; };
	for (float &t : table) t = randFloat();
	for (int i = 0; i < n; ++i)
	{
		water.H0X[i] = randFloat() * 50;
		water.H0Y[i] = randFloat() * 50;
		water.wTerm[i] = rng()%100 < zeros ? 0.0f : randFloat() * 10;
	}
}

#define WATER_MAX_SAMPLES 4096
#define WATER_SIN_TABLE_SCALE 162.97466f
struct WaterWorkerCmd { water_t *water; };
struct WaterGlob { float HX[4096], HY[4096]; unsigned char pixels[4096]; };
static WaterGlob waterGlob;
static struct { float sinTable[1024]; } waterGlobStatic;
// Identity transform retains the actual spectrum for comparison and feeds it into the pixel stage.
static void WaterAmplitudesFromFrequencies(float *, float *, const water_t *) {}
// Exercise both staging copy paths with mocked maps and row padding.
using HRESULT = int;
struct ID3D11Resource {};
struct D3D11_MAPPED_SUBRESOURCE { void *pData; unsigned RowPitch; };
static struct { void *immediateContext; } dx;
enum { CTX_Map, CTX_Unmap, D3D11_MAP_WRITE };
static int maps, unmaps, unlocks, failure;
static unsigned char stagingBytes[128];
static void R_UnlockImmediateContext() { ++unlocks; }
static HRESULT VkMap(void *, ID3D11Resource *, unsigned, unsigned, D3D11_MAPPED_SUBRESOURCE *m)
{
	++maps;
	m->pData = failure == 2 ? nullptr : stagingBytes;
	m->RowPitch = failure == 3 ? 3 : 8;
	return failure == 1 ? -1 : 0;
}
static void VkUnmap(void *, ID3D11Resource *, unsigned) { ++unmaps; }
template<class T> static T ComCall(void *ctx, int, ID3D11Resource *r, unsigned i, unsigned mode,
                                   unsigned, D3D11_MAPPED_SUBRESOURCE *m)
{
	return VkMap(ctx,r,i,mode,m);
}
template<class T> static T ComCall(void *ctx, int, ID3D11Resource *r, unsigned i) { VkUnmap(ctx,r,i); }
#include "workers.inl"

static bool uploads()
{
	for (auto f : {upload_d3d, upload_vk})
	for (failure = 0; failure < 6; ++failure)
	{
		maps = unmaps = unlocks = 0;
		memset(stagingBytes,0xcd,sizeof stagingBytes);
		memset(waterGlob.pixels,0x42,sizeof waterGlob.pixels);
		f(failure == 4 ? 5 : 4, failure == 5 ? 0 : 4, 16);
		if (unlocks != 1 || maps != (failure < 4) || unmaps != (failure < 4 && failure != 1)) return false;
		for (unsigned i = 0; i < sizeof stagingBytes; ++i)
			if (stagingBytes[i] != (!failure && i < 32 && i%8 < 4 ? 0x42 : 0xcd)) return false;
	}
	return true;
}

static bool workers()
{
	std::mt19937 rng(1300);
	WaterWorkerCmd cmd{&water};
	for (auto f : {d3d,vk})
	{
		for (int n : {-1, 0, 65, 0x7fffffff})
		{
			water.N = n;
			water.M = 64;
			std::memset(&waterGlob, 0xcd, sizeof(waterGlob));
			WaterGlob untouched = waterGlob;
			f(&cmd);
			if (std::memcmp(&waterGlob, &untouched, sizeof(untouched))) return false;
		}
	}
	water.N = 1;
	for (int k = 0; k < 250; ++k)
	{
		setup(rng, 16 << (rng()%9), k%101);
		// Restrict the original's unsigned conversion to its defined C++ domain.
		for (int i = 0; i < water.M; ++i) water.wTerm[i] = std::fabs(water.wTerm[i]);
		water.writable.floatTime = rng()%1000;
		std::copy(table,table+1024,waterGlobStatic.sinTable);
		std::memset(&waterGlob,0xcd,sizeof(waterGlob));
		stock(&cmd);
		WaterGlob expected = waterGlob;
		for (int state : {-1,1})
		{
			__atomic_store_n(&iw6Avx2State, state, __ATOMIC_RELAXED);
			for (auto f : {d3d,vk})
			{
				std::memset(&waterGlob,0xcd,sizeof(waterGlob));
				f(&cmd);
				if (std::memcmp(&waterGlob,&expected,sizeof(expected))) return false;
			}
		}
	}
	return true;
}

static int check()
{
	std::mt19937 rng(130);
	const float phases[] = {0.0f, -0.0f, -1.99f, 0.99999f, 1023.999f, -1024.0f, 1025.0f,
	                        0x1p31f+256, -0x1p31f-256, 0x1p32f+512, 0x1p56f, 0x1p-140f,
	                        INFINITY, -INFINITY, NAN, 0x1.fffffep127f};
	for (int k = 0; k < 2000; ++k)
	{
		int n = k < 256 ? (k+1)*16 : 16 << (rng()%9);
		setup(rng, n, k%101);
		float time = k%3 ? (int)rng() * 0x1p-13f : 1.0f;
		if (k%4 != 1)
			std::copy(phases, phases+16, water.wTerm);
		for (int i = 0; i < 2; ++i)
		{
			water.H0X[i] = INFINITY;
			water.H0Y[i] = NAN;
			water.wTerm[i] = i ? -0.0f : 0.0f;
		}
		reference(ax+1, ay+1, time);
		for (auto f : {WaterSpectrumScalar, WaterSpectrumAVX2})
		{
			std::fill_n(bx,4097,-12345.0f);
			std::fill_n(by,4097,-12345.0f);
			f(bx+1, by+1, &water, table, time, n);
			if (memcmp(ax+1,bx+1,n*4) || memcmp(ay+1,by+1,n*4)) return 1;
			if (bx[0] != -12345 || by[0] != -12345 || (n<4096 && (bx[n+1] != -12345 || by[n+1] != -12345))) return 2;
		}
		// Use different constants per lane to catch accidental scalar broadcasts.
		g_one = _mm_set1_ps(1.0f);
		g_fltMin = k%2 ? _mm_setr_ps(0,0.01f,0.5f,2) : _mm_set1_ps(0x1p-126f);
		g_negativeZero = k%2 ? _mm_setr_ps(-0.25f,0.1f,-0.15f,0) : _mm_set1_ps(-0.0f);
		for (int i = 1; i <= n; ++i)
		{
			ax[i] = (int)rng() * 0x1p-31f * n;
			ay[i] = (int)rng() * 0x1p-31f * n;
		}
		if (k%3 == 0) std::copy(phases,phases+16,ax+1);
		memset(a, 0xcd, sizeof(a));
		memset(b, 0xcd, sizeof(b));
		WaterPixelsFromAmplitudes(a+1,ax+1,ay+1,&water);
		WaterPixelsAVX2(b+1,ax+1,ay+1,n);
		if (memcmp(a,b,sizeof(a))) return 3;
	}
	return 0;
}

__attribute__((noinline))
static void samples(bool wide, int n, float time)
{
	if (wide && IW6_HasAVX2())
	{
		WaterSpectrumAVX2(ax,ay,&water,table,time,n);
		WaterPixelsAVX2(a,ax,ay,n);
	}
	else
	{
		WaterSpectrumScalar(ax,ay,&water,table,time,n);
		WaterPixelsFromAmplitudes(a,ax,ay,&water);
	}
}

int main(int argc, char **)
{
	if (!IW6_HasAVX2()) return 77;
	if (int error = check()) return error;
	if (!workers()) return 4;
	if (!uploads()) return 5;
	puts("4000 spectra, 2000 pixel arrays and 1000 worker comparisons matched");
#ifdef IW6_VERIFY_ONLY
	return 0;
#endif
	if (argc > 1) return 0;
	g_fltMin = _mm_set1_ps(0x1p-126f);
	g_negativeZero = _mm_set1_ps(-0.0f);
	unsigned checksum = 0;
	std::mt19937 rng(130);
	for (int n : {16,64,256,1024,4096})
	for (int zeros : {0,15,100})
	{
		setup(rng, n, zeros);
		double times[2][9];
		for (int trial = 0; trial < 18; ++trial)
		{
			int wide = (trial ^ (trial >> 1)) & 1;
			const int reps = 1048576 / n;
			auto t = std::clock();
			for (int j = 0; j < reps; ++j)
			{
				samples(wide,n,j * 17.37f);
				checksum += a[j%n];
			}
			times[wide][trial/2] = 1.0e9 * (std::clock()-t) / CLOCKS_PER_SEC / reps;
		}
		for (auto &r : times) std::sort(r,r+9);
		printf("%4d samples %3d%% zeros: SSE %.0f ns AVX2 %.0f ns %.2fx\n",
		       n,zeros,times[0][4],times[1][4],times[0][4]/times[1][4]);
	}
	printf("checksum %u\n",checksum);
}
