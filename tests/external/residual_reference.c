// Call the static decoder on a real upstream state with preallocated Rice buffers.
#include <stdint.h>
#include <string.h>
#include "stream_decoder.c"

__attribute__((visibility("default")))
int residual_reference(unsigned char *data, uintptr_t guest, unsigned prediction,
                       unsigned partition, int extended, unsigned blocksize)
{
    FLAC__StreamDecoder decoder = {0};
    FLAC__StreamDecoderPrivate priv = {0};
    FLAC__StreamDecoderProtected prot = {0};
    decoder.protected_ = &prot;
    decoder.private_ = &priv;
    priv.frame.header.blocksize = blocksize;
    priv.input = (void *)(data + 4608);
    priv.local_bitreader_read_rice_signed_block = FLAC__bitreader_read_rice_signed_block;
    unsigned char *words = data + 4864;
    memcpy(data + 4608, &words, 8);
    FLAC__EntropyCodingMethod_PartitionedRiceContents contents = {
        .parameters = (unsigned *)(data + 6144),
        .raw_bits = (unsigned *)(data + 6400),
        .capacity_by_order = 6
    };
    int value = read_residual_partitioned_rice_(&decoder, prediction, partition,
                                                 &contents, (int *)(data + 6656), extended);
    uintptr_t addr = guest + 4864;
    memcpy(data + 4608, &addr, 8);
    return value;
}

__attribute__((visibility("default")))
int subframe_reference(unsigned char *data, uintptr_t guest, unsigned mode,
                       unsigned order, unsigned bps, unsigned blocksize, int full)
{
    FLAC__StreamDecoder decoder = {0};
    FLAC__StreamDecoderPrivate priv = {0};
    FLAC__StreamDecoderProtected prot = {0};
    decoder.protected_ = &prot;
    decoder.private_ = &priv;
    priv.frame.header.blocksize = blocksize;
    priv.input = (void *)(data + 4608);
    priv.local_bitreader_read_rice_signed_block = FLAC__bitreader_read_rice_signed_block;
    priv.local_lpc_restore_signal = FLAC__lpc_restore_signal;
    priv.local_lpc_restore_signal_16bit = FLAC__lpc_restore_signal;
    priv.local_lpc_restore_signal_16bit_order8 = FLAC__lpc_restore_signal;
    priv.local_lpc_restore_signal_64bit = FLAC__lpc_restore_signal_wide;
    priv.output[0] = (int *)(data + 7296);
    priv.residual[0] = (int *)(data + 6656);
    priv.partitioned_rice_contents[0].parameters = (unsigned *)(data + 6144);
    priv.partitioned_rice_contents[0].raw_bits = (unsigned *)(data + 6400);
    priv.partitioned_rice_contents[0].capacity_by_order = 6;
    unsigned char *words = data + 4864;
    memcpy(data + 4608, &words, 8);
    int result;
    if(mode == 0)
        result = read_subframe_fixed_(&decoder, 0, bps, order, full);
    else if(mode == 1)
        result = read_subframe_lpc_(&decoder, 0, bps, order, full);
    else
        result = read_subframe_(&decoder, 0, bps, full);
    uintptr_t addr = guest + 4864;
    memcpy(data + 4608, &addr, 8);
    /* Translate only the two pointer fields for the active union member. */
    FLAC__Subframe *sf = &priv.frame.subframes[0];
    if(sizeof(*sf) != 0x140) return -1;
    int *residual = (int *)(guest + 6656);
    void *rice = (void *)(guest + 128 + 0x100);
    switch(sf->type) {
    case FLAC__SUBFRAME_TYPE_VERBATIM:
        sf->data.verbatim.data = residual;
        break;
    case FLAC__SUBFRAME_TYPE_FIXED:
        sf->data.fixed.residual = residual;
        sf->data.fixed.entropy_coding_method.data.partitioned_rice.contents = rice;
        break;
    case FLAC__SUBFRAME_TYPE_LPC:
        sf->data.lpc.residual = residual;
        sf->data.lpc.entropy_coding_method.data.partitioned_rice.contents = rice;
        break;
    default: break;
    }
    memcpy(data + 128 + 0x580, sf, sizeof(*sf));
    return result;
}

__attribute__((visibility("default")))
int header_reference(unsigned char *data, uintptr_t guest, unsigned fixed)
{
    FLAC__StreamDecoder decoder = {0};
    FLAC__StreamDecoderPrivate priv = {0};
    FLAC__StreamDecoderProtected prot = {0};
    decoder.protected_ = &prot;
    decoder.private_ = &priv;
    priv.input = (void *)(data + 7168);
    priv.is_seeking = true;
    priv.fixed_block_size = fixed;
    priv.next_fixed_block_size = 99;
    priv.header_warmup[0] = data[128 + 0xfc4];
    priv.header_warmup[1] = data[128 + 0xfc5];
    prot.state = FLAC__STREAM_DECODER_READ_FRAME;
    unsigned char *words = data + 7296;
    memcpy(data + 7168, &words, 8);
    int result = read_frame_header_(&decoder);
    uintptr_t addr = guest + 7296;
    memcpy(data + 7168, &addr, 8);
    if(sizeof(priv.frame.header) != 40) return -1;
    memcpy(data + 64, &prot.state, 4);
    memcpy(data + 128 + 0x558, &priv.frame.header, sizeof(priv.frame.header));
    memcpy(data + 128 + 0x1cc, &priv.next_fixed_block_size, 4);
    memcpy(data + 128 + 0xf88, &priv.cached, 4);
    memcpy(data + 128 + 0x1ad0, &priv.unparseable_frame_count, 4);
    data[128 + 0xfc6] = priv.lookahead;
    return result;
}

struct callbacks {
    int status, writes, errors;
};

static FLAC__StreamDecoderWriteStatus write_frame(const FLAC__StreamDecoder *decoder,
    const FLAC__Frame *frame, const FLAC__int32 * const buffer[], void *client)
{
    struct callbacks *events = client;
    if(frame != &decoder->private_->frame || buffer != (const int * const *)decoder->private_->output)
        events->writes = -100;
    events->writes++;
    return events->status;
}

static void report_error(const FLAC__StreamDecoder *decoder, FLAC__StreamDecoderErrorStatus status, void *client)
{
    (void)decoder;
    struct callbacks *events = client;
    events->errors = 10 * events->errors + 1 + status;
}

__attribute__((visibility("default")))
int frame_reference(unsigned char *data, uintptr_t guest, int write_only, int full, struct callbacks *events)
{
    FLAC__StreamDecoder decoder = {0};
    FLAC__StreamDecoderPrivate priv = {0};
    FLAC__StreamDecoderProtected prot = {0};
    decoder.protected_ = &prot;
    decoder.private_ = &priv;
    priv.input = (void *)(data + 7168);
    priv.output_capacity = 128;
    priv.output_channels = 2;
    priv.client_data = events;
    priv.write_callback = write_frame;
    priv.error_callback = report_error;
    priv.header_warmup[0] = data[128 + 0xfc4];
    priv.header_warmup[1] = data[128 + 0xfc5];
    prot.state = FLAC__STREAM_DECODER_READ_FRAME;
    for(int i = 0; i < 2; i++) {
        priv.output[i] = (int *)(data + 8448 + 512*i);
        priv.residual[i] = (int *)(data + 9472 + 512*i);
    }
    if(write_only) {
        priv.has_stream_info = data[128 + 0x1d8];
        priv.do_md5_checking = data[128 + 0x1008];
        memcpy(&priv.frame.header, data + 128 + 0x558, sizeof(priv.frame.header));
        int value = write_audio_frame_to_client_(&decoder, &priv.frame, (const int * const *)priv.output);
        memcpy(data + 128 + 0x1008, &priv.do_md5_checking, 4);
        return value;
    }
    unsigned char *words = data + 7296;
    memcpy(data + 7168, &words, 8);
    FLAC__bool got = false;
    int result = read_frame_(&decoder, &got, full);
    uintptr_t addr = guest + 7296;
    memcpy(data + 7168, &addr, 8);
    memcpy(data + 32, &got, 4);
    memcpy(data + 64, &prot, 24);
    memcpy(data + 128 + 0x558, &priv.frame.header, sizeof(priv.frame.header));
    memcpy(data + 128 + 0x1c8, &priv.fixed_block_size, 4);
    memcpy(data + 128 + 0x1cc, &priv.next_fixed_block_size, 4);
    memcpy(data + 128 + 0x1d0, &priv.samples_decoded, 8);
    for(unsigned i = 0; i < priv.frame.header.channels; i++) {
        FLAC__Subframe *sf = &priv.frame.subframes[i];
        if(sf->type == FLAC__SUBFRAME_TYPE_VERBATIM)
            sf->data.verbatim.data = (int *)(guest + 9472 + 512*i);
        else if(sf->type != FLAC__SUBFRAME_TYPE_CONSTANT)
            return -1;
        memcpy(data + 128 + 0x580 + i*sizeof(*sf), sf, sizeof(*sf));
    }
    return result;
}

static FLAC__StreamDecoderTellStatus tell_position(const FLAC__StreamDecoder *decoder, FLAC__uint64 *pos, void *client)
{
    (void)decoder;
    unsigned *values = client;
    values[2]++;
    *pos = values[0];
    return values[1];
}

__attribute__((visibility("default")))
int sync_reference(unsigned char *data, uintptr_t guest, unsigned mode, unsigned *values)
{
    FLAC__StreamDecoder decoder = {0};
    FLAC__StreamDecoderPrivate priv = {0};
    FLAC__StreamDecoderProtected prot = {0};
    decoder.protected_ = &prot;
    decoder.private_ = &priv;
    priv.input = (void *)(data + 7168);
    priv.is_seeking = true;
    priv.client_data = values;
    priv.cached = data[128 + 0xf88];
    priv.lookahead = data[128 + 0xfc6];
    priv.do_md5_checking = true;
    priv.first_frame_offset = 123;
    if(values[1] < 3)
        priv.tell_callback = tell_position;
    prot.state = data[64];
    unsigned char *words = data + 7296;
    memcpy(data + 7168, &words, 8);
    int result;
    switch(mode) {
    case 0: result = find_metadata_(&decoder); break;
    case 1: result = frame_sync_(&decoder); break;
    case 2: result = FLAC__stream_decoder_get_decode_position(&decoder, (void *)(data + 32)); break;
    case 3: result = read_metadata_(&decoder); break;
    default: return -1;
    }
    uintptr_t addr = guest + 7296;
    memcpy(data + 7168, &addr, 8);
    memcpy(data + 64, &prot.state, 4);
    memcpy(data + 128 + 0xf88, &priv.cached, 4);
    memcpy(data + 128 + 0xfc4, priv.header_warmup, 2);
    data[128 + 0xfc6] = priv.lookahead;
    memcpy(data + 128 + 0x1d8, &priv.has_stream_info, 4);
    memcpy(data + 128 + 0x1e0, &priv.stream_info, 72);
    memcpy(data + 128 + 0x1008, &priv.do_md5_checking, 4);
    memcpy(data + 128 + 0x1ac0, &priv.first_frame_offset, 8);
    return result;
}
