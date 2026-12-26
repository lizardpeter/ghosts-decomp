// Win64 deflate_state uses a 32-bit window size, counters and block_start.
// Read system headers before changing widths for the private zlib header.
#include "zutil.h"
#define ulg uint32_t
#define long int
#include "deflate.h"
#undef long

_Static_assert(sizeof(deflate_state) == 0x1710, "deflate_state size");
_Static_assert(offsetof(deflate_state, dyn_ltree) == 0xb4, "literal tree");
_Static_assert(offsetof(deflate_state, bl_tree) == 0xa9c, "bit length tree");
_Static_assert(offsetof(deflate_state, l_desc) == 0xb38, "descriptors");
_Static_assert(offsetof(deflate_state, heap) == 0xba0, "heap");
_Static_assert(offsetof(deflate_state, bi_valid) == 0x170c, "output bits");
