// Exercise the vendored zlib public API, including allocation failures.
#include <string.h>
#include <stddef.h>
#include "inflate.c"

_Static_assert(offsetof(z_stream, reserved) == 80, "unexpected stream prefix");
_Static_assert(sizeof(struct internal_state) == 32, "unexpected inflate state");

enum { INTERNAL = 128, BLOCKS_OFFSET = 192, TREES = 4096, WINDOW = 16384 };
static unsigned char *base;
static uintptr_t guest, *events;
static unsigned calls, fail;

static uintptr_t address(void *p)
{
    return p ? guest + (uintptr_t)p - (uintptr_t)base : 0;
}

static void *allocate(void *opaque, unsigned n, unsigned size)
{
    const unsigned offsets[] = {INTERNAL, BLOCKS_OFFSET, TREES, WINDOW};
    *events++ = 1;
    *events++ = (uintptr_t)opaque;
    *events++ = n;
    *events++ = size;
    ++calls;
    if (calls == fail || calls > 4)
        return NULL;
    return base + offsets[calls - 1];
}

static void release(void *opaque, void *p)
{
    *events++ = 2;
    *events++ = (uintptr_t)opaque;
    *events++ = address(p);
}

// The tested paths always install an allocator and deallocator. Any use
// of the default allocator would be observable as an unexpected result.
voidpf zcalloc(voidpf opaque, uInt items, uInt size) { return NULL; }
void zcfree(voidpf opaque, voidpf p) {}

static void pointer(unsigned offset, uintptr_t p)
{
    memcpy(base + offset, &p, sizeof p);
}

__attribute__((visibility("default")))
int stream_reference(unsigned op, unsigned char *memory, int w, const char *version,
                     int size, uintptr_t *args, uintptr_t *log)
{
    z_stream *z = (void *)memory;
    struct internal_state *state = (void *)(memory + INTERNAL);
    inflate_blocks_statef *s = (void *)(memory + BLOCKS_OFFSET);
    void *alloc = (void *)z->zalloc, *dealloc = (void *)z->zfree;
    int result;
    base = memory;
    guest = args[0];
    events = log;
    fail = args[1];
    calls = 0;
    z->zalloc = allocate;
    z->zfree = dealloc ? release : NULL;
    if (op == 2) {
        if (z->state) z->state = state;
        if (state->blocks) state->blocks = s;
        pointer(BLOCKS_OFFSET + 56, (uintptr_t)(memory + TREES));
        pointer(BLOCKS_OFFSET + 64, (uintptr_t)(memory + WINDOW));
        result = inflateEnd(z);
    } else {
        if (size == args[3]) size = sizeof(z_stream);
        else size = 0;
        result = op == 0 ? inflateInit_(z, version, size) : inflateInit2_(z, w, version, size);
    }
    pointer(0x30, (uintptr_t)alloc);
    pointer(0x38, (uintptr_t)dealloc);
    pointer(0x28, address(z->state));
    pointer(INTERNAL + 24, address(state->blocks));
    // inflate.c deliberately keeps inflate_blocks_state opaque. Translate
    // just the normalized pointer slots in its previously checked layout.
    for (unsigned offset = 56; offset <= 96; offset += 8) {
        void *p;
        memcpy(&p, memory + BLOCKS_OFFSET + offset, sizeof p);
        if (p)
            pointer(BLOCKS_OFFSET + offset, offset == 96 ? args[2] : address(p));
    }
    return result;
}

uLong __real_adler32(uLong, const Bytef *, uInt);
uLong __wrap_adler32(uLong value, const Bytef *p, uInt n)
{
    *events++ = 3;
    *events++ = value;
    *events++ = (uintptr_t)p;
    *events++ = n;
    return __real_adler32(value, p, n);
}
