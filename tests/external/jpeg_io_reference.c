// Exercise the upstream JPEG stream callbacks on a fixed-capacity guest
// buffer. No guest pointer is dereferenced on the host.
#include <stdint.h>
#define STBI_NO_STDIO
#define STBI_NO_WRITE
#include "stb_image.c"

static uintptr_t *events;
void __wrap_free(void *p)
{
    *events++ = (uintptr_t)p;
}

struct input {
    unsigned char *data;
    int count;
};

static int read_chunk(void *user, char *buffer, int capacity)
{
    struct input *input = user;
    if(input->count > capacity) return 0;
    *events++ = capacity;
    memcpy(buffer, input->data, input->count);
    return input->count;
}

void io_reference(unsigned char *data, uintptr_t base, int count, uintptr_t *calls)
{
    events = calls;
    stbi s = {0};
    if(count >= 0) {
        struct input chunk = {data + 256, count};
        s.io.read = read_chunk;
        s.io_user_data = &chunk;
        s.buflen = 128;
        s.read_from_callbacks = 1;
        s.img_buffer = s.img_buffer_end = s.buffer_start + 128;
        memcpy(s.buffer_start, data + 28, 128);
        refill_buffer(&s);
        memcpy(data + 28, s.buffer_start, 128);
        memcpy(data + 156, &s.read_from_callbacks, 4);
        uintptr_t cursor[2] = {base + 28 + (s.img_buffer - s.buffer_start),
                               base + 28 + (s.img_buffer_end - s.buffer_start)};
        memcpy(data + 160, cursor, 16);
    }
    else {
        jpeg j = {0};
        j.s = &s;
        memcpy(&s.img_n, data + 8, 4);
        for(int i = 0; i < s.img_n; ++i) {
            unsigned char *p = data + 0x3678 + 72*i;
            memcpy(&j.img_comp[i].data, p, 8);
            memcpy(&j.img_comp[i].raw_data, p + 8, 8);
            memcpy(&j.img_comp[i].linebuf, p + 16, 8);
        }
        cleanup_jpeg(&j);
        for(int i = 0; i < s.img_n; ++i) {
            unsigned char *p = data + 0x3678 + 72*i;
            memcpy(p, &j.img_comp[i].data, 8);
            memcpy(p + 8, &j.img_comp[i].raw_data, 8);
            memcpy(p + 16, &j.img_comp[i].linebuf, 8);
        }
    }
}
