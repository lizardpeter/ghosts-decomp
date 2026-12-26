// Keep the static sub-band mixer in its original translation unit.
#include "sb_celp.c"

#define EXPORT __attribute__((visibility("default")))

EXPORT void sample_mix_and_saturate(float *low, float *high, float *out, int n)
{
    mix_and_saturate(low, high, out, n);
}


_Static_assert(sizeof(CombFilterMem) == 20, "comb memory fixture layout");

EXPORT void sample_comb_filter(float *history, float *out, float *ak, int p, int n,
                               int pitch, float *gain, float comb, CombFilterMem *mem)
{
    int previous = mem->last_pitch;
    int offset = 1 + (pitch > previous ? pitch : previous);
    comb_filter(history + offset, out, ak, p, n, pitch, gain, comb, mem);
}

EXPORT void sample_open_loop_nbest_pitch(float *history, int start, int end, int len,
                                         int *pitch, float *gain, int n, char *stack)
{
    open_loop_nbest_pitch(history + end + 1, start, end, len, pitch, gain, n, stack);
}
