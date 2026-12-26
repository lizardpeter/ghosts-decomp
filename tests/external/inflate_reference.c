// Exercise the vendored decompressor's allocation and reset API. Only host
// pointers into the private arena are dereferenced by the upstream routines.
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "zutil.h"
#include "infblock.h"
#include "inftrees.h"
#include "infcodes.h"
#include "infutil.h"

_Static_assert(sizeof(inflate_blocks_statef) == 112, "unexpected blocks layout");
_Static_assert(offsetof(inflate_blocks_statef, checkfn) == 96, "unexpected callback offset");
_Static_assert(sizeof(inflate_huft) == 8, "unexpected tree layout");

enum { STATE = 0, HUFTS = 0x3000, WINDOW = 0x6000 };
static _Alignas(16) unsigned char arena[WINDOW + 32768];
static uintptr_t guest, callback, *events;
static unsigned fail, calls, checksum;

static uintptr_t address(void *p)
{
    return p ? guest + (uintptr_t)p - (uintptr_t)arena : 0;
}

static void *allocate(void *opaque, unsigned items, unsigned size)
{
    const unsigned offsets[] = {STATE, HUFTS, WINDOW};
    *events++ = 1;
    *events++ = (uintptr_t)opaque;
    *events++ = items;
    *events++ = size;
    ++calls;
    if (calls == fail || calls > 3)
        return NULL;
    return arena + offsets[calls - 1];
}

static void release(void *opaque, void *p)
{
    *events++ = 2;
    *events++ = (uintptr_t)opaque;
    *events++ = address(p);
}

static uLong check(uLong value, const Bytef *ptr, uInt count)
{
    *events++ = 3;
    *events++ = value;
    *events++ = (uintptr_t)ptr;
    *events++ = count;
    return checksum;
}

static void word(unsigned char *p, uint32_t u)
{
    memcpy(p, &u, sizeof u);
}

static void pointer(unsigned char *p, uintptr_t u)
{
    memcpy(p, &u, sizeof u);
}

// Match the observer's scalar event arguments. Translate LP64 longs, function
// pointers and arena addresses before comparing all bytes of the guest state.
__attribute__((visibility("default")))
uintptr_t inflate_reference(unsigned op, unsigned char *state, unsigned char *stream,
                            unsigned char *previous, uintptr_t *args, uintptr_t *log)
{
    z_stream z = {0};
    inflate_blocks_statef *s = (void *)arena;
    unsigned w = args[5];
    uLong old = 0;
    uintptr_t result = 0;
    guest = args[0];
    callback = args[1];
    fail = args[2];
    calls = 0;
    checksum = args[3];
    events = log;
    z.zalloc = allocate;
    z.zfree = release;
    z.opaque = (void *)args[4];
    memcpy(arena, state, 112);
    if (op == 0 || op == 2) {
        s->hufts = (void *)(arena + HUFTS);
        s->window = arena + WINDOW;
        s->checkfn = callback ? check : NULL;
        if (s->mode == CODES)
            s->sub.decode.codes = (void *)(arena + HUFTS + 64);
        if (s->mode == BTREE || s->mode == DTREE)
            s->sub.trees.blens = (void *)(arena + HUFTS + 128);
    }
    switch (op) {
    case 0: result = inflate_blocks_free(s, &z); break;
    case 1: result = address(inflate_blocks_new(&z, callback ? check : NULL, w)); break;
    case 2:
        inflate_blocks_reset(s, &z, args[6] ? &old : NULL);
        if (args[6])
            word(previous, old);
        break;
    case 3: inflate_codes_free((void *)arena, &z); break;
    case 4:
        result = address(inflate_codes_new(args[7], args[8], (void *)args[9], (void *)args[10], &z));
        break;
    }
    if (op <= 2) {
        if (op != 1 || result) {
            if (callback)
                word(stream + 0x4c, z.adler);
            pointer(arena + 0x60, callback);
            pointer(arena + 0x50, address(s->read));
            pointer(arena + 0x58, address(s->write));
            if (op == 1)
                pointer(arena + 0x48, address(s->end));
        }
        if (op != 1 || !fail || fail > 1) {
            pointer(arena + 0x38, address(s->hufts));
            if (op != 1 || fail != 2)
                pointer(arena + 0x40, address(s->window));
        }
        if (op != 1)
            memcpy(arena + 8, state + 8, 32);  // union keeps its original guest addresses
        // LP64 writes extend four bytes into each Win64 padding gap.
        memcpy(arena + 0x34, state + 0x34, 4);
        memcpy(arena + 0x6c, state + 0x6c, 4);
    }
    memcpy(state, arena, 112);
    return result;
}
