// Enhanced xanim/dobj_skel.cpp. Keep the layout, scalar arithmetic and
// bit walk from src/xanim/dobj_skel.cpp together. Isolation prevents
// inlining or specializing the scalar fallback at different call sites,
// which can change NaN payloads through operand reordering.
#include "xanim/xmodel.h"

struct DSkelPartBits
{
	int anim[8];
	int control[8];
	int worldCtrl[8];
	int skel[8];
};

struct DSkel
{
	DSkelPartBits partBits;  // +0x00
	int timeStamp;           // +0x80
	DObjAnimMat *mat;        // +0x88
};
static_assert(sizeof(DSkel) == 0x90, "DSkel");
static_assert(__builtin_offsetof(DSkel, mat) == 0x88, "DSkel");

// The index of the highest set bit counted from the top (bit 31 -> 0), or 32 for no bit: bone i of a 32-bone word is
// bit 31 - i.
static inline unsigned int HighBitIndex(unsigned int bits)
{
	return bits ? (unsigned int)__builtin_clz(bits) : 32u;
}

// 2 / |q|^2, the factor that turns the quaternion into a rotation matrix; a degenerate quaternion becomes identity.
// The test is in double precision, as in the Store build (CVTPS2PD, COMISD against 1e-6, JBE): a NaN length takes
// the identity branch too.
static inline void SetTransWeight(DObjAnimMat *mat)
{
	float lenSq = ((mat->quat[1] * mat->quat[1] + mat->quat[0] * mat->quat[0]) + mat->quat[2] * mat->quat[2])
	              + mat->quat[3] * mat->quat[3];
	if (!((double)lenSq > 1e-6))
	{
		mat->quat[3] = 1.0f;
		mat->transWeight = 2.0f;
	}
	else
		mat->transWeight = 2.0f / lenSq;
}

// Store 1405561D0
// Every other bone still to calculate (bones minBoneIndex .. minBoneIndex + numBones - numRootBones - 1):
// rotation parent * local (a control bone: root * local * root^-1 * parent, its local rotation being relative to the
// root's frame; a world-control bone keeps its rotation as it is), then translation: the local offset, scaled by the
// model's scale unless the bone is in noScalePartBits, plus the base translation, rotated by the parent and added to
// the parent's translation. Parents come before their children, so one pass is enough.
#if defined(__clang__)
__attribute__((noinline))
#else
__attribute__((noipa))
#endif
static void SkelSequential(const XModel *model, DSkel *skel, int minBoneIndex, int *const calcPartBits,
                          const int *const controlPartBits, const int *const worldControlPartBits)
{
	float scale = model->scale;
	DObjAnimMat *mats = skel->mat;
	int maxBoneIndex = (model->numBones - model->numRootBones) + minBoneIndex;
	int wordIndex = minBoneIndex >> 5;
	int remaining = maxBoneIndex - wordIndex * 32;
	for (; wordIndex <= (maxBoneIndex - 1) >> 5; ++wordIndex, remaining -= 32)
	{
		unsigned int bits = (unsigned int)calcPartBits[wordIndex];
		int limit = remaining < 0x21 ? remaining : 0x20;
		for (;;)
		{
			unsigned int bitIndex = HighBitIndex(bits);
			if ((int)bitIndex >= limit)
				break;
			unsigned int bit = 0x80000000u >> bitIndex;
			bits &= ~bit;
			int localIndex = wordIndex * 32 + (int)bitIndex - minBoneIndex;
			calcPartBits[wordIndex] = (int)bits;
			DObjAnimMat *mat = &mats[wordIndex * 32 + (int)bitIndex];
			const DObjAnimMat *parent = mat - model->parentList[localIndex];
			if (!((unsigned int)worldControlPartBits[wordIndex] & bit))
			{
				float x, y, z, w;
				if (!((unsigned int)controlPartBits[wordIndex] & bit))
				{
					float p0 = parent->quat[0], p1 = parent->quat[1], p2 = parent->quat[2], p3 = parent->quat[3];
					float c0 = mat->quat[0], c1 = mat->quat[1], c2 = mat->quat[2], c3 = mat->quat[3];
					x = ((p0 * c3 + c0 * p3) + c2 * p1) - c1 * p2;
					y = ((c1 * p3 - c2 * p0) + p1 * c3) + p2 * c0;
					w = ((c3 * p3 - p0 * c0) - c1 * p1) - p2 * c2;
					z = ((c1 * p0 + c2 * p3) - p1 * c0) + p2 * c3;
				}
				else
				{
					const DObjAnimMat *root = mats;
					float p0 = parent->quat[0], p1 = parent->quat[1], p2 = parent->quat[2], p3 = parent->quat[3];
					float r0 = root->quat[0], r1 = root->quat[1], r2 = root->quat[2], r3 = root->quat[3];
					// parent relative to the root: root^-1 * parent (unnormalised conjugate)
					float a0 = ((p0 * r3 - r0 * p3) - p2 * r1) + p1 * r2;
					float a1 = ((p2 * r0 + p1 * r3) - r1 * p3) - r2 * p0;
					float a2 = ((p2 * r3 - p1 * r0) + r1 * p0) - r2 * p3;
					float a3 = ((r0 * p0 + p3 * r3) + p1 * r1) + r2 * p2;
					float c0 = mat->quat[0], c1 = mat->quat[1], c2 = mat->quat[2], c3 = mat->quat[3];
					float b0 = ((c0 * a3 + a0 * c3) + c1 * a2) - c2 * a1;
					float b1 = ((c3 * a1 - c0 * a2) + c1 * a3) + a0 * c2;
					float b2 = ((c3 * a2 + c0 * a1) - a0 * c1) + c2 * a3;
					float b3 = ((c3 * a3 - a0 * c0) - c1 * a1) - c2 * a2;
					mat->quat[0] = b0;
					mat->quat[1] = b1;
					mat->quat[2] = b2;
					mat->quat[3] = b3;
					r0 = root->quat[0];
					r3 = root->quat[3];
					r2 = root->quat[2];
					r1 = root->quat[1];
					x = ((b0 * r3 + r0 * b3) + r1 * b2) - b1 * r2;
					y = ((b1 * r3 - r0 * b2) + r1 * b3) + b0 * r2;
					w = ((r3 * b3 - b0 * r0) - b1 * r1) - r2 * b2;
					z = ((b1 * r0 + r3 * b2) - b0 * r1) + r2 * b3;
				}
				mat->quat[0] = x;
				mat->quat[3] = w;
				mat->quat[2] = z;
				mat->quat[1] = y;
			}
			SetTransWeight(mat);
			const float *base = &model->trans[localIndex * 3];
			float k = ((unsigned int)model->noScalePartBits[wordIndex] & bit) ? 1.0f : scale;
			float tx = k * mat->trans[0] + base[0];
			float tz = k * mat->trans[2] + base[2];
			float ty = k * mat->trans[1] + base[1];
			float p0 = parent->quat[0], p1 = parent->quat[1], p2 = parent->quat[2], p3 = parent->quat[3];
			float ptw = parent->transWeight;
			float a = p1 * ptw;
			float b = p0 * ptw;
			float d = p3 * (p2 * ptw);
			float e = b * p0;
			float g = (p2 * ptw) * p2;
			mat->trans[0] = (((1.0f - (g + a * p1)) * tx + (p1 * b - d) * ty) + (p3 * a + p2 * b) * tz) + parent->trans[0];
			mat->trans[1] = (((1.0f - (g + e)) * ty + (d + p1 * b) * tx) + (p2 * a - p3 * b) * tz) + parent->trans[1];
			mat->trans[2] = (((p2 * b - p3 * a) * tx + (p2 * a + p3 * b) * ty) + (1.0f - (a * p1 + e)) * tz)
			                + parent->trans[2];
		}
	}
}

// Store 1405561D0. One independent bone per lane. Low halves hold
// bones 0..3 and high halves 4..7. Inputs need no 16-byte alignment.
#include <immintrin.h>
#include "simd/cpu.h"

#define SKEL_AVX2 __attribute__((target("avx2")))
struct SkelColumns { __m256 x, y, z, w; };

static SKEL_AVX2 __attribute__((always_inline)) inline SkelColumns SkelTranspose(__m256 a, __m256 b, __m256 c, __m256 d)
{
	const __m256 u = _mm256_unpacklo_ps(a,b), v = _mm256_unpackhi_ps(a,b);
	const __m256 s = _mm256_unpacklo_ps(c,d), t = _mm256_unpackhi_ps(c,d);
	return {_mm256_shuffle_ps(u,s,0x44), _mm256_shuffle_ps(u,s,0xee),
	        _mm256_shuffle_ps(v,t,0x44), _mm256_shuffle_ps(v,t,0xee)};
}

static SKEL_AVX2 __attribute__((always_inline)) inline __m256 SkelLoad(const float *a, const float *b)
{
	return _mm256_insertf128_ps(_mm256_castps128_ps256(_mm_loadu_ps(a)),_mm_loadu_ps(b),1);
}

static SKEL_AVX2 __attribute__((always_inline)) inline SkelColumns SkelRead(const DObjAnimMat *const *bones, bool translation)
{
	__m256 v[4];
#pragma GCC unroll 8
	for (int i = 0; i < 4; ++i)
		v[i] = translation ? SkelLoad(bones[i]->trans,bones[i+4]->trans) : SkelLoad(bones[i]->quat,bones[i+4]->quat);
	return SkelTranspose(v[0],v[1],v[2],v[3]);
}

static SKEL_AVX2 __attribute__((always_inline)) inline void SkelWrite(DObjAnimMat *m, bool translation, SkelColumns q)
{
	const SkelColumns a = SkelTranspose(q.x,q.y,q.z,q.w);
	const __m256 v[] = {a.x,a.y,a.z,a.w};
#pragma GCC unroll 8
	for (int i = 0; i < 4; ++i)
	{
		_mm_storeu_ps(translation ? m[i].trans : m[i].quat,_mm256_castps256_ps128(v[i]));
		_mm_storeu_ps(translation ? m[i+4].trans : m[i+4].quat,_mm256_extractf128_ps(v[i],1));
	}
}

static SKEL_AVX2 bool SkelEight(DObjAnimMat *m, const unsigned char *offsets, const float *base, float scale)
{
	const DObjAnimMat *local[8], *parents[8];
#pragma GCC unroll 8
	for (int i = 0; i < 8; ++i)
	{
		local[i] = m+i;
		parents[i] = m+i-offsets[i];
	}
	const SkelColumns p = SkelRead(parents,false), c = SkelRead(local,false);
	const __m256 x = ((p.x*c.w + c.x*p.w) + c.z*p.y) - c.y*p.z;
	const __m256 y = ((c.y*p.w - c.z*p.x) + p.y*c.w) + p.z*c.x;
	const __m256 w = ((c.w*p.w - p.x*c.x) - c.y*p.y) - p.z*c.z;
	const __m256 z = ((c.y*p.x + c.z*p.w) - p.y*c.x) + p.z*c.w;
	const __m256 len = ((y*y + x*x) + z*z) + w*w;
	// The largest float <= the faithful double threshold is 1e-6f.
	static_assert((double)1e-6f <= 1e-6, "float rounding");
	const __m256 one = _mm256_set1_ps(1);
	const __m256 valid = _mm256_cmp_ps(len,_mm256_set1_ps(1e-6f),_CMP_GT_OQ);
	const __m256 weight = _mm256_set1_ps(2) / _mm256_blendv_ps(one,len,valid);
	const SkelColumns pt = SkelRead(parents,true), t = SkelRead(local,true);
	// Read exactly 24 base floats. Back up one float on the last pair.
	const SkelColumns b = SkelTranspose(SkelLoad(base,base+12),SkelLoad(base+3,base+15),
	                                  SkelLoad(base+6,base+18),_mm256_permute_ps(SkelLoad(base+8,base+20),0xf9));
	const __m256 k = _mm256_set1_ps(scale);
	const __m256 tx = k*t.x + b.x, ty = k*t.y + b.y, tz = k*t.z + b.z;
	const __m256 sx = p.x*pt.w, sy = p.y*pt.w, sz = p.z*pt.w;
	const __m256 xx = sx*p.x, yy = sy*p.y, zz = sz*p.z, zw = p.w*sz;
	const __m256 rx = (((one-(zz+yy))*tx + (p.y*sx-zw)*ty) + (p.w*sy+p.z*sx)*tz) + pt.x;
	const __m256 ry = (((one-(zz+xx))*ty + (zw+p.y*sx)*tx) + (p.z*sy-p.w*sx)*tz) + pt.y;
	const __m256 rz = (((p.z*sx-p.w*sy)*tx + (p.z*sy+p.w*sx)*ty) + (one-(yy+xx))*tz) + pt.z;
	// Preserve scalar NaN payloads. All quaternion components feed len.
	if (_mm256_movemask_ps(_mm256_or_ps(_mm256_cmp_ps(len,rx,_CMP_UNORD_Q),_mm256_cmp_ps(ry,rz,_CMP_UNORD_Q))))
		return false;
	SkelWrite(m,false,{x,y,z,_mm256_blendv_ps(one,w,valid)});
	SkelWrite(m,true,{rx,ry,rz,weight});
	return true;
}
#undef SKEL_AVX2

// Store 1405561D0. Flush pending scalar work before reading a batch's
// parents. A later batch can in turn use any of the results just stored.
__attribute__((noinline)) static void SkelWalk(const XModel *model, DSkel *skel, int first, int *calc,
                                              const int *control, const int *world)
{
	const int count = model->numBones - model->numRootBones;
	const int end = first + count;
	int pending[8] = {};
	int from = first >> 5;
	bool any = false;
	for (int w = from; w <= (end-1)/32; ++w)
	{
		const int left = end-32*w;
		unsigned ready = calc[w] & ~(control[w] | world[w] | model->noScalePartBits[w]);
		const unsigned valid = left < 32 ? 0xffffffffu << (32-left) : 0xffffffffu;
		ready &= valid;
		if (w == first/32) ready &= 0xffffffffu >> (first%32);
		// Keep only starts of eight consecutive ordinary active bones.
		ready &= ready << 1;
		ready &= ready << 2;
		ready &= ready << 4;
		while (ready)
		{
			const unsigned i = HighBitIndex(ready);
			const int index = 32*w+i;
			const int local = index-first;
			const unsigned char *offsets = model->parentList + local;
			// Lane j's parent distance must exceed j. When the last
			// child fails, every start through its parent fails too.
			if (offsets[7] < 8)
			{
				ready &= 0x7fffffffu >> (i+7-offsets[7]);
				continue;
			}
			ready &= ~(0x80000000u >> i);
			const __m128i required = _mm_set_epi32(0,0,0x08070605,0x04030201);
			const __m128i delta = _mm_subs_epu8(required,_mm_loadl_epi64((const __m128i *)offsets));
			if (_mm_cvtsi128_si64(delta)) continue;

			pending[w] = calc[w] & ~(0xffffffffu >> i);
			if (any || pending[w])
			{
				SkelSequential(model,skel,first,pending,control,world);
				while (from < w) calc[from++] = 0;
				calc[w] &= 0xffffffffu >> i;
				any = false;
			}
			if (SkelEight(skel->mat+index,offsets,model->trans+local*3,model->scale))
			{
				const unsigned mask = 0xff000000u >> i;
				calc[w] &= ~mask;
				ready &= ~mask;
			}
		}
		pending[w] = calc[w];
		any |= (pending[w] & valid) != 0;
	}
	if (any) SkelSequential(model,skel,first,calc,control,world);
}

void CalcSkelNonRootBones(const XModel *model, DSkel *skel, int first, int *const calc,
                          const int *const control, const int *const world)
{
	// Scanning masks rarely pays on short chains.
	const int count = model->numBones - model->numRootBones;
	if (count < 16 || !IW6_HasAVX2())
		return SkelSequential(model,skel,first,calc,control,world);
	SkelWalk(model,skel,first,calc,control,world);
}
