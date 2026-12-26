#pragma once
#include "r_skin_batch.h"

#define SHUFFLE(v, x, y, z, w) _mm_shuffle_ps(v, v, _MM_SHUFFLE(w, z, y, x))

// The nine numbers both rotation matrices of a quaternion (it and its inverse) are made of
struct QuatTerms
{
	__m128 diagonal;  // 1 - (zz + yy), 1 - (zz + xx), 1 - (yy + xx)
	__m128 sum;       // xy + zw, yz + xw, xz + yw
	__m128 diff;      // xy - zw, yz - xw, xz - yw
};

static __forceinline QuatTerms R_QuatTerms(const DObjAnimMat *mat)
{
	const __m128 q = _mm_loadu_ps(mat->quat);
	const __m128 scaled = _mm_mul_ps(q, _mm_load1_ps(&mat->transWeight));
	const __m128 squares = _mm_mul_ps(scaled, q);
	const __m128 products = _mm_mul_ps(SHUFFLE(scaled, 0, 1, 0, 3), SHUFFLE(q, 1, 2, 2, 3));
	const __m128 turns = _mm_mul_ps(SHUFFLE(scaled, 2, 0, 1, 3), SHUFFLE(q, 3, 3, 3, 3));
	QuatTerms terms;

	terms.diagonal = _mm_sub_ps(_mm_set1_ps(1.0f), _mm_add_ps(SHUFFLE(squares, 2, 2, 1, 3), SHUFFLE(squares, 1, 0, 0, 3)));
	terms.sum = _mm_add_ps(products, turns);
	terms.diff = _mm_sub_ps(products, turns);
	return terms;
}

// Three rows of (diagonal, a, b), each number in its column, the fourth 0:
//   diagonal[0] a[0]        b[2]
//   b[0]        diagonal[1] a[1]
//   a[2]        b[1]        diagonal[2]
static __forceinline void R_RotationRows(__m128 diagonal, __m128 a, __m128 b, __m128 *rows)
{
	const __m128 xyz = _mm_castsi128_ps(_mm_setr_epi32(-1, -1, -1, 0));
	const __m128 x = _mm_castsi128_ps(_mm_setr_epi32(-1, 0, 0, 0));
	const __m128 y = _mm_castsi128_ps(_mm_setr_epi32(0, -1, 0, 0));
	const __m128 z = _mm_castsi128_ps(_mm_setr_epi32(0, 0, -1, 0));

	diagonal = _mm_and_ps(diagonal, xyz);
	rows[0] = _mm_or_ps(_mm_and_ps(diagonal, x), _mm_or_ps(_mm_and_ps(SHUFFLE(a, 3, 0, 3, 3), y), _mm_and_ps(b, z)));
	rows[1] = _mm_or_ps(_mm_and_ps(diagonal, y), _mm_or_ps(_mm_and_ps(b, x), _mm_and_ps(SHUFFLE(a, 3, 3, 1, 3), z)));
	rows[2] = _mm_or_ps(_mm_and_ps(diagonal, z), _mm_or_ps(_mm_and_ps(SHUFFLE(a, 2, 3, 3, 3), x), _mm_and_ps(b, y)));
}

static __forceinline __m128 R_TransformRow(__m128 row, const __m128 *axis)
{
	return _mm_add_ps(_mm_add_ps(_mm_mul_ps(SHUFFLE(row, 0, 0, 0, 0), axis[0]), _mm_mul_ps(SHUFFLE(row, 1, 1, 1, 1), axis[1])),
	                  _mm_mul_ps(SHUFFLE(row, 2, 2, 2, 2), axis[2]));
}

// One bone: the inverse of the base pose, then the pose, as a matrix and as a dual quaternion. outDQ is only written:
// for the GPU it may be memory that is slow to read.
static __forceinline void SkinFinish(DObjSkelMat *outMat, DObjSkelDQ *outDQ)
{
	float quat[4];
	__m128 q, real;
	const __m128 t = _mm_loadu_ps(outMat->origin);
	Axis4ToQuat(outMat->axis, quat);
	// half of: t.x * (w, -z, y, x) + t.y * (z, w, -x, y) + t.z * (-y, x, w, z), the last one negative
	real = _mm_loadu_ps(quat);
	_mm_storeu_ps(outDQ->dq[0], real);
	q = _mm_mul_ps(SHUFFLE(t, 0, 0, 0, 0), _mm_xor_ps(SHUFFLE(real, 3, 2, 1, 0), _mm_setr_ps(0.0f, -0.0f, 0.0f, 0.0f)));
	q = _mm_add_ps(q, _mm_mul_ps(SHUFFLE(t, 1, 1, 1, 1), _mm_xor_ps(SHUFFLE(real, 2, 3, 0, 1), _mm_setr_ps(0.0f, 0.0f, -0.0f, 0.0f))));
	q = _mm_add_ps(q, _mm_mul_ps(SHUFFLE(t, 2, 2, 2, 2), _mm_xor_ps(SHUFFLE(real, 1, 0, 3, 2), _mm_setr_ps(-0.0f, 0.0f, 0.0f, 0.0f))));
	_mm_storeu_ps(outDQ->dq[1], _mm_mul_ps(q, _mm_setr_ps(0.5f, 0.5f, 0.5f, -0.5f)));
}

static __attribute__((noinline)) void R_SkinBone(const DObjAnimMat *base, const DObjAnimMat *pose, DObjSkelMat *outMat, DObjSkelDQ *outDQ)
{
	const __m128 xyz = _mm_castsi128_ps(_mm_setr_epi32(-1, -1, -1, 0));
	const __m128 one = _mm_setr_ps(0.0f, 0.0f, 0.0f, 1.0f);
	const __m128 signBits = _mm_set1_ps(-0.0f);
	__m128 inverse[3], axis[3], origin, t;
	QuatTerms terms;

	terms = R_QuatTerms(base);
	R_RotationRows(terms.diagonal, terms.diff, terms.sum, inverse);
	origin = _mm_xor_ps(R_TransformRow(_mm_loadu_ps(base->trans), inverse), signBits);

	terms = R_QuatTerms(pose);
	R_RotationRows(terms.diagonal, terms.sum, terms.diff, axis);
	_mm_storeu_ps(outMat->axis[0], R_TransformRow(inverse[0], axis));
	_mm_storeu_ps(outMat->axis[1], R_TransformRow(inverse[1], axis));
	_mm_storeu_ps(outMat->axis[2], R_TransformRow(inverse[2], axis));
	for (int row = 0; row < 3; ++row)
		outMat->axis[row][3] = 0.0f;
	t = _mm_add_ps(R_TransformRow(origin, axis), _mm_loadu_ps(pose->trans));
	t = _mm_or_ps(_mm_and_ps(t, xyz), one);
	_mm_storeu_ps(outMat->origin, t);

	SkinFinish(outMat, outDQ);
}
#undef SHUFFLE

// P0137. Isolated active bones can share an eight-lane conversion. Gather only
// selected inputs, then scatter the outputs so masked slots stay untouched.
// The first word has already been shifted and clipped to the model.
// Return zero for tails better left to pairs and SSE.
static inline int SkinSparseIndices(int *lanes, const int *bits, int bone, int count, unsigned active)
{
	int offset = 0, n = 0;
	for (;;)
	{
		while (active && n < 8)
		{
			const int shift = __builtin_clz(active);
			active ^= 0x80000000u >> shift;
			lanes[n++] = offset + shift;
		}
		if (n == 8) break;
		offset += 32 - ((bone + offset) & 31);
		if (offset >= count)
		{
			// Repeat the final selected input in spare lanes. Only the first
			// n results are stored, including for the GPU upload buffer.
			if (n < 4) return 0;
			for (int j = n; j < 8; ++j) lanes[j] = lanes[n - 1];
			break;
		}
		active = (unsigned)bits[(bone + offset) >> 5];
		if (count - offset < 32)
			active &= ~0u << (32 - (count - offset));
	}
	return n;
}

// The last relative bone index is nonnegative. A rejected batch can be
// retried in the next word, but a short tail cannot form another group.
enum { SkinRejected = -1, SkinShortTail = -2 };

template<bool gpu, bool oneWord>
static __attribute__((target("avx2"))) int SkinSparseEight(const DObjAnimMat *base, const DObjAnimMat *pose,
                                                          const int *bits, int bone, int count, unsigned active,
                                                          DObjSkelMat *mats, DObjSkelDQ *dq)
{
	int lanes[8];
	DObjAnimMat bases[8], poses[8];
	DObjSkelMat matrices[8];
	DObjSkelDQ dual[8];
	int n = 8;
	if (oneWord)
	{
		for (int j = 0; j < 8; ++j)
		{
			const int k = __builtin_clz(active);
			active ^= 0x80000000u >> k;
			lanes[j] = k;
			bases[j] = base[k];
			poses[j] = pose[k];
		}
	}
	else
	{
		n = SkinSparseIndices(lanes, bits, bone, count, active);
		if (!n) return SkinShortTail;
		// A run split by the end of a mask word can still use direct loads.
		if (lanes[7] == 7 && n == 8)
			return SkinEight(base, pose, mats, dq) ? 7 : SkinRejected;
		for (int j = 0; j < 8; ++j)
		{
			const int k = lanes[j];
			bases[j] = base[k];
			poses[j] = pose[k];
		}
	}
	if (!SkinEight(bases, poses, mats ? matrices : nullptr, dual)) return SkinRejected;
	for (int j = 0; j < n; ++j)
	{
		if (!gpu || mats)
			mats[lanes[j]] = matrices[j];
		dq[lanes[j]] = dual[j];
	}
	return lanes[7];
}

// P0123. The GPU path reuses scratch matrices unless the hair simulation needs them.
template<bool gpu>
static inline void SkinRange(const DObjAnimMat *base, const DObjAnimMat *pose, const int *bits,
                           int first, int count, DObjSkelMat *mats, DObjSkelDQ *dq, bool pairs, bool batch = true, bool sparse = true)
{
	DObjSkelMat scratch[2];
	int nextSparse = first;
	for (int i = 0; i < count; ++i)
	{
		const int bone = first + i;
		unsigned active = (unsigned)bits[bone >> 5] << (bone & 31);
		if (!active)
		{
			i += 31 - (bone & 31);
			continue;
		}
		if (!(active & 0x80000000u))
		{
			i += __builtin_clz(active) - 1;
			continue;
		}
		DObjSkelMat *out = gpu ? scratch : mats + i;
		if (pairs && batch && i + 8 <= count && (active >> 24) == 255 &&
		    SkinEight(base + i, pose + bone, mats ? mats + i : nullptr, dq + i))
		{
			i += 7;
			continue;
		}
		else if ((active >> 24) != 255 && sparse && batch && pairs && bone >= nextSparse && i + 8 <= count)
		{
			// A sparse group may span several words. Bound the first word
			// here and each subsequent word before reading any selected bone.
			if (count - i < 32)
				active &= ~0u << (32 - (count - i));
			const unsigned selected = IW6_CountBits(active);
			if (selected < 4 && count - i <= 32 - (bone & 31))
				nextSparse = first + count;
			else
			{
				auto *m = mats ? mats + i : nullptr;
				const int last = selected >= 8 ?
					SkinSparseEight<gpu, true>(base + i, pose + bone, bits, bone, count - i, active, m, dq + i) :
					SkinSparseEight<gpu, false>(base + i, pose + bone, bits, bone, count - i, active, m, dq + i);
				if (last >= 0)
				{
					i += last;
					continue;
				}
				// Too few bones left, or an extreme value in this batch.
				nextSparse = last == SkinShortTail ? first + count : (bone | 31) + 1;
			}
		}
		if (pairs && i + 1 < count && (bits[(bone + 1) >> 5] & (0x80000000u >> ((bone + 1) & 31))) &&
		    SkinPair(base + i, pose + bone, out))
		{
			SkinFinish(out, dq + i);
			SkinFinish(out + 1, dq + i + 1);
			if (gpu && mats)
			{
				mats[i] = out[0];
				mats[i + 1] = out[1];
			}
			++i;
		}
		else
		{
			R_SkinBone(base + i, pose + bone, out, dq + i);
			if (gpu && mats)
				mats[i] = *out;
		}
	}
}
