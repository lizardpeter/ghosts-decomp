// Compare the pinned source using the Store's embedded stream and wider
// component records. Leave all unmodelled fields and padding intact.
#include <stdint.h>
#include <stddef.h>
#define STBI_NO_STDIO
#define STBI_NO_WRITE
#include "stb_image.c"

_Static_assert(sizeof(huffman) == 1680, "unexpected table layout");
_Static_assert(offsetof(jpeg, img_comp) - offsetof(jpeg, huff_dc) == 0x3598, "header layout");

int jpeg_reference(int op, unsigned char *data, int arg, uintptr_t base)
{
    if (op == 0)
        return build_huffman((huffman *)data, (int *)(data + 2048));
    stbi stream = {0};
    jpeg j = {0};
    uint64_t pointers[2];
    memcpy(pointers, data + 0xa0, 16);
    start_mem(&stream, data + (pointers[0] - base), pointers[1] - pointers[0]);
    memcpy(&stream, data, 12);
    j.s = &stream;
    memcpy((unsigned char *)&j + offsetof(jpeg, huff_dc), data + 0xb0, 0x3598);
    for (int i = 0; i < 4; ++i)
        memcpy(&j.img_comp[i], data + 0x3648 + 72*i, 40);
    memcpy((unsigned char *)&j + offsetof(jpeg, code_buffer), data + 0x3768, 44);
    int value = 0;
    switch (op) {
    case 1: value = get16(&stream); break;
    case 2: value = get_marker(&j); break;
    case 3: grow_buffer_unsafe(&j); break;
    case 4: skip(&stream, arg); break;
    case 5: value = process_frame_header(&j, SCAN_header); break;
    case 6: value = process_marker(&j, arg); break;
    case 7: value = process_scan_header(&j); break;
    case 8: value = decode_jpeg_header(&j, SCAN_header); break;
    }
    memcpy(data, &stream, 12);
    pointers[0] = base + (stream.img_buffer - data);
    pointers[1] = base + (stream.img_buffer_end - data);
    memcpy(data + 0xa0, pointers, 16);
    memcpy(data + 0xb0, (unsigned char *)&j + offsetof(jpeg, huff_dc), 0x3598);
    for (int i = 0; i < 4; ++i)
        memcpy(data + 0x3648 + 72*i, &j.img_comp[i], 40);
    memcpy(data + 0x3768, (unsigned char *)&j + offsetof(jpeg, code_buffer), 44);
    return value;
}
