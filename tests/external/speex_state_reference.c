// Exercise the vendored code with the Microsoft CRT's documented RAND_MAX
// and the same supplied sequence of 15-bit values on both sides. No libc
// random state is read or seeded.
#include <stdlib.h>

static const int *values;
static unsigned available, used;

void sample_random_input(const int *data, unsigned count)
{
    values = data;
    available = count;
    used = 0;
}

unsigned sample_random_count(void) { return used; }

static int sample_next(void)
{
    unsigned i = used++;
    return i < available ? values[i] : 0;
}

#undef RAND_MAX
#define RAND_MAX 0x7fff
#define rand sample_next
#include "misc.c"

#include "vbr.h"
_Static_assert(sizeof(VBRState) == 64 && VBR_MEMORY_SIZE == 5, "VBR fixture layout");
