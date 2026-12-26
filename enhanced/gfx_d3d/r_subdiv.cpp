// P0133. Prepare regular patch flags before the first subdivision buffer upload.
#include "gfx_d3d/r_xsurface.h"
#include "qcommon/dvar.h"
#include "simd/cpu.h"
#include <immintrin.h>

extern const dvar_t *r_loadForRenderer;

__attribute__((target("avx2")))
static void R_ConvertPatchFlags(unsigned int *flags, unsigned int count)
{
	// Bit 8 adds 0x11 to byte two and bit 9 adds 0x44. Indices 0..3
	// select the expanded byte, with the other three indices zero.
	const __m256i low = _mm256_set1_epi32(0x3ff);
	const __m256i table = _mm256_set1_epi32(0x55441100);
	while (count >= 8)
	{
		const __m256i v = _mm256_and_si256(_mm256_loadu_si256((const __m256i *)flags), low);
		const __m256i expanded = _mm256_shuffle_epi8(table, _mm256_srli_epi32(v, 8));
		_mm256_storeu_si256((__m256i *)flags, _mm256_or_si256(v, _mm256_slli_epi32(expanded, 16)));
		flags += 8;
		count -= 8;
	}
	for (unsigned int i = 0; i < count; ++i)
	{
		unsigned int f = flags[i] & 0x3ff;
		flags[i] = f | ((f & 0x100) ? 0x110000 : 0) | ((f & 0x200) ? 0x440000 : 0);
	}
}

// Store 1401B3DC0. sub_1401B4100 converts flags only for the first
// level before setting the shared flag, then builds buffers for every level.
void sub_1401B3DC0(XSurfaceSubdivInfo **, XSurface *surf)
{
	XSurfaceSubdivInfo *info = surf->subdiv;
	if (surf->subdivLevelCount && r_loadForRenderer->current.enabled && !(info->flags & 4))
	{
		XSurfaceSubdivLevel *level = info->levels;
		if (level->regularPatchCount >= 32 && IW6_HasAVX2())
		{
			R_ConvertPatchFlags(level->regularPatchFlags, level->regularPatchCount);
			info->flags |= 4;
		}
	}
	sub_1401B4100(surf);
}
