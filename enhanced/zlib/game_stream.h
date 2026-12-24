// The z_stream of the game's two copies of zlib 1.1.4, for zlib 1.4 behind them (P0063).
#pragma once
#include <stddef.h>

extern "C" {
#define Z_PREFIX
#define Z_SOLO
#define NO_GZIP
#include "../../external/zlib-1.4/zlib.h"
#undef inflate
#undef inflateEnd
#undef inflateInit2_
#undef deflate
#undef deflateEnd
#undef deflateInit2_

// zlib/zutil.c 140570FC0 and 140571000: malloc and free, or the thread memory `opaque` points to
void *zcalloc(void *opaque, unsigned int items, unsigned int size);
void zcfree(void *opaque, void *address);
}

// Both copies' streams are laid out as zlib 1.4's. db_zlib/ has the whole structure; zlib/ was built without its last
// field, `reserved`. Where that would be, unzip's file_in_zip_read_info_s has a field of its own, so nothing here or in
// zlib 1.4 (which never uses `reserved`) may write it for a zlib/ stream.
constexpr int kDbStreamSize = 0x58, kStreamSize = 0x50;
static_assert(offsetof(z_stream, next_out) == 0x10 && offsetof(z_stream, msg) == 0x20 &&
              offsetof(z_stream, state) == 0x28 && offsetof(z_stream, zalloc) == 0x30 &&
              offsetof(z_stream, opaque) == 0x40 && offsetof(z_stream, adler) == 0x4C &&
              offsetof(z_stream, reserved) == kStreamSize && sizeof(z_stream) == kDbStreamSize, "z_stream");

// What every *Init2_ does first: 0, or the error to return. 1.1.4's defaults, since zlib 1.4 is built without its own.
static inline int PrepareStream(z_streamp strm, const char *version, int size, int wanted)
{
	if (!version || version[0] != '1' || size != wanted)
		return Z_VERSION_ERROR;
	if (!strm)
		return Z_STREAM_ERROR;
	if (!strm->zalloc)
	{
		strm->zalloc = zcalloc;
		strm->opaque = nullptr;
	}
	if (!strm->zfree)
		strm->zfree = zcfree;
	return Z_OK;
}

// inflate with 1.1.4's end: it has reset the running checksum to its first value, 1, by the time it returns
// Z_STREAM_END. zlib 1.4 leaves the data's checksum there. (A raw stream has none: 0 in both.)
static inline int InflateStream(z_streamp strm, int flush, bool keepCopy)
{
	const uLong in = strm ? strm->total_in : 0, out = strm ? strm->total_out : 0;
	const int result = z_inflate(strm, flush);
	if (keepCopy && strm && (strm->total_in != in || strm->total_out != out))  // not in a call after the end
		strm->reserved = strm->adler;  // the game's own addition to its db_zlib copy
	if (result == Z_STREAM_END && strm->adler)
		strm->adler = 1;
	return result;
}
