// P0124. Eight independent bones, one per lane. The two halves hold
// bones 0..3 and 4..7 respectively. No intermediate matrix reads from GPU memory.
#pragma once
#include "r_skin_pair.h"

#define BATCH __attribute__((target("avx2"))) inline

struct SkinVec4
{
	__m256 x, y, z, w;
};

static BATCH SkinVec4 SkinTranspose(__m256 a, __m256 b, __m256 c, __m256 d)
{
	const __m256 lo = _mm256_unpacklo_ps(a,b), hi = _mm256_unpackhi_ps(a,b);
	const __m256 lo2 = _mm256_unpacklo_ps(c,d), hi2 = _mm256_unpackhi_ps(c,d);
	return {_mm256_shuffle_ps(lo,lo2,0x44), _mm256_shuffle_ps(lo,lo2,0xee),
	        _mm256_shuffle_ps(hi,hi2,0x44), _mm256_shuffle_ps(hi,hi2,0xee)};
}

static BATCH SkinVec4 SkinLoadRow(const DObjSkelMat *m, int row)
{
	return SkinTranspose(SkinLoadPair(m[0].axis[row],m[4].axis[row]), SkinLoadPair(m[1].axis[row],m[5].axis[row]),
	                     SkinLoadPair(m[2].axis[row],m[6].axis[row]), SkinLoadPair(m[3].axis[row],m[7].axis[row]));
}

static BATCH __m256 SkinLengthSq(SkinVec4 q)
{
	return ((q.x*q.x + q.y*q.y) + q.z*q.z) + q.w*q.w;
}

// Axis4ToQuat tests candidates in order. Keep the first passing candidate
// in each lane, even when other rotations in this batch need a later one.
static BATCH void SkinSelect(SkinVec4 &q, __m256 &len, __m256 take, SkinVec4 alt)
{
	q.x = _mm256_blendv_ps(q.x,alt.x,take);
	q.y = _mm256_blendv_ps(q.y,alt.y,take);
	q.z = _mm256_blendv_ps(q.z,alt.z,take);
	q.w = _mm256_blendv_ps(q.w,alt.w,take);
	len = _mm256_blendv_ps(len,SkinLengthSq(alt),take);
}

static BATCH SkinVec4 SkinRotation(const DObjSkelMat *m)
{
	const SkinVec4 a = SkinLoadRow(m,0), b = SkinLoadRow(m,1), c = SkinLoadRow(m,2);
	const __m256 one = _mm256_set1_ps(1.0f);
	const SkinVec4 first = {b.z-c.y, c.x-a.z, a.y-b.x, ((a.x+b.y)+c.z)+one};
	SkinVec4 q = first;
	__m256 len = SkinLengthSq(q);
	__m256 need = _mm256_cmp_ps(len,one,_CMP_NGE_UQ);
	if (_mm256_movemask_ps(need))
	{
		const __m256 xz = a.z+c.x, yz = c.y+b.z, xy = b.x+a.y;
		SkinSelect(q,len,need,{xz,yz,((c.z-b.y)-a.x)+one,first.z});
		need = _mm256_cmp_ps(len,one,_CMP_NGE_UQ);
		if (_mm256_movemask_ps(need))
		{
			SkinSelect(q,len,need,{((a.x-b.y)-c.z)+one,xy,xz,first.x});
			need = _mm256_cmp_ps(len,one,_CMP_NGE_UQ);
			if (_mm256_movemask_ps(need))
				SkinSelect(q,len,need,{xy,((b.y-a.x)-c.z)+one,yz,first.y});
		}
	}
	const __m256 inv = _mm256_div_ps(one,_mm256_sqrt_ps(len));
	return {inv*q.x,inv*q.y,inv*q.z,inv*q.w};
}

static BATCH void SkinStoreDQ(DObjSkelDQ *dq, int row, SkinVec4 v)
{
	const SkinVec4 t = SkinTranspose(v.x,v.y,v.z,v.w);
	const __m256 bones[] = {t.x,t.y,t.z,t.w};
	for (int i = 0; i < 4; ++i)
	{
		_mm_storeu_ps(dq[i].dq[row],_mm256_castps256_ps128(bones[i]));
		_mm_storeu_ps(dq[i+4].dq[row],_mm256_extractf128_ps(bones[i],1));
	}
}

static __attribute__((target("avx2"))) void SkinEight(const DObjAnimMat *base, const DObjAnimMat *pose,
                                                     DObjSkelMat *m, DObjSkelDQ *dq)
{
	for (int i = 0; i < 8; i += 2)
		SkinPair(base+i, pose+i, m+i);
	const SkinVec4 r = SkinRotation(m);
	const SkinVec4 t = SkinTranspose(SkinLoadPair(m[0].origin,m[4].origin),SkinLoadPair(m[1].origin,m[5].origin),
	                                 SkinLoadPair(m[2].origin,m[6].origin),SkinLoadPair(m[3].origin,m[7].origin));
	const __m256 half = _mm256_set1_ps(0.5f);
	SkinStoreDQ(dq,0,r);
	SkinStoreDQ(dq,1,{((t.x*r.w + t.y*r.z) + t.z*(-r.y))*half,
	                  ((t.x*(-r.z) + t.y*r.w) + t.z*r.x)*half,
	                  ((t.x*r.y + t.y*(-r.x)) + t.z*r.w)*half,
	                  ((t.x*r.x + t.y*r.y) + t.z*r.z)*(-half)});
}
#undef BATCH
