// Pictures downloaded for the menus, enhanced (P0067, B0135 to B0138): libjpeg-turbo 3.2.2 instead of the exe's
// stb_image 1.x.
//
// 140514F40 (src/ui/ui_playlists.cpp, enhanced/gfx_vk/ui_playlists.cpp) draws a JPEG into a named image: it asks for the
// size (140699D30), refuses what is larger than the image, lends the decoder memory (14069A6E0), has it decode into a
// cleared copy of the texture (14069A620) and takes the memory back (140699D10). It is the only user. The decoder knows
// the texture through two functions it is given: 140514F30 makes an offset from a pixel's place (y * pitch + x * 4), and
// 140514A60 stores red, green, blue and 255 there. Neither does anything else, so the rows are written directly.
//
// The two functions of the lent memory stay the exe's: they note where it is, and nothing reads that any more.
extern "C" {
// external/config/libjpeg-turbo-3.2.2/iw6_jpeg.c
int iw6_jpeg_size(const unsigned char *data, unsigned int length, int *width, int *height, int *components);
int iw6_jpeg_decode(const unsigned char *data, unsigned int length, unsigned char *out, int width, int height,
                    unsigned int pitch, int left);
}

// Store 140699D30 (name unknown): the picture's size and number of planes, or 0. Progressive files too, which the
// original refuses
int sub_140699D30(const void *data, int dataSize, int *width, int *height, int *components)
{
	int size[3];
	if (!data || dataSize <= 0 ||
	    !iw6_jpeg_size(static_cast<const unsigned char *>(data), dataSize, &size[0], &size[1], &size[2]))
		return 0;
	if (width)
		*width = size[0];
	if (height)
		*height = size[1];
	if (components)
		*components = size[2];
	return 1;
}

// Store 14069A620 (name unknown): the picture at (destX, destY) of dest, which is destWidth x destHeight pixels of 4
// bytes, rows destPitch apart. Returns dest, or null with nothing written.
//
// destX is the caller's: half of what is left beside the picture when it has the image's height share. For a picture
// wider than the image's shape that is less than 0, and the original then writes 4 GB past the texture (B0135). There is
// nothing to center then: the picture starts at the left edge.
void *sub_14069A620(const void *data, int dataSize, void *dest, int destWidth, int destHeight, int destX, int destY,
                    int bytesPerPixel, unsigned int destPitch, int, int, void (*)(), void (*)())
{
	if (!data || dataSize <= 0 || !dest || bytesPerPixel != 4 || destWidth <= 0 || destHeight <= 0 || destY < 0 ||
	    destY >= destHeight || destPitch / 4 < static_cast<unsigned int>(destWidth))
		return nullptr;
	const int left = destX < 0 ? 0 : destX;
	if (left >= destWidth || !iw6_jpeg_decode(static_cast<const unsigned char *>(data), dataSize,
	                                          static_cast<unsigned char *>(dest) +
	                                              static_cast<unsigned long long>(destY) * destPitch,
	                                          destWidth, destHeight - destY, destPitch, left))
		return nullptr;
	return dest;
}
