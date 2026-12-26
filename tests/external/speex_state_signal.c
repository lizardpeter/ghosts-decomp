// Keep the static sub-band mixer in its original translation unit.
#include "sb_celp.c"

#define EXPORT __attribute__((visibility("default")))

EXPORT void sample_mix_and_saturate(float *low, float *high, float *out, int n)
{
    mix_and_saturate(low, high, out, n);
}
