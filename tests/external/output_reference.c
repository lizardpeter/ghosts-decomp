// Expose the file-local pending output operation with the same public stream
// layout as the other tests. Unused deflate code is discarded at link time.
#include <stddef.h>
#include "deflate.c"
#include "infblock.h"
#include "inftrees.h"
#include "infcodes.h"
#define internal_state unused_inflate_dummy
#include "infutil.h"
#undef internal_state

_Static_assert(offsetof(z_stream, reserved) == 80, "stream prefix");
_Static_assert(offsetof(deflate_state, pending) == 40, "pending length");
_Static_assert(offsetof(deflate_state, head) == 96, "tree pointers");
_Static_assert(offsetof(inflate_blocks_statef, checkfn) == 96, "checksum position");

__attribute__((visibility("default")))
int output_reference(int op, unsigned char *data, int result)
{
    z_stream *z = (void *)data;
    if (op == 0)
        return inflate_flush((void *)(data + 128), z, result);
    if (op == 1)
        flush_pending(z);
    else
        return deflateEnd(z);
    return 0;
}
