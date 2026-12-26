// Reference data and entry points for one raw Deflate block.
#include "infblock.c"
#include "inffast.h"

#define EXPORT __attribute__((visibility("default")))
_Static_assert(offsetof(inflate_blocks_statef, bitk) == 44, "input bits");
_Static_assert(offsetof(inflate_blocks_statef, hufts) == 56, "table area");
_Static_assert(offsetof(inflate_blocks_statef, write) == 88, "window cursor");

EXPORT void decode_data(void *masks, void *order, inflate_huft **tl, inflate_huft **td)
{
    uInt bl, bd;
    memcpy(masks, inflate_mask, sizeof inflate_mask);
    memcpy(order, border, sizeof border);
    inflate_trees_fixed(&bl, &bd, tl, td, NULL);
}

EXPORT int decode_payload(unsigned op, z_streamp z, inflate_blocks_statef *s)
{
    if (op == 0) {
        uInt bl, bd;
        inflate_huft *tl, *td;
        inflate_trees_fixed(&bl, &bd, &tl, &td, z);
        return inflate_fast(bl, bd, tl, td, s, z);
    }
    if (op == 1) return inflate_codes(s, z, Z_OK);
    return inflate_blocks(s, z, Z_OK);
}
