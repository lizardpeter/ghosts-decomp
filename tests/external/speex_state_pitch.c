// Speex's pitch functions take signal pointers positioned after a history
// region. Mirror the caller's offsets in C and retain the entire allocation
// for comparison. Include ltp.c to expose its file-local gain search.
#include "ltp.c"

_Static_assert(sizeof(ltp_params) == 16, "pitch parameter layout");

void sample_pitch_unquant_3tap(float *history, int start, int end, float coef, const void *par,
                               int n, int *pitch, float *gain, SpeexBits *bits, char *stack,
                               int lost, int offset, float previous, int bank)
{
    pitch_unquant_3tap(history + end + 1, start, end, coef, par, n, pitch, gain, bits, stack,
                       lost, offset, previous, bank);
}

float sample_pitch_gain_search_3tap(float *target, float *ak, float *a1, float *a2,
                                   float *exc, const void *par, int pitch, int order, int n,
                                   SpeexBits *bits, char *stack, float *history, float *r,
                                   float *next, int *index, int bank, int tuning)
{
    return pitch_gain_search_3tap(target, ak, a1, a2, exc, par, pitch, order, n, bits, stack,
                                  history + pitch + 1, r, next, index, bank, tuning);
}

int sample_pitch_search_3tap(float *target, float *weighted, float *ak, float *a1, float *a2,
                              float *exc, const void *par, int start, int end, float coef,
                              int order, int n, SpeexBits *bits, char *stack, float *history,
                              float *r, int complexity, int bank, int tuning)
{
    return pitch_search_3tap(target, weighted + end + 1, ak, a1, a2, exc, par, start, end, coef,
                             order, n, bits, stack, history + end + 1, r, complexity, bank, tuning);
}
