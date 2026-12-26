// Compare buffers owned by a caller or by Speex, with a test allocator.
#include <stdint.h>
#include <stddef.h>
#include "speex/speex.h"
#include "speex/speex_callbacks.h"
#include "misc.h"

_Static_assert(sizeof(SpeexBits) == 48, "unexpected bits layout");
_Static_assert(sizeof(SpeexCallback) == 40, "unexpected handler layout");

static unsigned char *payload;
static uintptr_t *events, guest;
static int outcome;
static SpeexBits *current;

void *__wrap_speex_alloc(int size)
{
    events[0] = 1;
    events[1] = size;
    return payload;
}

void __wrap_speex_free(void *ptr)
{
    events[0] = 2;
    events[1] = guest + 4096 + (uintptr_t)ptr - (uintptr_t)payload;
}

static int handler(SpeexBits *bits, void *state, void *data)
{
    events[0] = 3;
    events[1] = bits == current ? guest : 0;
    events[2] = (uintptr_t)state;
    events[3] = (uintptr_t)data;
    return outcome;
}

__attribute__((visibility("default")))
int packet_reference(int op, SpeexBits *bits, unsigned char *bytes, uintptr_t *args, uintptr_t *log)
{
    SpeexCallback slots[16] = {0};
    int ret = 0;
    payload = bytes;
    current = bits;
    guest = args[0];
    outcome = args[1];
    events = log;
    if (op != 0)
        bits->chars = (char *)bytes;
    switch (op) {
    case 0: speex_bits_init(bits); break;
    case 1: speex_bits_destroy(bits); break;
    case 2: ret = speex_default_user_handler(bits, (void *)args[2], NULL); break;
    case 3:
        for (unsigned i = 0; i < 16; i++) {
            slots[i].callback_id = i;
            slots[i].func = args[3] & (1 << i) ? handler : NULL;
            slots[i].data = (void *)(args[4] + i);
        }
        ret = speex_inband_handler(bits, slots, (void *)args[2]);
        break;
    }
    bits->chars = (char *)(guest + 4096 + (uintptr_t)bits->chars - (uintptr_t)bytes);
    return ret;
}

__attribute__((visibility("default")))
uintptr_t transfer_reference(int move, char *data, int dst, int src, int size)
{
    if (move)
        return (uintptr_t)speex_move(data + dst, data + src, size) - (uintptr_t)data;
    speex_memset_bytes(data + dst, (char)src, size);
    return 0;
}
