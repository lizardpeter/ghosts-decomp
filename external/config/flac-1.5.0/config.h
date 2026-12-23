/* FLAC 1.5.0 for the enhanced build: the decoder only, native FLAC, 64-bit words. x86-64 decoding is plain C upstream
   too; the intrinsics are the encoder's. This repo's own, in place of what upstream's build systems generate. */
#define FLAC__HAS_OGG 0
#define FLAC__HAS_X86INTRIN 0
#define ENABLE_64_BIT_WORDS 1
#define CPU_IS_BIG_ENDIAN 0
#define CPU_IS_LITTLE_ENDIAN 1
#define HAVE_BSWAP32 1
#define HAVE_BSWAP16 1
#define FLAC__NO_DLL 1
#define PACKAGE_VERSION "1.5.0"
#define NDEBUG 1
#include <stddef.h>
#include <stdlib.h>
#define abs __builtin_abs
#define __min(a, b) ((a) < (b) ? (a) : (b))
#define __max(a, b) ((a) > (b) ? (a) : (b))
void *malloc(size_t size);
void *calloc(size_t count, size_t size);
void *realloc(void *block, size_t size);
void free(void *block);
/* the encoder's and the metadata editor's parts of lpc.c and format.c: declared, never called */
void qsort(void *base, size_t count, size_t size, int (*compare)(const void *, const void *));
double frexp(double value, int *exponent);
long lround(double value);
double _copysign(double value, double sign);
