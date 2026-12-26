// Exercise the private zlib 1.1.4 encoder helpers on states prepared by zlib.
#include "zlib_extra_types.h"
#include "trees.c"

#define EXPORT __attribute__((visibility("default")))

EXPORT size_t encoder_data(unsigned which, void *out)
{
#define COPY(i, a) case i: memcpy(out, &(a), sizeof(a)); return sizeof(a)
    switch (which) {
        COPY(0, _length_code);
        COPY(1, _dist_code);
        COPY(2, extra_lbits);
        COPY(3, extra_dbits);
        COPY(4, extra_blbits);
        COPY(5, static_ltree);
        COPY(6, static_dtree);
        COPY(7, bl_order);
        COPY(8, base_length);
        COPY(9, base_dist);
        COPY(10, static_l_desc);
        COPY(11, static_d_desc);
        COPY(12, static_bl_desc);
    }
    return 0;
}

// Recreate the tree immediately before gen_bitlen. build_tree stores each
// sibling pair together in the heap in reverse order of parent construction.
// The leaf frequencies overlap the final codes, so save them before the call.
static void parents(deflate_state *s)
{
    ct_data leaves[L_CODES];
    memcpy(leaves, s->dyn_ltree, sizeof leaves);
    build_tree(s, &s->l_desc);
    memcpy(s->dyn_ltree, leaves, sizeof leaves);
    int parent = s->heap[s->heap_max];
    for (int i = s->heap_max + 1; i < HEAP_SIZE; i += 2) {
        s->dyn_ltree[s->heap[i]].Dad = parent;
        s->dyn_ltree[s->heap[i + 1]].Dad = parent;
        --parent;
    }
    s->opt_len = s->static_len = 0;
}

enum { INIT, ALIGN, BUILD, DOWN, LENGTHS, SCAN, SEND, HEADER, COMPRESS, FLUSH };

EXPORT unsigned prepare_block(deflate_state *s, int op, unsigned n, int level)
{
    if (op == INIT) return 0;
    unsigned char *data = (unsigned char *)s;
    _tr_init(s);
    s->level = level;
    s->data_type = Z_UNKNOWN;
    s->pending = 0;
    s->pending_buf = data + 0x1800;
    s->pending_buf_size = 4096;
    s->lit_bufsize = 1024;
    s->d_buf = (ush *)(data + 0x2800);
    s->l_buf = data + 0x3000;
    for (unsigned i = 0; i < n; ++i)
        _tr_tally(s, s->d_buf[i], s->l_buf[i]);

    if (op == DOWN) {
        s->heap_len = 0;
        for (int i = 0; i < L_CODES; ++i) {
            if (s->dyn_ltree[i].Freq) {
                s->heap[++s->heap_len] = i;
                s->depth[i] = 0;
            }
        }
        for (int i = s->heap_len / 2; i > 1; --i)
            pqdownheap(s, s->dyn_ltree, i);
    } else if (op == LENGTHS) {
        parents(s);
    } else if (op >= SCAN && op <= COMPRESS) {
        build_tree(s, &s->l_desc);
        build_tree(s, &s->d_desc);
        if (op != SCAN) return build_bl_tree(s) + 1;
    }
    return 0;
}

EXPORT void emit_block(deflate_state *s, int op, unsigned blcodes, unsigned size, int last)
{
    switch (op) {
    case INIT: _tr_init(s); break;
    case ALIGN: _tr_align(s); break;
    case BUILD: build_tree(s, &s->l_desc); break;
    case DOWN: pqdownheap(s, s->dyn_ltree, 1); break;
    case LENGTHS: gen_bitlen(s, &s->l_desc); break;
    case SCAN: scan_tree(s, s->dyn_ltree, s->l_desc.max_code); break;
    case SEND: send_tree(s, s->dyn_ltree, s->l_desc.max_code); break;
    case HEADER: send_all_trees(s, s->l_desc.max_code + 1, s->d_desc.max_code + 1, blcodes); break;
    case COMPRESS: compress_block(s, s->dyn_ltree, s->dyn_dtree); break;
    case FLUSH: _tr_flush_block(s, (char *)s + 0x3400, size, last); break;
    }
}

// Translate pointers in the copy only. The host state remains callable.
EXPORT void block_snapshot(deflate_state *out, deflate_state *s, uintptr_t heap,
                           uintptr_t desc, int initialized, int buffers)
{
    memcpy(out, s, sizeof *out);
#define RELOC(field) out->field = (void *)(heap + ((uintptr_t)s->field - (uintptr_t)s))
    if (buffers) {
        RELOC(pending_buf);
        RELOC(d_buf);
        RELOC(l_buf);
    }
    if (initialized) {
        RELOC(l_desc.dyn_tree);
        RELOC(d_desc.dyn_tree);
        RELOC(bl_desc.dyn_tree);
        out->l_desc.stat_desc = s->l_desc.stat_desc == &static_l_desc ? (void *)desc : NULL;
        out->d_desc.stat_desc = s->d_desc.stat_desc == &static_d_desc ? (void *)(desc + 32) : NULL;
        out->bl_desc.stat_desc = s->bl_desc.stat_desc == &static_bl_desc ? (void *)(desc + 64) : NULL;
    }
}

// Make valid raw Deflate blocks for the decoder comparisons. Force the block
// format so a change in the encoder's cost heuristic cannot remove coverage.
EXPORT unsigned encode_payload(deflate_state *s, unsigned type, unsigned n, unsigned size)
{
    unsigned blcodes = prepare_block(s, type == DYN_TREES ? HEADER : COMPRESS, n, 6);
    if (type == STORED_BLOCK) {
        _tr_stored_block(s, (char *)s + 0x3400, size, 1);
    } else {
        send_bits(s, (type << 1) + 1, 3);
        if (type == STATIC_TREES) {
            compress_block(s, (ct_data *)static_ltree, (ct_data *)static_dtree);
        } else {
            send_all_trees(s, s->l_desc.max_code + 1, s->d_desc.max_code + 1, blcodes);
            compress_block(s, s->dyn_ltree, s->dyn_dtree);
        }
        bi_windup(s);
    }
    return s->pending;
}
