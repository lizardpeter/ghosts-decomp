// Compare the upstream decoder's first allocation and ordered release
// arguments. The fixture never allocates a real codec or frees any storage.
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "nb_celp.h"

static int allocation, count;
static uintptr_t owner;
static int *offsets;

void *speex_alloc(int bytes)
{
    allocation = bytes;
    return NULL;
}

void speex_free(void *ptr)
{
    if (count < 32) offsets[count] = (int)((uintptr_t)ptr - owner);
    ++count;
}

__attribute__((visibility("default")))
int sample_decoder(int *size, int *comb_offset, int *released)
{
    SpeexMode mode = {0};
    allocation = 0;
    if (nb_decoder_init(&mode) != NULL || !allocation) return -1;
    *size = allocation;
    *comb_offset = offsetof(DecState, comb_mem);

    // Each pointer field points back to its own slot. Its position in the
    // release sequence is observable without emulating memory management.
    DecState state = {0};
    owner = (uintptr_t)&state;
    for (size_t i = 0; i + sizeof(uintptr_t) <= sizeof state; i += sizeof(uintptr_t)) {
        uintptr_t token = owner + i;
        memcpy((char *)&state + i, &token, sizeof token);
    }
    offsets = released;
    count = 0;
    nb_decoder_destroy(&state);
    return count;
}
