/* The library leaves a damaged file with longjmp, only ever through C frames of its own. A null frame makes longjmp
   restore the registers and nothing else: there is nothing to unwind. */
#pragma once
typedef struct __attribute__((aligned(16))) { unsigned long long part[32]; } jmp_buf[1];
__attribute__((returns_twice)) int __intrinsic_setjmp(jmp_buf env, void *frame);
__declspec(noreturn) void longjmp(jmp_buf env, int value);
#define setjmp(env) __intrinsic_setjmp((env), 0)
