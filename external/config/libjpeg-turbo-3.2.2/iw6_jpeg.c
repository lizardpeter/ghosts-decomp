/* What enhanced/mjpeg/jpeg_picture.cpp calls: a JPEG's size, and the picture as rows of red, green, blue and 255. This
   repo's own. Every error of the library ends in setjmp's second return, and the caller's memory is only written by
   iw6_jpeg_decode's last loop, when the whole picture has been read. */
#include <setjmp.h>
#include <stddef.h>
#include <string.h>
#include "jinclude.h"
#include "jpeglib.h"
#include "jerror.h"

typedef struct {
    struct jpeg_error_mgr library;  /* first: the library only knows this part */
    jmp_buf stop;
} Errors;

static void on_error(j_common_ptr jpeg)
{
    longjmp(((Errors *)jpeg->err)->stop, 1);
}

/* The library goes on after damage it can guess its way past, with gray or shifted blocks. Such a file is refused, like
   one it can't read. The rest of what it warns of (no end marker after a plain picture, stray bytes between markers) leaves the picture whole. */
static void on_message(j_common_ptr jpeg, int level)
{
    if (level < 0)
        switch (jpeg->err->msg_code) {
        case JWRN_HIT_MARKER:         /* the data ended too early */
        case JWRN_HUFF_BAD_CODE:
        case JWRN_MUST_RESYNC:        /* a restart marker that isn't the next one */
        case JWRN_BOGUS_PROGRESSION:
            on_error(jpeg);
            break;
        case JWRN_JPEG_EOF:           /* no end marker: a progressive file may lack whole passes */
            if (jpeg->is_decompressor && ((j_decompress_ptr)jpeg)->progressive_mode)
                on_error(jpeg);
        }
}

static void no_output(j_common_ptr jpeg) {}

static struct jpeg_error_mgr *errors(Errors *e)
{
    jpeg_std_error(&e->library);
    e->library.error_exit = on_error;
    e->library.emit_message = on_message;
    e->library.output_message = no_output;
    return &e->library;
}

static void too_many_scans(j_common_ptr jpeg)
{
    /* a small file can ask for the whole picture to be gone over thousands of times */
    if (((j_decompress_ptr)jpeg)->input_scan_number > 100)
        ERREXIT(jpeg, JERR_CANT_SUSPEND);
}

/* one or three planes of 8 bits: gray, YCbCr or RGB. Others (CMYK) have no conversion to red, green and blue. */
static void read_header(j_decompress_ptr jpeg, const unsigned char *data, unsigned length)
{
    jpeg_mem_src(jpeg, data, length);
    jpeg_read_header(jpeg, TRUE);
    if (jpeg->num_components != 1 && jpeg->num_components != 3 || jpeg->data_precision != 8)
        ERREXIT(jpeg, JERR_CONVERSION_NOTIMPL);
}

/* 1 and the size, or 0 when the file can't be decoded by its header */
int iw6_jpeg_size(const unsigned char *data, unsigned length, int *width, int *height, int *components)
{
    struct jpeg_decompress_struct jpeg;
    Errors e;
    memset(&jpeg, 0, sizeof jpeg);
    jpeg.err = errors(&e);
    if (setjmp(e.stop)) {
        jpeg_destroy_decompress(&jpeg);
        return 0;
    }
    jpeg_create_decompress(&jpeg);
    read_header(&jpeg, data, length);
    *width = (int)jpeg.image_width;
    *height = (int)jpeg.image_height;
    *components = jpeg.num_components;
    jpeg_destroy_decompress(&jpeg);
    return 1;
}

/* The picture at `out`, `pitch` bytes from a row to the next. 0, and nothing written, when it is larger than width x
   height or its file is damaged. */
int iw6_jpeg_decode(const unsigned char *data, unsigned length, unsigned char *out, int width, int height,
                    unsigned pitch, int left)
{
    struct jpeg_decompress_struct jpeg;
    struct jpeg_progress_mgr progress = {too_many_scans};
    Errors e;
    memset(&jpeg, 0, sizeof jpeg);
    jpeg.err = errors(&e);
    if (setjmp(e.stop)) {
        jpeg_destroy_decompress(&jpeg);
        return 0;
    }
    jpeg_create_decompress(&jpeg);
    jpeg.progress = &progress;
    read_header(&jpeg, data, length);
    if (left < 0 || jpeg.image_width > (unsigned)width - (unsigned)left || jpeg.image_height > (unsigned)height)
        ERREXIT1(&jpeg, JERR_IMAGE_TOO_BIG, 0);
    jpeg.out_color_space = JCS_EXT_RGBA;
    jpeg_start_decompress(&jpeg);
    const size_t row = (size_t)jpeg.image_width * 4;
    JSAMPARRAY rows = (*jpeg.mem->alloc_sarray)((j_common_ptr)&jpeg, JPOOL_IMAGE, (JDIMENSION)row, jpeg.image_height);
    while (jpeg.output_scanline < jpeg.output_height)
        jpeg_read_scanlines(&jpeg, rows + jpeg.output_scanline, jpeg.output_height - jpeg.output_scanline);
    for (unsigned y = 0; y < jpeg.image_height; y++)
        memcpy(out + (size_t)y * pitch + (size_t)left * 4, rows[y], row);
    jpeg_destroy_decompress(&jpeg);
    return 1;
}
