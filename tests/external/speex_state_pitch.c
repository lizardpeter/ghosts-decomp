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
