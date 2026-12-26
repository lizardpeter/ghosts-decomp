// Keep zlib's private deflate helpers in their original translation unit.
#include "zlib_extra_types.h"
// The Store initializers always choose level 1, matching this upstream
// option. It also selects the single-candidate search and omits prev updates.
#define FASTEST
#include "deflate.c"

#define EXPORT __attribute__((visibility("default")))
_Static_assert(offsetof(z_stream, reserved) == 80, "common stream prefix");
_Static_assert(sizeof(config) == 16, "compression level table");

EXPORT void compression_levels(config *out, uintptr_t stored, uintptr_t fast, uintptr_t slow)
{
    memcpy(out, configuration_table, sizeof configuration_table);
    for (unsigned i = 0; i < 10; ++i) {
        compress_func f = out[i].func;
        out[i].func = (compress_func)(f == deflate_stored ? stored : f == deflate_fast ? fast : slow);
    }
}

EXPORT int start_stream(z_streamp z, int basic, int level, int window, int memory, int strategy)
{
    if (basic) return deflateInit(z, level);
    return deflateInit2(z, level, Z_DEFLATED, window, memory, strategy);
}

// Use the published parameter change API to prepare a level appropriate
// for direct tests of the stored and lazy helpers after FASTEST init.
EXPORT int select_level(z_streamp z, int level, int strategy)
{
    return deflateParams(z, level, strategy);
}

// Prepare an actual hash chain for longest_match using a preset dictionary.
EXPORT unsigned prepare_match(z_streamp z, Bytef *dictionary, uInt length)
{
    IPos head;
    if (deflateSetDictionary(z, dictionary, length) != Z_OK) return 0;
    deflate_state *s = z->state;
    fill_window(s);
    INSERT_STRING(s, s->strstart, head);
    return head;
}

EXPORT int compress_stream(z_streamp z, int op, int flush, unsigned head)
{
    switch (op) {
    case 0: return deflate_stored(z->state, flush);
    case 1: return deflate_fast(z->state, flush);
    case 2: return deflate_slow(z->state, flush);
    case 3: return deflate(z, flush);
    case 4: fill_window(z->state); return 0;
    case 5: return longest_match(z->state, head);
    }
    return Z_STREAM_ERROR;
}
