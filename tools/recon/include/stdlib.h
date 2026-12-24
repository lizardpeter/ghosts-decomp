// VC11 (VS2012) x64 CRT, as the original binary links it.
//
// Build environment, not game source. Declarations only: in the hybrid build each one resolves to the
// original binary's CRT routine by its MAP name (see math.h). Add functions here as reconstructed code needs them.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

int rand(void);
void *malloc(__SIZE_TYPE__ size);
void *calloc(__SIZE_TYPE__ count, __SIZE_TYPE__ size);
void *realloc(void *ptr, __SIZE_TYPE__ size);
void free(void *ptr);
int atoi(const char *str);
double atof(const char *str);
void *malloc(__SIZE_TYPE__ size);
void free(void *block);

#ifdef __cplusplus
}
#endif
