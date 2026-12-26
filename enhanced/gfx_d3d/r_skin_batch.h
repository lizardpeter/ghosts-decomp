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

// P0134. Keep all eight quaternion-to-matrix transforms in component order
// through normalization. The fourth translation component is transWeight.
struct SkinVec3 { __m256 x, y, z; };
struct SkinAxes8 { SkinVec3 a, b, c; };

template<bool inverse>
static BATCH SkinAxes8 SkinLoadAxes(const DObjAnimMat *m, SkinVec4 &t)
{
	const SkinVec4 q = SkinTranspose(SkinLoadPair(m[0].quat,m[4].quat), SkinLoadPair(m[1].quat,m[5].quat),
	                                SkinLoadPair(m[2].quat,m[6].quat), SkinLoadPair(m[3].quat,m[7].quat));
	t = SkinTranspose(SkinLoadPair(m[0].trans,m[4].trans), SkinLoadPair(m[1].trans,m[5].trans),
	                  SkinLoadPair(m[2].trans,m[6].trans), SkinLoadPair(m[3].trans,m[7].trans));
	const __m256 sx = q.x*t.w, sy = q.y*t.w, sz = q.z*t.w;
	const __m256 xx = sx*q.x, yy = sy*q.y, zz = sz*q.z;
	const __m256 xy = sx*q.y, yz = sy*q.z, xz = sx*q.z;
	const __m256 xw = sx*q.w, yw = sy*q.w, zw = sz*q.w;
	const __m256 one = _mm256_set1_ps(1.0f);
	const SkinAxes8 r = {{one-(zz+yy), xy+zw, xz-yw},
	                     {xy-zw, one-(zz+xx), yz+xw},
	                     {xz+yw, yz-xw, one-(yy+xx)}};
	if (inverse)
		return {{r.a.x,r.b.x,r.c.x}, {r.a.y,r.b.y,r.c.y}, {r.a.z,r.b.z,r.c.z}};
	return r;
}

static BATCH SkinVec3 SkinRow8(SkinVec3 v, const SkinAxes8 &r)
{
	return {(v.x*r.a.x + v.y*r.b.x) + v.z*r.c.x,
	        (v.x*r.a.y + v.y*r.b.y) + v.z*r.c.y,
	        (v.x*r.a.z + v.y*r.b.z) + v.z*r.c.z};
}

static BATCH void SkinWriteRow8(DObjSkelMat *m, int row, SkinVec3 v)
{
	const SkinVec4 t = SkinTranspose(v.x,v.y,v.z,_mm256_set1_ps(row == 3 ? 1.0f : 0.0f));
	const __m256 bones[] = {t.x,t.y,t.z,t.w};
	for (int i = 0; i < 4; ++i)
	{
		_mm_storeu_ps(row == 3 ? m[i].origin : m[i].axis[row], _mm256_castps256_ps128(bones[i]));
		_mm_storeu_ps(row == 3 ? m[i+4].origin : m[i+4].axis[row], _mm256_extractf128_ps(bones[i],1));
	}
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

static BATCH SkinVec4 SkinRotation(SkinVec3 a, SkinVec3 b, SkinVec3 c)
{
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

static __attribute__((target("avx2"))) bool SkinEight(const DObjAnimMat *base, const DObjAnimMat *pose,
                                                     DObjSkelMat *m, DObjSkelDQ *dq)
{
	if (!SkinInRange<8>(base,pose)) return false;
	SkinVec4 bt, pt;
	const SkinAxes8 inv = SkinLoadAxes<true>(base,bt);
	const SkinVec3 offset = SkinRow8({bt.x,bt.y,bt.z},inv);
	const SkinAxes8 axis = SkinLoadAxes<false>(pose,pt);
	const SkinVec3 a = SkinRow8(inv.a,axis), b = SkinRow8(inv.b,axis), c = SkinRow8(inv.c,axis);
	const SkinVec3 origin = SkinRow8({-offset.x,-offset.y,-offset.z},axis);
	const SkinVec3 t = {origin.x+pt.x, origin.y+pt.y, origin.z+pt.z};
	if (m)
	{
		SkinWriteRow8(m,0,a);
		SkinWriteRow8(m,1,b);
		SkinWriteRow8(m,2,c);
		SkinWriteRow8(m,3,t);
	}
	const SkinVec4 r = SkinRotation(a,b,c);
	const __m256 half = _mm256_set1_ps(0.5f);
	SkinStoreDQ(dq,0,r);
	SkinStoreDQ(dq,1,{((t.x*r.w + t.y*r.z) + t.z*(-r.y))*half,
	                  ((t.x*(-r.z) + t.y*r.w) + t.z*r.x)*half,
	                  ((t.x*r.y + t.y*(-r.x)) + t.z*r.w)*half,
	                  ((t.x*r.x + t.y*r.y) + t.z*r.z)*(-half)});
	return true;
}
#undef BATCH
