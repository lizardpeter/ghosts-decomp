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
