// VC11 (VS2012) x64 CRT <stdio.h>, as far as the build needs it (external/flac-1.5.0 names FILE).
//
// Build environment, not game source. Declarations only, as in stdlib.h.
#pragma once

typedef __SIZE_TYPE__ size_t;
typedef struct _iobuf FILE;

#ifdef __cplusplus
extern "C" {
#endif
FILE *fopen(const char *filename, const char *mode);
int fclose(FILE *stream);
size_t fwrite(const void *buffer, size_t size, size_t count, FILE *stream);
#ifdef __cplusplus
}
#endif
