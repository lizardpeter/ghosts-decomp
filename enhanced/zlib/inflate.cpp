// zlib/inflate.c, enhanced (P0063, B0121): .iwd files, saves and compressed network messages are unpacked by zlib 1.4
// instead of 1.1.4. The game calls inflateInit_ (which calls inflateInit2_), inflateInit2_, inflate and inflateEnd and
// never looks into the state, so replacing these three replaces all of it.
#include "game_stream.h"

extern "C" int inflateInit2_(z_streamp strm, int windowBits, const char *version, int stream_size)
{
	const int error = PrepareStream(strm, version, stream_size, kStreamSize);
	return error ? error : z_inflateInit2_(strm, windowBits, ZLIB_VERSION, sizeof(z_stream));
}

extern "C" int inflate(z_streamp strm, int flush)
{
	return InflateStream(strm, flush, false);
}

extern "C" int inflateEnd(z_streamp strm)
{
	return z_inflateEnd(strm);
}
