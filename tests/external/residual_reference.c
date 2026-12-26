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
