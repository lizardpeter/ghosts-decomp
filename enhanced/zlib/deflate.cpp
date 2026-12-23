// zlib/deflate.c, enhanced (P0063): saves and network messages are packed by zlib 1.4 instead of 1.1.4. What comes out
// is ordinary deflate data, which the original game reads too. The game calls deflateInit_ (which calls deflateInit2_),
// deflate and deflateEnd.
#include "game_stream.h"

extern "C" int deflateInit2_(z_streamp strm, int level, int method, int windowBits, int memLevel, int strategy,
                             const char *version, int stream_size)
{
	const int error = PrepareStream(strm, version, stream_size, kStreamSize);
	return error ? error : z_deflateInit2_(strm, level, method, windowBits, memLevel, strategy, ZLIB_VERSION,
	                                       sizeof(z_stream));
}

extern "C" int deflate(z_streamp strm, int flush)
{
	return z_deflate(strm, flush);
}

extern "C" int deflateEnd(z_streamp strm)
{
	return z_deflateEnd(strm);
}
