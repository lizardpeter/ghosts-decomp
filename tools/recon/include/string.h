// VC11 (VS2012) x64 CRT <string.h>, as the original binary uses it.
//
// Build environment, not game source. The compilers expand strcpy, strlen and strcmp as intrinsics (the originals link no
// out-of-line strcpy or strlen, and compare strings in place), so those are defined inline here. The rest resolve to
// the original's CRT routines by MAP name in the hybrid build.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned long long size_t;

void *memcpy(void *dst, const void *src, size_t n);
void *memmove(void *dst, const void *src, size_t n);
void *memset(void *dst, int value, size_t n);
int memcmp(const void *a, const void *b, size_t n);

static inline char *iw6_strcpy_intrinsic(char *dst, const char *src)
{
	char *out = dst;
	while ((*dst++ = *src++) != 0)
		;
	return out;
}
#define strcpy iw6_strcpy_intrinsic

static inline size_t iw6_strlen_intrinsic(const char *s)
{
	size_t n = 0;
	while (s[n])
		n++;
	return n;
}
#define strlen iw6_strlen_intrinsic

static inline int iw6_strcmp_intrinsic(const char *a, const char *b)
{
	while (*a && *a == *b)
	{
		a++;
		b++;
	}
	const unsigned char x = (unsigned char)*a, y = (unsigned char)*b;
	return x < y ? -1 : x > y;
}
#define strcmp iw6_strcmp_intrinsic

#ifdef __cplusplus
}
#endif
