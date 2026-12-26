// In-memory MiniZip test adapter. No archive is opened on disk. Keep the
// vendor's ZIP parser and file state machine intact, replacing just I/O
// and allocation. The guest reads entire fields where upstream reads bytes.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include "zlib.h"

enum { READER = 160, SIZES = 320, INFO = 352, OFFSET = 432, NAME = 448,
       EXTRA = 576, COMMENT = 704, HANDLE = 832, BUFFER = 1024, OUTPUT = 17408,
       SPACE = 35840 };
static unsigned char *base;
static const unsigned char *archive;
static size_t length, cursor;
static uintptr_t guest;
static uint64_t *events;
static unsigned campaign;
static int failed;

static void record(unsigned tag, uintptr_t a, uintptr_t b, uintptr_t c)
{
    *events++ = tag;
    *events++ = a;
    *events++ = b;
    *events++ = c;
}

static uintptr_t translate(const void *p)
{
    return p ? guest + ((uintptr_t)p - (uintptr_t)base) : 0;
}

static int seek_memory(FILE *file, long offset, int origin)
{
    if ((void *)file != base + HANDLE || (origin != SEEK_SET && origin != SEEK_CUR))
        return failed = 1;
    record(1, cursor, offset, origin == SEEK_SET ? 2 : 0);
    cursor = (origin == SEEK_SET ? 0 : cursor) + offset;
    if (cursor > length) return failed = 1;
    return 0;
}

static size_t read_memory(void *dst, size_t width, size_t n, FILE *file)
{
    if ((void *)file != base + HANDLE || cursor > length || n * width > length - cursor) {
        failed = 1;
        return 0;
    }
    memcpy(dst, archive + cursor, n * width);
    cursor += n * width;
    return n;
}

static int close_memory(FILE *file)
{
    record(2, translate(file), 0, 0);
    return 0;
}

static void *take(size_t n);
static void drop(void *p)
{
    if (p) record(4, translate(p), 0, 0);
}

// Make real raw Deflate payloads using the vendored encoder.
__attribute__((visibility("default")))
int encode_member(Bytef *input, unsigned n, int level, Bytef *output, unsigned capacity)
{
    z_stream z = {0};
    if (deflateInit2(&z, level, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        return -1;
    z.next_in = input;
    z.avail_in = n;
    z.next_out = output;
    z.avail_out = capacity;
    int ok = deflate(&z, Z_FINISH) == Z_STREAM_END && z.avail_in == 0;
    unsigned size = z.total_out;
    return deflateEnd(&z) == Z_OK && ok ? (int)size : -2;
}

static int read_deflated(z_streamp stream, int flush)
{
    record(5, flush, stream->avail_in, stream->avail_out);
    return inflate(stream, flush);
}

#define inflate read_deflated
#define fseek seek_memory
#define fread read_memory
#define fclose close_memory
#define ferror(f) failed
#define ALLOC(n) take(n)
#define TRYFREE(p) drop(p)
#include "unzip.c"

_Static_assert(sizeof(unz_s) == 136, "archive state");
_Static_assert(offsetof(unz_s, pfile_in_zip_read) == 128, "active reader");
_Static_assert(sizeof(unz_file_info) == 80, "central directory entry");
_Static_assert(offsetof(z_stream, reserved) == 80, "stream prefix");
_Static_assert(offsetof(file_in_zip_read_info_s, pos_in_zipfile) == 96, "file position");
_Static_assert(offsetof(file_in_zip_read_info_s, crc32) == 116, "checksum");
_Static_assert(offsetof(file_in_zip_read_info_s, rest_read_compressed) == 124, "remaining input");
_Static_assert(sizeof(file_in_zip_read_info_s) == 152, "host reader");
_Static_assert(UNZ_BUFSIZE == OUTPUT - BUFFER, "read buffer");

static void *take(size_t n)
{
    void *p;
    if (n == sizeof(file_in_zip_read_info_s)) {
        p = base + READER;
        n = campaign ? 136 : 144;
    } else if (n == UNZ_BUFSIZE) {
        p = base + BUFFER;
    } else {
        failed = 1;
        return NULL;
    }
    record(3, n, translate(p), 0);
    return p;
}

// Both Store copies omit z_stream.reserved. The campaign reader also has
// no running or expected CRC fields. Compare every byte of each actual
// layout, including padding, the read buffer and untouched output guards.
static void snapshot(unsigned char *dst)
{
    memcpy(dst, base, SPACE);
    unz_s *s = (void *)dst;
    s->file = (FILE *)translate(s->file);
    s->pfile_in_zip_read = (void *)translate(s->pfile_in_zip_read);
    file_in_zip_read_info_s r;
    memcpy(&r, base + READER, sizeof r);
    r.read_buffer = (char *)translate(r.read_buffer);
    r.stream.next_in = (Bytef *)translate(r.stream.next_in);
    r.stream.next_out = (Bytef *)translate(r.stream.next_out);
    r.file = (FILE *)translate(r.file);
    if (r.stream_initialised) {
        // These native pointers belong to the opaque nested inflater. The
        // guest boundary supplies a separate vendored inflater instance.
        r.stream.state = (void *)(guest + SPACE);
        r.stream.zalloc = (alloc_func)(guest + SPACE + 8);
        r.stream.zfree = (free_func)(guest + SPACE + 16);
    }
    unsigned char *out = dst + READER;
    memset(out, 0xa5, sizeof r);
    memcpy(out, &r, 88);
    memcpy(out + 88, (unsigned char *)&r + 96, campaign ? 20 : 28);
    memcpy(out + (campaign ? 108 : 116), (unsigned char *)&r + 124, 28);
}

enum { DIRECTORY, LOCAL_HEADER, OPEN, READ, CLOSE_MEMBER, CLOSE_ARCHIVE };

__attribute__((visibility("default")))
int zip_case(unsigned op, unsigned char *arena, unsigned char *initial, unsigned char *expected,
             const unsigned char *data, const uint64_t *args, uint64_t *log)
{
    base = arena;
    archive = data;
    guest = args[0];
    campaign = args[1];
    length = args[2];
    cursor = failed = 0;
    events = log + 2;
    unz_s *s = (void *)base;
    s->file = (FILE *)(base + HANDLE);
    s->gi.number_entry = 1;
    s->byte_before_the_zipfile = args[3];
    s->pos_in_central_dir = args[4];
    s->current_file_ok = 1;
    s->central_pos = length - 22;
    s->offset_central_dir = args[4];
    s->size_central_dir = s->central_pos - args[4] - args[3];

    if (unzlocal_GetCurrentFileInfoInternal(s, &s->cur_file_info, &s->cur_file_info_internal,
                                            NULL, 0, NULL, 0, NULL, 0) != UNZ_OK)
        return -1000;
    if (args[5]) {
        if (unzOpenCurrentFile(s) != UNZ_OK) return -1001;
        if (args[6] && unzReadCurrentFile(s, base + OUTPUT, args[6]) != (int)args[6]) return -1002;
    }
    if (failed) return -1003;
    events = log + 2;
    memset(log, 0, 64 * sizeof(*log));
    log[0] = cursor;
    snapshot(initial);
    int result;
    switch (op) {
    case DIRECTORY:
        result = unzlocal_GetCurrentFileInfoInternal(
            s, args[8] & 1 ? (void *)(base + INFO) : NULL, args[8] & 2 ? (void *)(base + OFFSET) : NULL,
            args[8] & 4 ? (char *)(base + NAME) : NULL, args[9],
            args[8] & 8 ? base + EXTRA : NULL, args[10],
            args[8] & 16 ? (char *)(base + COMMENT) : NULL, args[11]);
        break;
    case LOCAL_HEADER:
        result = unzlocal_CheckCurrentFileCoherencyHeader(
            s, (uInt *)(base + SIZES), (uLong *)(base + SIZES + 4), (uInt *)(base + SIZES + 8));
        break;
    case OPEN: result = unzOpenCurrentFile(s); break;
    case READ: result = unzReadCurrentFile(s, base + OUTPUT, args[7]); break;
    case CLOSE_MEMBER: result = unzCloseCurrentFile(s); break;
    case CLOSE_ARCHIVE: result = unzClose(s); break;
    default: return -1004;
    }
    log[1] = cursor;
    snapshot(expected);
    if (s->pfile_in_zip_read && s->pfile_in_zip_read->stream_initialised)
        if (inflateEnd(&s->pfile_in_zip_read->stream) != Z_OK) return -1006;
    return failed ? -1005 : result;
}
