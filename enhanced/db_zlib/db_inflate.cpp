// db_zlib/db_inflate.c, enhanced (P0063, B0121): fastfiles are unpacked by zlib 1.4 instead of 1.1.4.
//
// The stream's memory is a 0x20000-byte block the caller lends (DB_Zip_InitThreadMemory): zcalloc hands it out from the
// front and never checks its end. zlib 1.4 takes its state and a 0x8000-byte window from it, less than 1.1.4 did.
#include "../zlib/game_stream.h"
#include "../../external/zlib-1.4/zutil.h"
#include "../../external/zlib-1.4/inftrees.h"
#include "../../external/zlib-1.4/inflate.h"

static_assert(sizeof(inflate_state) + 0x8000 <= 0x20000 - 0x210, "zlib 1.4 must fit the thread memory");

extern "C" int db_inflateInit2_(z_streamp strm, int windowBits, const char *version, int stream_size)
{
	const int error = PrepareStream(strm, version, stream_size, kDbStreamSize);
	return error ? error : z_inflateInit2_(strm, windowBits, ZLIB_VERSION, sizeof(z_stream));
}

extern "C" int db_inflate(z_streamp strm, int flush)
{
	return InflateStream(strm, flush, true);
}

extern "C" int db_inflateEnd(z_streamp strm)
{
	return z_inflateEnd(strm);
}
