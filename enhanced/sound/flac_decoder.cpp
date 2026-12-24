// The streamed sounds' FLAC decoder, enhanced (P0064, B0122): FLAC 1.5.0 instead of the exe's 1.2.1.
//
// Two places in the exe call libFLAC: 1404DA550 reads a file's header, and 1404E2290 and 1404E23C0 keep the 64 sound
// streams' buffers full. The eight functions they call are replaced here. A ninth, FLAC__stream_decoder_get_state
// (1406CAA60), reads the first field of the decoder's first structure, which is still the state, with the same values
// (checked in external/config/flac-1.5.0/stream_decoder_iw6.c).
//
// A stream's buffer holds 0x800 samples and is filled a frame at a time, so a call must never write more than one frame:
// see flac150_forget_last_frame.
#include <stddef.h>

#define FLAC__NO_DLL
#include "../../external/flac-1.5.0/include/FLAC/stream_decoder.h"

// what the exe's callbacks read: the write callback (1404E1D60) the frame's header, the metadata callback (1404DA6F0)
// the stream information, the seek table and an application block
static_assert(offsetof(FLAC__Frame, header) == 0 && offsetof(FLAC__FrameHeader, blocksize) == 0 &&
              offsetof(FLAC__FrameHeader, channels) == 8, "FLAC__Frame");
static_assert(FLAC__METADATA_TYPE_STREAMINFO == 0 && FLAC__METADATA_TYPE_APPLICATION == 2 &&
              FLAC__METADATA_TYPE_SEEKTABLE == 3 && offsetof(FLAC__StreamMetadata, data) == 0x10 &&
              offsetof(FLAC__StreamMetadata_StreamInfo, sample_rate) == 0x10 &&
              offsetof(FLAC__StreamMetadata_StreamInfo, total_samples) == 0x20 &&
              offsetof(FLAC__StreamMetadata_Application, data) == 8 &&
              offsetof(FLAC__StreamMetadata_SeekTable, points) == 8 &&
              sizeof(FLAC__StreamMetadata_SeekPoint) == 0x18, "FLAC__StreamMetadata");

extern "C" {

FLAC__StreamDecoder *flac150_new();
void flac150_delete(FLAC__StreamDecoder *decoder);
FLAC__StreamDecoderInitStatus flac150_init_stream(
	FLAC__StreamDecoder *decoder, FLAC__StreamDecoderReadCallback read, FLAC__StreamDecoderSeekCallback seek,
	FLAC__StreamDecoderTellCallback tell, FLAC__StreamDecoderLengthCallback length, FLAC__StreamDecoderEofCallback eof,
	FLAC__StreamDecoderWriteCallback write, FLAC__StreamDecoderMetadataCallback metadata,
	FLAC__StreamDecoderErrorCallback error, void *client);
FLAC__bool flac150_set_metadata_respond(FLAC__StreamDecoder *decoder, FLAC__MetadataType type);
FLAC__bool flac150_process_single(FLAC__StreamDecoder *decoder);
FLAC__bool flac150_process_until_end_of_metadata(FLAC__StreamDecoder *decoder);
FLAC__bool flac150_get_decode_position(const FLAC__StreamDecoder *decoder, FLAC__uint64 *position);
FLAC__bool flac150_reset(FLAC__StreamDecoder *decoder);
void flac150_forget_last_frame(FLAC__StreamDecoder *decoder);

FLAC__StreamDecoder *FLAC__stream_decoder_new()
{
	return flac150_new();
}

void FLAC__stream_decoder_delete(FLAC__StreamDecoder *decoder)
{
	flac150_delete(decoder);  // null is fine since 1.3; 1404DA550 calls it with one only if it was made
}

FLAC__StreamDecoderInitStatus FLAC__stream_decoder_init_stream(
	FLAC__StreamDecoder *decoder, FLAC__StreamDecoderReadCallback read, FLAC__StreamDecoderSeekCallback seek,
	FLAC__StreamDecoderTellCallback tell, FLAC__StreamDecoderLengthCallback length, FLAC__StreamDecoderEofCallback eof,
	FLAC__StreamDecoderWriteCallback write, FLAC__StreamDecoderMetadataCallback metadata,
	FLAC__StreamDecoderErrorCallback error, void *client)
{
	return flac150_init_stream(decoder, read, seek, tell, length, eof, write, metadata, error, client);
}

FLAC__bool FLAC__stream_decoder_set_metadata_respond(FLAC__StreamDecoder *decoder, FLAC__MetadataType type)
{
	return flac150_set_metadata_respond(decoder, type);
}

FLAC__bool FLAC__stream_decoder_process_single(FLAC__StreamDecoder *decoder)
{
	const FLAC__bool result = flac150_process_single(decoder);
	flac150_forget_last_frame(decoder);
	return result;
}

FLAC__bool FLAC__stream_decoder_process_until_end_of_metadata(FLAC__StreamDecoder *decoder)
{
	return flac150_process_until_end_of_metadata(decoder);
}

FLAC__bool FLAC__stream_decoder_get_decode_position(const FLAC__StreamDecoder *decoder, FLAC__uint64 *position)
{
	return flac150_get_decode_position(decoder, position);
}

FLAC__bool FLAC__stream_decoder_reset(FLAC__StreamDecoder *decoder)
{
	return flac150_reset(decoder);
}

}
