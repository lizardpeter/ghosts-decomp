// Only the selected upstream FLAC metadata readers and their dependencies
// survive section garbage collection. All allocations use a bounded fixture.
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include "stream_decoder.c"

static unsigned char *pool;
static unsigned used;
static uintptr_t *sizes;

void *__wrap_malloc(size_t bytes)
{
    if (used >= 8 || bytes > 256)
        abort();
    sizes[used] = bytes;
    return pool + 256 * used++;
}

void *__wrap_calloc(size_t count, size_t width)
{
    void *p = __wrap_malloc(count * width);
    sizes[used - 1] = (count << 32) | width;
    return memset(p, 0, count * width);
}

static uintptr_t translate(void *p, uintptr_t guest)
{
    return p ? guest + (uintptr_t)p - (uintptr_t)pool : 0;
}

__attribute__((visibility("default")))
int metadata_reference(unsigned op, unsigned char *data, uintptr_t guest, int last, uintptr_t *log)
{
    FLAC__StreamDecoder decoder = {0};
    FLAC__StreamDecoderPrivate priv = {0};
    FLAC__StreamDecoderProtected protected_state = {0};
    decoder.protected_ = &protected_state;
    decoder.private_ = &priv;
    priv.input = (void *)(data + 1024);
    unsigned char *words = data + 2048;
    memcpy(data + 1024, &words, 8);
    used = 0;
    sizes = log;
    pool = data + 4096;
    uintptr_t origin = guest + 4096;
    int value = 0;
    if (op == 0) {
        value = read_metadata_streaminfo_(&decoder, last, 34);
        memcpy(data + 128 + 0x1e0, &priv.stream_info, 72);
    } else if (op == 1) {
        FLAC__StreamMetadata_Picture *pic = (void *)(data + 1536);
        value = read_metadata_picture_(&decoder, pic);
        pic->mime_type = (char *)translate(pic->mime_type, origin);
        pic->description = (void *)translate(pic->description, origin);
        pic->data = (void *)translate(pic->data, origin);
    } else if (op == 3) {
        FLAC__StreamMetadata_CueSheet *sheet = (void *)(data + 1536);
        value = read_metadata_cuesheet_(&decoder, sheet);
        for (unsigned i = 0; i < sheet->num_tracks; ++i)
            sheet->tracks[i].indices = (void *)translate(sheet->tracks[i].indices, origin);
        sheet->tracks = (void *)translate(sheet->tracks, origin);
    } else {
        FLAC__StreamMetadata_VorbisComment *vc = (void *)(data + 1536);
        value = read_metadata_vorbiscomment_(&decoder, vc);
        vc->vendor_string.entry = (void *)translate(vc->vendor_string.entry, origin);
        for (unsigned i = 0; i < vc->num_comments; ++i)
            vc->comments[i].entry = (void *)translate(vc->comments[i].entry, origin);
        vc->comments = (void *)translate(vc->comments, origin);
    }
    uintptr_t addr = guest + 2048;
    memcpy(data + 1024, &addr, 8);
    return value;
}
