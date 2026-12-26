// Observe the upstream release/allocation calls without handing a guest
// address to the host allocator. These paths never dereference allocations.
#include <stdint.h>
#include <stdlib.h>
#include "private/bitreader.h"
#include "private/format.h"

static uintptr_t destination, *events;

void *__wrap_malloc(size_t n)
{
    *events++ = 1;
    *events++ = n;
    return (void *)destination;
}

void *__wrap_calloc(size_t n, size_t size)
{
    *events++ = 2;
    *events++ = n;
    *events++ = size;
    return (void *)destination;
}

void __wrap_free(void *p)
{
    *events++ = 3;
    *events++ = (uintptr_t)p;
}

uintptr_t reader_reference(unsigned op, void *state, FLAC__CPUInfo *cpu,
                           uintptr_t *args, uintptr_t *log)
{
    events = log;
    destination = args[0];
    switch (op) {
    case 0: FLAC__cpu_info(state); break;
    case 1: FLAC__bitreader_delete(state); break;
    case 2: FLAC__bitreader_free(state); break;
    case 3: return FLAC__bitreader_init(state, *cpu, (FLAC__BitReaderReadCallback)args[1], (void *)args[2]);
    case 4: return (uintptr_t)FLAC__bitreader_new();
    case 5: FLAC__format_entropy_coding_method_partitioned_rice_contents_clear(state); break;
    }
    return 0;
}
