#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#include <type_traits>
#include "reference.inl"
#include "../../enhanced/universal/com_matrix.cpp"

using Matrix = float[4][4];
using Product = void (*)(const float (*)[4], const float (*)[4], float (*)[4]);
using Transpose = void (*)(const float *, float *);
static Matrix input[64], other[64], results[64];

template<typename Function>
__attribute__((noinline)) static double measure(Function fn)
{
	const auto begin = std::chrono::steady_clock::now();
	for (int i = 0; i < 262144; ++i)
	{
		int n = i & 63;
		if constexpr (std::is_same_v<Function, Product>)
			fn(input[n], other[n], results[n]);
		else
			fn(input[n][0], results[n][0]);
	}
	return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - begin).count() / 262144;
}

template<typename Function, int N>
static void benchmark(const Function (&functions)[N], const char *const (&labels)[N])
{
	double samples[N][15];
	for (int i = 0; i < 15; ++i)
		for (int j = 0; j < N; ++j)
		{
			int k = (i + j) % N;
			samples[k][i] = measure(functions[k]);
		}
	for (int k = 0; k < N; ++k)
	{
		std::sort(samples[k], samples[k] + 15);
		std::printf("%s %.3f ns\n", labels[k], samples[k][7]);
	}
}

int main()
{
	std::mt19937 rng(127);
	const bool wide = IW6_HasAVX2();
	if (wide != !!__builtin_cpu_supports("avx2")) return 2;
	for (int i = 0; i < 50000; ++i)
	{
		float data[64], ref[64], got[64];
		for (auto &x : data)
		{
			x = (int)rng() * 0x1p-25f;
			if (i % 11 == 0 || i % 13 == 0)
			{
				const unsigned special[] = {0, 0x80000000, 1, 0x80000001, 0x7f800000, 0xff800000,
				                            0x7fc00055, 0xffc00077, 0x7f800001, 0x7f7fffff, 0x00800000};
				const unsigned bits = special[rng() % (i % 11 == 0 ? 11 : 6)];
				std::memcpy(&x, &bits, 4);
			}
			if (i % 7 == 0) x = (rng() & 1) ? -0.0f : 0.0f;
		}
		const int a = i & 3, b = i % 9 ? 24 + ((i >> 2) & 3) : a;
		const int dst = i % 5 == 0 ? a : i % 5 == 1 ? b : rng() % 49;

		std::memcpy(ref, data, sizeof data);
		OriginalMatrixMultiply44((float (*)[4])(ref + a), (float (*)[4])(ref + b), (float (*)[4])(ref + dst));
		for (auto fn : {MatrixProductBaseline, MatrixMultiply44})
		{
			std::memcpy(got, data, sizeof data);
			fn((float (*)[4])(got + a), (float (*)[4])(got + b), (float (*)[4])(got + dst));
			if (std::memcmp(got, ref, sizeof got))
			{
				std::printf("product failure %d %s\n", i, fn == MatrixProductBaseline ? "baseline" : "dispatch");
				return 3;
			}
		}
		std::memcpy(ref, data, sizeof data);
		std::memcpy(got, data, sizeof data);
		OriginalMatrixTranspose44(ref + a, ref + dst);
		MatrixTranspose44(got + a, got + dst);
		if (std::memcmp(got, ref, sizeof got)) return 4;
	}
	std::puts("50000 cases per operation passed");
#ifdef IW6_VERIFY_ONLY
	return 0;
#endif
	for (auto matrices : {input, other})
		for (int i = 0; i < 64; ++i)
			for (auto &row : matrices[i])
				for (float &x : row)
					x = (int)rng() * 0x1p-28f;
	if (wide)
		benchmark<Product>({OriginalMatrixMultiply44, MatrixProductBaseline, MatrixProductAVX2, MatrixMultiply44},
		                   {"original", "baseline", "AVX2", "dispatched"});
	benchmark<Transpose>({OriginalMatrixTranspose44, MatrixTranspose44}, {"original transpose", "SSE transpose"});
}
