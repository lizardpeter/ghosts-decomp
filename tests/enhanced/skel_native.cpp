#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include "xanim/xmodel.h"
#include "enhanced/xanim/dobj_skel.cpp"

void Original(const XModel *, DSkel *, int, int *const, const int *const, const int *const);
struct Pose
{
	DObjAnimMat bones[256];
	int calc[8];
};
static XModel model;
static int control[8], world[8];
static int first;
static unsigned char offsets[256];
static float base[256*3];
static Pose input;

#ifndef IW6_VERIFY_ONLY
static void prepare(int n, int layout)
{
	model = {};
	model.numBones = n + 1;
	model.numRootBones = 1;
	model.parentList = offsets;
	model.trans = base;
	model.scale = 1.25f;
	first = 1;
	std::mt19937 rng(888);
	for (auto &bone : input.bones)
	{
		float len = 0;
		for (auto &x : bone.quat) { x = int(rng()) * 0x1p-31f; len += x*x; }
		for (auto &x : bone.quat) x /= std::sqrt(len);
		for (auto &x : bone.trans) x = int(rng()) * 0x1p-29f;
		bone.transWeight = 2;
	}
	for (auto &x : base) x = int(rng()) * 0x1p-30f;
	for (int i = 0; i < n; ++i)
	{
		switch (layout)
		{
		case 1: offsets[i] = i/2+1; break;
		case 2: offsets[i] = 1; break;
		case 3:
		case 8: offsets[i] = i%4+1; break;
		case 6: offsets[i] = i%8+1; break;
		case 7: offsets[i] = i%32 < 16 ? i%4+1 : i%16+1; break;
		default: offsets[i] = i+1;
		}
	}
	for (int i = 0; i < 8; ++i)
	{
		control[i] = (layout == 5 || layout == 8) ? 0x02004000 : 0;
		world[i] = (layout == 5 || layout == 8) ? 0x00400001 : 0;
		input.calc[i] = layout == 4 ? 0x55555555 : -1;
	}
	input.calc[0] &= 0x7fffffff;
}

__attribute__((noinline)) static double measure(decltype(Original) *fn)
{
	Pose p;
	DSkel skel = {};
	skel.mat = p.bones;
	using clock = std::chrono::steady_clock;
	int count = 500000/model.numBones;
	auto start = clock::now();
	for (int j = 0; j < count; ++j)
	{
		std::memcpy(p.bones,input.bones,model.numBones*sizeof(DObjAnimMat));
		std::memcpy(p.calc,input.calc,sizeof p.calc);
		fn(&model,&skel,first,p.calc,control,world);
	}
	return std::chrono::duration<double,std::nano>(clock::now()-start).count()/count;
}
#endif

// Exercise each byte of the overlapping first and last 16-byte windows.
static bool verifyWidths()
{
	for (int n = 16; n <= 255; ++n)
	{
		unsigned char *p = offsets+256-n;
		std::memset(p,1,n);
		for (int j = 0; j < n; ++j)
		{
			for (int distance : {3,4,7,8,128,255})
			{
				p[j] = distance;
				if (SkelWidth(p,n) != (distance >= 8 ? 8 : distance >= 4 ? 4 : 1)) return false;
			}
			p[j] = 1;
		}
	}
	return true;
}

static bool verify()
{
	std::mt19937 rng(5561);
	const bool wide = IW6_HasAVX2();
	if (wide != !!__builtin_cpu_supports("avx2")) return false;
	for (int i = 0; i < 8000; ++i)
	{
		first = rng()%248;
		int n = rng() % (257-first);
		if (i < 256) { first = i%32+1; n = 256-first; }
		if (n > 255) n = 255;
		const int roots = rng()%(1+std::min(first,255-n));
		model = {};
		model.numRootBones = roots;
		model.numBones = roots+n;
		model.scale = int(rng()) * 0x1p-30f;
		// End exactly at both array bounds, including the final 3-float translation.
		model.parentList = offsets+256-n;
		model.trans = base+3*(256-n);
		for (int j = 0; j < n; ++j)
		{
			int distance = i%4 == 0 ? j+1 : i%4 == 1 ? j/2+1 : i%4 == 2 ? rng()%(j+2) : 1;
			if (i%8 == 7) distance = j%4+1;
			model.parentList[j] = std::min(first+j,distance);
			for (int k = 0; k < 3; ++k)
				model.trans[3*j+k] = int(rng()) * 0x1p-25f;
		}
		for (int j=0; j<8; ++j)
		{
			input.calc[j] = i%23 == 0 ? 0 : i%7 == 0 ? rng() : -1;
			control[j] = i%5 ? 0 : rng() & rng();
			world[j] = i%11 ? 0 : rng() & rng();
			model.noScalePartBits[j] = i%13 ? 0 : rng();
		}
		input.calc[first/32] &= 0xffffffffu >> (first%32);
		for (auto &bone : input.bones)
		{
			for (auto &x : bone.quat) x = int(rng()) * 0x1p-31f;
			for (auto &x : bone.trans) x = int(rng()) * 0x1p-27f;
			bone.transWeight = 2;
			if (i%9 == 0)
			{
				const float q[] = {0, 0.001f, std::nextafter(0.001f,0.0f)};
				bone = {{q[rng()%3],-0.0f,0,0},{1,-0.0f,3},2};
				// Exactly 1e-6f after rounding, still below the double threshold.
				if (rng()&1) bone = {{0.0006f,0.0008f,0,0},{0,1,2},2};
			}
			if (i%17 == 0)
			{
				const unsigned special[] = {0x80000000,1,0x80000001,0x7fc00123,0xffc00321,0x7f800000,
				                            0x7f7fffff,0x7f800001,0xff800000};
				std::memcpy(&bone.quat[rng()%4],&special[rng()%9],4);
			}
		}
		if (i%9 == 0 && first)
			input.bones[first-1] = {{0,0,0,1},{0,0,0},2};
		Pose ref = input, got;
		DSkel skel = {};
		skel.mat = ref.bones;
		Original(&model,&skel,first,ref.calc,control,world);
		for (int path = 0; path <= (int)wide; ++path)
		{
			iw6Avx2State = path ? 1 : -1;
			got = input;
			skel.mat = got.bones;
			CalcSkelNonRootBones(&model,&skel,first,got.calc,control,world);
			if (std::memcmp(&ref,&got,sizeof got))
			{
				int pos = 0;
				while (((unsigned char *)&ref)[pos] == ((unsigned char *)&got)[pos]) ++pos;
				std::printf("mismatch case %d first %d count %d path %d position %d\n",i,first,n,path,pos);
				return false;
			}
		}
	}
	std::printf("8000 skeletons passed (baseline%s)\n", wide ? " and AVX2" : "");
	return true;
}
void RootOriginal(const XModel *, DSkel *, int, int *const);

static bool verifyRoots()
{
	std::mt19937 rng(556990);
	const bool wide = IW6_HasAVX2();
	model = {};
	DSkel skel = {};
	for (int k = 0; k < 12000; ++k)
	{
		const int start = k % 256;
		const int limit = std::min(255, 256 - start);
		const int count = k < 2560 ? std::min(limit, k/256) : k < 3072 ? limit : rng() % (limit+1);
		model.numBones = model.numRootBones = count;
		for (int &word : input.calc)
			word = k%5 == 0 ? 0 : k%5 == 1 ? 0x55555555 : k%5 == 2 ? (int)rng() : -1;
		// Store processes the whole prefix of the first word. Exercise both
		// an already cleared prefix and one containing selected bits.
		if (k%3) input.calc[start/32] &= ~0u >> (start & 31);
		for (auto &m : input.bones)
		{
			for (float &x : m.quat) x = int(rng()) * 0x1p-31f;
			for (float &x : m.trans) x = int(rng()) * 0x1p-26f;
			m.transWeight = -1;
			if (k%4 == 0)
			{
				const float q[] = {0, -0.0f, 0.001f, std::nextafter(0.001f,0.0f)};
				m.quat[0] = q[rng()%4];
				m.quat[1] = m.quat[2] = m.quat[3] = 0;
				if (rng()&1) { m.quat[0] = 0.0006f; m.quat[1] = 0.0008f; }
			}
			if (k%7 == 0)
			{
				const unsigned values[] = {1,0x80000001,0x7fc00123,0xffc00321,0x7f800000,
				                           0x7f7fffff,0x7f800001,0xff800000};
				std::memcpy(&m.quat[rng()%4], &values[rng()%8], 4);
			}
		}
		Pose ref = input;
		skel.mat = ref.bones;
		RootOriginal(&model, &skel, start, ref.calc);
		for (int path = 0; path <= (int)wide; ++path)
		{
			iw6Avx2State = path ? 1 : -1;
			Pose got = input;
			skel.mat = got.bones;
			CalcSkelRootBonesNoParentOrDuplicate(&model, &skel, start, got.calc);
			if (std::memcmp(&ref, &got, sizeof got))
			{
				std::printf("root mismatch case %d first %d count %d path %d\n",k,start,count,path);
				return false;
			}
		}
	}
	std::printf("12000 root walks passed (baseline%s)\n", wide ? " and AVX2" : "");
	return true;
}

#ifndef IW6_VERIFY_ONLY
static void benchmarkRoots()
{
	prepare(128,0);
	DSkel skel = {};
	Pose p[2];
	for (unsigned mask : {~0u,0x55555555u,0u})
	for (int n : {1,2,4,8,16,32,128})
	{
		model.numBones = model.numRootBones = n;
		double ns[2][15];
		for (int k = 0; k < 30; ++k)
		{
			const int index = (k^(k>>1))&1;
			auto fn = index ? CalcSkelRootBonesNoParentOrDuplicate : RootOriginal;
			Pose &out = p[index];
			out = input;
			skel.mat = out.bones;
			const int repeats = 200000/(n+1);
			using clock = std::chrono::steady_clock;
			auto start = clock::now();
			for (int i = 0; i < repeats; ++i)
			{
				for (int &b : out.calc) b = mask;
				out.calc[0] &= ~0u >> (i&15);
				fn(&model, &skel, i&15, out.calc);
			}
			ns[index][k/2] = std::chrono::duration<double,std::nano>(clock::now()-start).count()/repeats;
		}
		for (auto &row : ns) std::sort(row,row+15);
		std::printf("roots %08x %3d %8.2f %8.2f %7.2fx\n",mask,n,ns[0][7],ns[1][7],ns[0][7]/ns[1][7]);
	}
}
#endif

int main()
{
	if (!verifyRoots()) return 1;
	if (!verifyWidths() || !verify()) return 1;
#ifndef IW6_VERIFY_ONLY
	benchmarkRoots();
	int layout = 0;
	std::puts("layout   bones   faithful ns   enhanced ns  speedup");
	for (const char *label : {"siblings","tree","chain","fours","sparse","control","eights","mixed","fourctrl"})
	{
		for (int n : {8,32,128})
		{
			prepare(n,layout);
			double samples[2][9];
			for (int i=0; i<9; ++i)
				for (int j=0; j<2; ++j)
				{
					int k = (i+j)%2;
					samples[k][i] = measure(k ? CalcSkelNonRootBones : Original);
				}
			for (auto &t : samples) std::sort(t,t+9);
			std::printf("%-9s %3d %12.1f %12.1f %7.2fx\n",label,n,samples[0][4],samples[1][4],samples[0][4]/samples[1][4]);
			std::fflush(stdout);
		}
		++layout;
	}
#endif
}
