// Access zlib 1.1.4 file-local routines through their native host types.
// A Windows long is 32 bits even on x64. Copy only the relevant fields
// between the Store layout and the compiler's native deflate_state.
#include <stdint.h>
#include <string.h>
#include "trees.c"

static uint32_t read32(const unsigned char *p)
{
    uint32_t u;
    memcpy(&u, p, sizeof u);
    return u;
}

static void write32(unsigned char *p, uint32_t u)
{
    memcpy(p, &u, sizeof u);
}

void block_reference(int op, unsigned char *state, unsigned char *output,
                     char *src, unsigned len, int last)
{
    deflate_state s = {0};
    s.pending_buf = output;
    s.pending = read32(state + 0x28);
    s.data_type = state[0x30];
    memcpy(s.dyn_ltree, state + 0xb4, sizeof s.dyn_ltree);
    memcpy(s.dyn_dtree, state + 0x9a8, sizeof s.dyn_dtree);
    memcpy(s.bl_tree, state + 0xa9c, sizeof s.bl_tree);
    s.last_lit = read32(state + 0x16ec);
    s.opt_len = read32(state + 0x16f8);
    s.static_len = read32(state + 0x16fc);
    s.matches = read32(state + 0x1700);
    s.last_eob_len = read32(state + 0x1704);
    memcpy(&s.bi_buf, state + 0x1708, sizeof s.bi_buf);
    s.bi_valid = read32(state + 0x170c);
    switch (op) {
    case 0: bi_flush(&s); break;
    case 1: bi_windup(&s); break;
    case 2: _tr_stored_block(&s, src, len, last); break;
    case 3: init_block(&s); break;
    case 4: set_data_type(&s); break;
    }
    write32(state + 0x28, s.pending);
    state[0x30] = s.data_type;
    memcpy(state + 0xb4, s.dyn_ltree, sizeof s.dyn_ltree);
    memcpy(state + 0x9a8, s.dyn_dtree, sizeof s.dyn_dtree);
    memcpy(state + 0xa9c, s.bl_tree, sizeof s.bl_tree);
    write32(state + 0x16ec, s.last_lit);
    write32(state + 0x16f8, s.opt_len);
    write32(state + 0x16fc, s.static_len);
    write32(state + 0x1700, s.matches);
    write32(state + 0x1704, s.last_eob_len);
    memcpy(state + 0x1708, &s.bi_buf, sizeof s.bi_buf);
    write32(state + 0x170c, s.bi_valid);
}
