// GCC Linux smoke test for the freestanding Microsoft x64 calling convention.
// Build this translation unit separately from the system-ABI test driver.
#define __forceinline inline __attribute__((always_inline))
#include "xanim/bone_matrices.h"
extern "C" void SkinTestAxis(const float (*)[4], float *);
#define Axis4ToQuat SkinTestAxis
#include "r_skin_range.h"

extern "C" void SkinTestMS(DObjSkelMat *m, DObjSkelDQ *dq, const DObjAnimMat *base, const DObjAnimMat *pose,
                           const int *bits, int first, int count, int mode, int path)
{
	const bool wide = path && IW6_HasAVX2();
	if (!mode)
		SkinRange<false>(base, pose, bits, first, count, m + first, dq + first, wide, path >= 2, path == 3);
	else
		SkinRange<true>(base, pose, bits, first, count, mode == 1 ? nullptr : m, dq, wide, path >= 2, path == 3);
}
