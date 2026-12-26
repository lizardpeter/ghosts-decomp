// A host calling convention for the file-local functions of the vendored stb_image.
#define STBI_NO_STDIO
#define STBI_NO_WRITE
#include "stb_image.c"

int resample(int kind, unsigned char *out, unsigned char *near_row, unsigned char *far_row, int width)
{
    static const resample_row_func funcs[] = {
        resample_row_1, resample_row_h_2, resample_row_hv_2, resample_row_v_2
    };
    unsigned char *result = funcs[kind](out, near_row, far_row, width, kind == 0 || kind == 3 ? 1 : 2);
    return result == out ? 0 : result == near_row ? 1 : -1;
}

void idct(unsigned char *out, int stride, short *coefficients, unsigned char *quantization)
{
    idct_block(out, stride, coefficients, quantization);
}
