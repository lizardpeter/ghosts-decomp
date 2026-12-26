// Call file-local Speex primitives without duplicating their algorithms.
#include "lsp.c"
#include "quant_lsp.c"
#include "cb_search.c"

float sample_cheb_poly_eva(float *coefficients, float x, int order, char *stack)
{
    return cheb_poly_eva(coefficients, x, order, stack);
}

void sample_compute_quant_weights(float *angles, float *weights, int order)
{
    compute_quant_weights(angles, weights, order);
}

int sample_lsp_quant(float *x, const signed char *book, int n, int length)
{
    return lsp_quant(x, book, n, length);
}

int sample_lsp_weight_quant(float *x, float *weights, const signed char *book, int n, int length)
{
    return lsp_weight_quant(x, weights, book, n, length);
}

void sample_compute_weighted_codebook(const signed char *book, const float *impulse,
                                     float *response, float *secondary, float *energy,
                                     int n, int length, char *stack)
{
    compute_weighted_codebook(book, impulse, response, secondary, energy, n, length, stack);
}

void sample_split_cb_search_shape_sign_N1(float *target, float *ak, float *awk1,
                                        float *awk2, const void *par, int p, int nsf,
                                        float *exc, float *r, SpeexBits *bits, char *stack,
                                        int complexity, int update)
{
    split_cb_search_shape_sign_N1(target, ak, awk1, awk2, par, p, nsf,
                                  exc, r, bits, stack, complexity, update);
}
