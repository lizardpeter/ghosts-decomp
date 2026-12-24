/* libjpeg-turbo 3.2.2 for the enhanced build (included ahead of every file of its): decoding only. This repo's own.
   jconfig.h, jconfigint.h and jversion.h beside this one are what its CMake makes of WITH_SIMD=0, WITH_ARITH_ENC=0,
   WITH_ARITH_DEC=0: pictures are few and small, and the plain C is exact. */
#pragma once
#include <stddef.h>
#define NO_GETENV
#define NO_PUTENV
void *malloc(size_t size);
void free(void *block);

/* the default error handlers, which would print and end the game: iw6_jpeg.c replaces both */
#define fprintf(...) ((void)0)
#define stderr 0
#define fread(...) 0  /* no source here is a file */
#define exit(code) __debugbreak()
#define _snprintf_s(...) 0  /* its messages are never shown */
#define EXIT_FAILURE 1
#define EXIT_SUCCESS 0
