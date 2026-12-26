// Test adapter for the published zlib 1.1.4 table builders, including file-local huft_build.
#include <stddef.h>
#include <string.h>
#include "inftrees.c"

#define EXPORT __attribute__((visibility("default")))
typedef struct {
    z_stream stream;
    unsigned char gap[128 - sizeof(z_stream)];
    uInt bl, bd;
    inflate_huft *tl, *td;
    uInt used;
    uInt lengths[316];
    uInt work[288];
    inflate_huft table[MANY];
} tree_case;

_Static_assert(offsetof(tree_case, bl) == 128, "table header");
_Static_assert(offsetof(tree_case, lengths) == 156, "lengths");
_Static_assert(offsetof(tree_case, work) == 1420, "scratch");
_Static_assert(offsetof(tree_case, table) == 2572, "table");
_Static_assert(sizeof(inflate_huft) == 8, "table stride");

// The listings contain instructions but no data sections. Supply the constants
// from the pinned C and inffixed.h at the addresses used by those instructions.
EXPORT size_t table_data(unsigned which, void *out)
{
#define COPY(i, a) case i: memcpy(out, &(a), sizeof(a)); return sizeof(a)
    switch (which) {
        COPY(0, cplens);
        COPY(1, cplext);
        COPY(2, cpdist);
        COPY(3, cpdext);
        COPY(4, fixed_bl);
        COPY(5, fixed_bd);
        COPY(6, fixed_tl);
        COPY(7, fixed_td);
    }
    return 0;
}

// One work allocation per call. Record the requested dimensions, opaque
// argument and freed pointer rather than assuming the callback sequence.
static tree_case *current;
static uint64_t *events;
static voidpf allocate(voidpf opaque, uInt n, uInt width)
{
    *events++ = 1;
    *events++ = (uintptr_t)opaque;
    *events++ = n;
    *events++ = width;
    return current->work;
}

static void release(voidpf opaque, voidpf address)
{
    *events++ = 2;
    *events++ = (uintptr_t)opaque;
    *events++ = (uintptr_t)address - (uintptr_t)current;
}

EXPORT int build_tables(tree_case *t, int op, uInt nl, uInt nd, uint64_t heap,
                        uint64_t fixed, uint64_t *log)
{
    int result;
    alloc_func old_alloc = t->stream.zalloc;
    free_func old_free = t->stream.zfree;
    current = t;
    events = log;
    t->stream.zalloc = allocate;
    t->stream.zfree = release;
    switch (op) {
    case 0:
        result = huft_build(t->lengths, 19, 19, NULL, NULL, &t->tl, &t->bl,
                            t->table, &t->used, t->work);
        break;
    case 1:
        result = inflate_trees_bits(t->lengths, &t->bl, &t->tl, t->table, &t->stream);
        break;
    case 2:
        result = inflate_trees_dynamic(nl, nd, t->lengths, &t->bl, &t->bd, &t->tl,
                                      &t->td, t->table, &t->stream);
        break;
    default:
        result = inflate_trees_fixed(&t->bl, &t->bd, &t->tl, &t->td, &t->stream);
        if (t->tl != fixed_tl || t->td != fixed_td) return Z_DATA_ERROR;
        t->tl = (inflate_huft *)(fixed + 16);
        t->td = (inflate_huft *)(fixed + 16 + sizeof fixed_tl);
        break;
    }
    if (op != 3)
        t->tl = (inflate_huft *)(heap + ((uintptr_t)t->tl - (uintptr_t)t));
    if (op == 2)
        t->td = (inflate_huft *)(heap + ((uintptr_t)t->td - (uintptr_t)t));
    t->stream.zalloc = old_alloc;
    t->stream.zfree = old_free;
    return result;
}
