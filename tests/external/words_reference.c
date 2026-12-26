// Expose file-local tables and the per-word primitive in the pinned decoder.
#include "bitreader.c"

const unsigned char *unary_table(void)
{
    return byte_to_unary_table;
}

void update_word(FLAC__BitReader *reader, brword word)
{
    crc16_update_word_(reader, word);
}
