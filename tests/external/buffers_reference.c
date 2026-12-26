// Supply bounded allocation slots and log allocator arguments for the
// FLAC residual array and Rice parameter buffers. No guest pointer is used
// directly by the host's allocator.
#include <stdint.h>
#include <stdlib.h>
#include "private/format.h"
#include "private/memory.h"

static uintptr_t *logptr, base;
static unsigned char *pool;
static unsigned nth, fail_at;

static void *allocate(size_t size)
{
    if(++nth == fail_at || nth > 2 || size > 4096)
        return NULL;
    return pool + 128 + 4096*(nth - 1);
}

void *__wrap_realloc(void *ptr, size_t size)
{
    *logptr++ = 3;
    *logptr++ = (uintptr_t)ptr;
    *logptr++ = size;
    return allocate(size);
}

void *__wrap_malloc(size_t size)
{
    *logptr++ = 1;
    *logptr++ = size;
    return allocate(size);
}

void __wrap_free(void *ptr)
{
    *logptr++ = 2;
    *logptr++ = (uintptr_t)ptr;
}

static uintptr_t guest_pointer(void *p)
{
    if(p == pool + 128 || p == pool + 4224)
        return base + ((unsigned char *)p - pool);
    return (uintptr_t)p;
}

int buffers_reference(unsigned char *data, uintptr_t guest, unsigned resize,
                      unsigned size, unsigned fail, uintptr_t *events)
{
    base = guest;
    pool = data;
    nth = 0;
    fail_at = fail;
    logptr = events;
    int result;
    if(resize) {
        FLAC__EntropyCodingMethod_PartitionedRiceContents *contents = (void *)data;
        result = FLAC__format_entropy_coding_method_partitioned_rice_contents_ensure_size(contents, size);
        contents->parameters = (unsigned *)guest_pointer(contents->parameters);
        contents->raw_bits = (unsigned *)guest_pointer(contents->raw_bits);
    }
    else {
        FLAC__int32 **ptr = (void *)data;
        result = FLAC__memory_alloc_aligned_int32_array(size, ptr, ptr+1);
        ptr[0] = (int *)guest_pointer(ptr[0]);
        ptr[1] = (int *)guest_pointer(ptr[1]);
    }
    return result;
}
