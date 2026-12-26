// Keep allocations inside the synthetic test buffer so pixel output and
// the untouched bytes on both sides of every component can be compared.
#include "jpeg_reference.c"

static uint8 *arena;
static uintptr_t *sizes;
static unsigned used;

void *__wrap_malloc(size_t size)
{
    if (used >= 8 || size > 1056) return NULL;
    sizes[used] = size;
    return arena + 1088 * used++ + 3;
}

static uintptr_t to_guest(void *ptr, uint8 *data, uintptr_t base)
{
    return ptr ? base + ((uint8 *)ptr - data) : 0;
}

int decode_reference(uint8 *data, uintptr_t base, int length, uintptr_t *log)
{
    stbi s = {0};
    jpeg j = {0};
    j.s = &s;
    arena = data + 0x4000;
    sizes = log;
    used = 0;
    if ((uintptr_t)arena % 16) return -1;
    start_mem(&s, data + 0x3800, length);
    int ok = decode_jpeg_image(&j);
    memcpy(data, &s, 12);
    uintptr_t cursor[] = {to_guest(s.img_buffer, data, base), to_guest(s.img_buffer_end, data, base)};
    memcpy(data + 0xa0, cursor, 16);
    memcpy(data + 0xb0, j.huff_dc, 0x3598);
    for (int i = 0; i < 4; ++i) {
        uint8 *p = data + 0x3648 + 72*i;
        memcpy(p, &j.img_comp[i], 44);
        uintptr_t pointers[] = {to_guest(j.img_comp[i].data, data, base),
                                to_guest(j.img_comp[i].raw_data, data, base),
                                to_guest(j.img_comp[i].linebuf, data, base)};
        memcpy(p + 48, pointers, 24);
    }
    memcpy(data + 0x3768, &j.code_buffer, 44);
    return ok;
}
