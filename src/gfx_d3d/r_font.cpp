// gfx_d3d/r_font.cpp: bitmap fonts: finding a font, its glyphs, and measuring and wrapping text.
//
// Reconstructed from the Microsoft Store build (iw6mp64_MSStore_ship), tagged with Store addresses; names, prototypes and
// line numbers are the PS4 server's (iw6_ds_ps4, PDB) and, for what the server lacks, the 360 client's (x360_mp_0909).
//
// A font is a list of glyphs in one texture, made for one size in pixels (Font_s::pixelHeight). Letters 0x20 to 0x7F are at
// their own index; the rest follow, sorted by letter. Text is UTF-8 with escapes: ^0 to ^; changes the color, ^\1 and ^\2
// (flipped) draw a picture: a width and a height byte, 16 for none and 32 more for each font height, then the length of the
// material's name and the name.

#include <ctype.h>

#include "database/xasset_type.h"
#include "gfx_d3d/r_font.h"

union XAssetHeader
{
	void *data;
	Font_s *font;
};
XAssetHeader DB_FindXAssetHeader(XAssetType type, const char *name, int allowCreateDefault);  // database/db_registry.cpp

int RandWithSeed(int *seed);  // universal/com_math.cpp
unsigned int SEH_ReadCharFromString(const char **text);

static bool R_IsColorEscape(const char *text)
{
	return text && *text >= '0' && *text <= ';';
}

static bool R_IsMaterialEscape(const char *text)
{
	return *text == 1 || *text == 2;
}

static int R_MaterialEscapeWidth(const char *text, const Font_s *font)
{
	return ((text[1] - 16) * font->pixelHeight + 16) / 32;
}

// Store 140629B80, gfx_d3d/r_font.cpp:35. A letter the font lacks is '.'.
const Glyph *R_GetCharacterGlyph(Font_s *font, unsigned int letter)
{
	if (letter >= 0x20 && letter < 0x80)
		return &font->glyphs[letter - 0x20];

	int bottom = 0x60;
	int top = font->glyphCount - 1;
	while (bottom <= top)
	{
		const int mid = (bottom + top) / 2;
		if (font->glyphs[mid].letter == letter)
			return &font->glyphs[mid];
		if (font->glyphs[mid].letter < letter)
			bottom = mid + 1;
		else
			top = mid - 1;
	}
	return &font->glyphs['.' - 0x20];
}

// Store 140629C20, gfx_d3d/r_font.cpp:84 (360 client)
bool R_IsSpace(unsigned int letter)
{
	return letter == '\t' || letter == '\n' || letter == '\r' || letter == ' ' || letter == 0xA0
	    || (letter >= 0x2000 && letter <= 0x200B);
}

// Store 140629740, gfx_d3d/r_font.cpp:102. -1, and 0 bytes, for what isn't UTF-8 (the bytes after the first aren't checked,
// but overlong forms and surrogates are refused).
int GetGlyphFromUTF8(const unsigned char *input, int *charsUsed)
{
	*charsUsed = 0;
	const unsigned int c = input[0];
	if (c < 0x80)
	{
		*charsUsed = 1;
		return c;
	}
	if ((c & 0xE0) == 0xC0)
	{
		const unsigned int letter = (c & 0x1F) << 6 | (input[1] & 0x7F);
		if (letter >= 0x80)
		{
			*charsUsed = 2;
			return letter;
		}
	}
	else if ((c & 0xF0) == 0xE0)
	{
		const unsigned int letter = ((c & 0xF) << 6 | (input[1] & 0x7F)) << 6 | (input[2] & 0x7F);
		if ((letter >= 0x800 && letter < 0xD800) || letter >= 0xE000)
		{
			*charsUsed = 3;
			return letter;
		}
	}
	else if ((c & 0xF8) == 0xF0)
	{
		const unsigned int letter =
			(((c & 7) << 6 | (input[1] & 0x7F)) << 6 | (input[2] & 0x7F)) << 6 | (input[3] & 0x7F);
		if (letter >= 0x10000 && letter < 0x10FFFF)
		{
			*charsUsed = 4;
			return letter;
		}
	}
	return -1;
}

// Store 140629B40, gfx_d3d/r_font.cpp:228. What a letter shows while text decays.
unsigned int R_FontGetRandomLetter(int seed)
{
	static const char MYRANDOMCHARS[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz1234567890";
	return MYRANDOMCHARS[(unsigned int)RandWithSeed(&seed) % 62];
}

// Store 140629C70, gfx_d3d/r_font.cpp:303 (360 client). imageTrack 10: no default font for a missing one.
Font_s *R_RegisterFont(const char *fontName, int imageTrack)
{
	return DB_FindXAssetHeader(ASSET_TYPE_FONT, fontName, imageTrack != 10).font;
}

// Store 140629C50, gfx_d3d/r_font.cpp:329. Text sizes are for a font 48 pixels high.
float R_NormalizedTextScale(Font_s *font, float scale)
{
	return scale * 48.0f / (float)font->pixelHeight;
}

// Store 140629F50, gfx_d3d/r_font.cpp:343. The width of the widest line, in the font's pixels. A picture's escape is measured
// as if its bytes were letters.
int R_TextWidth(const char *text, int maxChars, Font_s *font)
{
	int width = 0;
	int maxWidth = 0;
	if (maxChars <= 0)
		maxChars = 0x7FFFFFFF;
	int count = 0;
	while (*text && count < maxChars)
	{
		const unsigned int letter = SEH_ReadCharFromString(&text);
		if (letter == '\r' || letter == '\n')
		{
			width = 0;
		}
		else if (letter == '^' && R_IsColorEscape(text))
		{
			text++;
		}
		else if (letter != 0x1E && letter != 0x1F)
		{
			width += R_GetCharacterGlyph(font, letter)->dx;
			if (width > maxWidth)
				maxWidth = width;
			count++;
		}
	}
	return maxWidth;
}

// Store 140629C90, gfx_d3d/r_font.cpp
int R_TextHeight(Font_s *font)
{
	return font->pixelHeight;
}

// Store 140629DC0, gfx_d3d/r_font.cpp:401. Where a line of text must break: at the last space or picture before the width
// (or the buffer) runs out, else where the buffer does; after a line end; or at the text's end.
const char *R_TextLineWrapPosition(const char *text, int bufferSize, int maxWidth, Font_s *font, float scale)
{
	if (bufferSize <= 0)
		bufferSize = 0x7FFFFFFF;

	const char *start = text;
	const char *wrapPosition = 0;
	const char *lastChar = 0;
	int width = 0;
	while (*text)
	{
		lastChar = text;
		const unsigned int letter = SEH_ReadCharFromString(&text);
		if (letter == '\r')
		{
			width = 0;
			continue;
		}
		if (letter == '\n')
			return text;
		if (letter == '^' && R_IsColorEscape(text))
		{
			text++;
		}
		else if (letter == '^' && R_IsMaterialEscape(text))
		{
			if (font)
				width += R_MaterialEscapeWidth(text, font);
			if (lastChar != start)
				wrapPosition = lastChar;
			text += text[3] + 4;
		}
		else
		{
			if (font)
				width += R_GetCharacterGlyph(font, letter)->dx;
			if (lastChar != start && letter < 256 && isspace(letter))
				wrapPosition = lastChar;
		}
		if (wrapPosition && (float)width * scale > (float)maxWidth)
			return wrapPosition;
		if (text - start > bufferSize)
			return wrapPosition ? wrapPosition : lastChar;
	}
	if (text - start == bufferSize)
		return wrapPosition ? wrapPosition : lastChar;
	return text;
}

// Store 140629CA0, gfx_d3d/r_font.cpp:464 (360 client). Where the width runs out, between any two letters, or at a line end;
// `numChars` is how many letters fit.
const char *R_TextLineBreakPosition(const char *text, int maxWidth, Font_s *font, float scale, int *numChars)
{
	int width = 0;
	*numChars = 0;
	while (*text)
	{
		const char *lastChar = text;
		const unsigned int letter = SEH_ReadCharFromString(&text);
		if (letter == '\n' || letter == '\r')
			break;
		if (letter == '^' && R_IsColorEscape(text))
		{
			text++;
			continue;
		}
		if (letter == '^' && R_IsMaterialEscape(text))
		{
			width += R_MaterialEscapeWidth(text, font);
			text += text[3] + 4;
		}
		else
		{
			width += R_GetCharacterGlyph(font, letter)->dx;
		}
		if ((float)width * scale > (float)maxWidth)
			return lastChar;
		++*numChars;
	}
	return text;
}
