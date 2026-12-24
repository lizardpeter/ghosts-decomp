// gfx_d3d/r_font.cpp, enhanced (P0120, B0182): text as sharp as the screen.
//
// The game has its fonts at one size, for about 1080 lines, in one texture (fonts/gamefonts_pc), and stretches them. Its
// texels are kept as it loads (Load_Texture), and before the next frame (SCR_UpdateScreen) the texture is made again from
// the letters' outlines (font_outlines.cpp), at twice the size the screen shows it at. The texture coordinates stay, so
// nothing that measures or draws text changes. The second mip is the screen's own size, which the sampler picks for text
// at its normal size; text drawn larger has the first to draw from, and smaller text the smaller ones.
//
// The letters are white and only their coverage counts. The controllers' buttons are glyphs too (below the space), and
// are pictures: they keep the game's colours, enlarged.
#include "enhanced/block_texture.h"
#include "enhanced/font_outlines.h"
#include "enhanced/font_texture.h"
#include "database/xasset_type.h"
#include "gfx_d3d/r_font.h"
#include "gfx_d3d/r_image.h"
#include "gfx_d3d/r_init.h"
#include "gfx_d3d/r_material.h"
#include "qcommon/qcommon.h"

#include <stdlib.h>
#include <string.h>
#include <windows.h>


XAssetHeader DB_FindXAssetHeader(XAssetType type, const char *name, int allowCreateDefault);  // database/db_registry.cpp

extern "C" {
HANDLE CreateThread(void *lpThreadAttributes, unsigned long long dwStackSize, LPTHREAD_START_ROUTINE lpStartAddress,
                    void *lpParameter, DWORD dwCreationFlags, DWORD *lpThreadId);
DWORD WaitForSingleObject(HANDLE hHandle, DWORD dwMilliseconds);
int CloseHandle(HANDLE hObject);
unsigned GetModuleFileNameA(void *module, char *name, unsigned size);
int ReadFile(HANDLE, void *, unsigned int, unsigned int *, void *);
__declspec(dllimport) HANDLE CreateFileA(const char *, unsigned int, unsigned int, void *, unsigned int, unsigned int, void *);
}
void R_SyncRenderThread();
void Image_Release(GfxImage *image);

namespace {
const int MAX_LEVELS = 16, HELPERS = 7, MAX_SIDE = 8192;
const int MADE_FOR = 1080;              // the lines the game's texture is sharp at
const int MOST_FILE_BYTES = 4 << 20;
const unsigned FIRST_LETTER = ' ', DELETE_CODE = 0x7F;

// The typeface's files, in `fonts` next to the exe (assets/fonts, docs/fonts.md); any may be missing
const char *const FILES[] = {"eurostile-regular.ttf", "eurostile-medium.ttf", "eurostile-bold.ttf",
                             "eurostile-extended.ttf", "hud-digits-40.ttf", "hud-digits-30.ttf", "hud-digits-25.ttf",
                             "hud-digits-20.ttf"};
const int FILE_COUNT = sizeof(FILES) / sizeof(FILES[0]);
static_assert(FILE_COUNT <= MAX_FONT_FILES);

struct FontTexture
{
	int width, height;      // as the game has it
	unsigned char *texels;  // RGBA
	const Font_s *fonts[MAX_ATLAS_FONTS];
	int fontCount;
	int drawnFonts, drawnLines;  // what the texture was made for; 0: the game's own
};
FontTexture s_texture;

struct ParallelJob
{
	void (*job)(void *data, int index);
	void *data;
	int count;
	volatile long next;
};

void RunJobs(ParallelJob *work)
{
	for (long i; (i = __atomic_fetch_add(&work->next, 1, __ATOMIC_RELAXED)) < work->count;)
		work->job(work->data, (int)i);
}

DWORD JobThread(void *data)
{
	RunJobs((ParallelJob *)data);
	return 0;
}

void ParallelFor(void (*job)(void *data, int index), void *data, int count)
{
	ParallelJob work = {job, data, count, 0};
	HANDLE threads[HELPERS];
	int started = 0;
	while (started < HELPERS && started + 1 < count)
	{
		threads[started] = CreateThread(nullptr, 0, JobThread, &work, 0, nullptr);
		if (!threads[started])
			break;
		++started;
	}
	RunJobs(&work);
	for (int i = 0; i < started; ++i)
	{
		WaitForSingleObject(threads[i], 0xFFFFFFFF);
		CloseHandle(threads[i]);
	}
}

bool IsFontImage(const GfxImage *image)
{
	// its name is the material's or, in some zones, without the folder
	const char *const name = image->name;
	return name && (!I_stricmp(name, "gamefonts_pc") || !I_stricmp(name, "fonts/gamefonts_pc"));
}

GfxImage *FontImage(const Font_s *font)
{
	const Material *const material = font->material;
	return material && material->textureCount ? material->textureTable[0].u.image : nullptr;
}

// Half of a level, each texel the average of the four it stands for
void HalveLevel(const unsigned char *from, int w, int h, unsigned char *to)
{
	const int hw = w > 1 ? w / 2 : 1, hh = h > 1 ? h / 2 : 1;
	for (int y = 0; y < hh; ++y)
	{
		const unsigned char *const above = from + (h > 1 ? 2 * y : 0) * w, *const below = from + (h > 1 ? 2 * y + 1 : 0) * w;
		for (int x = 0; x < hw; ++x)
		{
			const int x0 = w > 1 ? 2 * x : 0, x1 = w > 1 ? 2 * x + 1 : 0;
			to[y * hw + x] = (unsigned char)((above[x0] + above[x1] + below[x0] + below[x1] + 2) >> 2);
		}
	}
}

struct EncodeJob
{
	const FontTexture *texture;
	const unsigned char *pictures;  // a byte per block of the game's texture: a button is in it
	const unsigned char *cover;     // the level's
	int width, height;
	unsigned char *blocks;
};

// The game's colour at a place of its texture, between its texels
void ColourAt(const FontTexture *t, float x, float y, unsigned char *out)
{
	x = x < 0.5f ? 0.0f : x - 0.5f;
	y = y < 0.5f ? 0.0f : y - 0.5f;
	const int x0 = (int)x < t->width - 1 ? (int)x : t->width - 2, y0 = (int)y < t->height - 1 ? (int)y : t->height - 2;
	const float fx = x - (float)x0, fy = y - (float)y0;
	const unsigned char *const at = t->texels + 4 * (y0 * t->width + x0);
	const int row = 4 * t->width;
	for (int c = 0; c < 3; ++c)
	{
		const float top = (float)at[c] * (1.0f - fx) + (float)at[4 + c] * fx;
		const float bottom = (float)at[row + c] * (1.0f - fx) + (float)at[row + 4 + c] * fx;
		const float v = top * (1.0f - fy) + bottom * fy + 0.5f;
		out[c] = (unsigned char)(v > 255.0f ? 255.0f : v);
	}
}

void EncodeRow(void *data, int index)
{
	const EncodeJob *const e = (const EncodeJob *)data;
	const FontTexture *const t = e->texture;
	const int across = (e->width + 3) / 4;
	const float stepX = (float)t->width / (float)e->width, stepY = (float)t->height / (float)e->height;
	for (int b = 0; b < across; ++b)
	{
		unsigned char alpha[16], colours[16][3];
		const int blockX = (int)(((float)(4 * b) + 2.0f) * stepX) / 4, blockY = (int)(((float)(4 * index) + 2.0f) * stepY) / 4;
		const int perRow = t->width / 4, rows = t->height / 4;
		const bool picture = blockX < perRow && blockY < rows && e->pictures[blockY * perRow + blockX];
		for (int i = 0; i < 16; ++i)
		{
			const int x = 4 * b + i % 4, y = 4 * index + i / 4;
			const int cx = x < e->width ? x : e->width - 1, cy = y < e->height ? y : e->height - 1;
			alpha[i] = e->cover[cy * e->width + cx];
			if (picture)
				ColourAt(t, ((float)cx + 0.5f) * stepX, ((float)cy + 0.5f) * stepY, colours[i]);
		}
		EncodeBC3(alpha, picture ? colours : nullptr, e->blocks + 16 * (index * across + b));
	}
}

// Marks the blocks of the game's texture the buttons are in, and those next to them
void FindPictures(const FontTexture *t, unsigned char *pictures)
{
	const int perRow = t->width / 4, rows = t->height / 4;
	for (int f = 0; f < t->fontCount; ++f)
		for (int i = 0; i < t->fonts[f]->glyphCount; ++i)
		{
			const Glyph *const g = &t->fonts[f]->glyphs[i];
			if ((g->letter >= FIRST_LETTER && g->letter != DELETE_CODE) || !g->pixelWidth || !g->pixelHeight)
				continue;
			const int x0 = (int)(g->s0 * (float)t->width + 0.5f), x1 = (int)(g->s1 * (float)t->width + 0.5f);
			const int y0 = (int)(g->t0 * (float)t->height + 0.5f), y1 = (int)(g->t1 * (float)t->height + 0.5f);
			for (int y = y0 / 4; y <= (y1 - 1) / 4 && y < rows; ++y)
				for (int x = x0 / 4; x <= (x1 - 1) / 4 && x < perRow; ++x)
					if (x >= 0 && y >= 0)
						pictures[y * perRow + x] = 1;
		}
}

// The files at hand, one after the other in `room`
int ReadFiles(unsigned char *room, FontFile *files)
{
	char path[512 + 64];
	unsigned folder = GetModuleFileNameA(nullptr, path, 512);
	if (!room || !folder || folder >= 512)
		return 0;
	while (folder && path[folder - 1] != '\\' && path[folder - 1] != '/')
		--folder;
	int count = 0;
	for (int i = 0; i < FILE_COUNT; ++i)
	{
		I_strncpyz(path + folder, "fonts\\", 64);
		I_strncpyz(path + folder + 6, FILES[i], 58);
		HANDLE file = CreateFileA(path, 0x80000000, 1, nullptr, 3, 0, nullptr);  // GENERIC_READ, share read, OPEN_EXISTING
		if (file == (HANDLE)-1)
			continue;
		unsigned got = 0;
		unsigned char *const bytes = room + (__SIZE_TYPE__)count * MOST_FILE_BYTES;
		if (ReadFile(file, bytes, MOST_FILE_BYTES, &got, nullptr) && got && got < MOST_FILE_BYTES)
			files[count++] = {bytes, got};
		CloseHandle(file);
	}
	return count;
}

// The texture for a screen of `lines` lines, in place of the image's. The render thread is idle.
void MakeTexture(GfxImage *image, int lines)
{
	const FontTexture *const t = &s_texture;
	int height = 2 * t->height * lines / MADE_FOR;
	height = height > MAX_SIDE ? MAX_SIDE : height;
	const int width = (t->width * height / t->height + 2) & ~3;
	height = (height + 2) & ~3;
	const __SIZE_TYPE__ texels = (__SIZE_TYPE__)width * (__SIZE_TYPE__)height, own = (__SIZE_TYPE__)t->width * (__SIZE_TYPE__)t->height;
	// coverage, half of it again for the smaller levels, the game's own coverage, and which of its blocks are pictures
	unsigned char *const cover = (unsigned char *)malloc(texels + texels / 2 + 64 + own + own / 16);
	unsigned char *const blocks = (unsigned char *)malloc(texels + texels / 2 + 4096);
	unsigned char *const fileRoom = (unsigned char *)malloc((__SIZE_TYPE__)FILE_COUNT * MOST_FILE_BYTES);
	if (cover && blocks)
	{
		unsigned char *const original = cover + texels + texels / 2 + 64, *const pictures = original + own;
		for (__SIZE_TYPE__ i = 0; i < own; ++i)
			original[i] = t->texels[4 * i + 3];
		memset(pictures, 0, own / 16);
		FindPictures(t, pictures);
		FontFile files[FILE_COUNT];
		const int fileCount = ReadFiles(fileRoom, files);
		if (DrawFontAtlas(original, t->width, t->height, t->fonts, t->fontCount, cover, width, height, ParallelFor, files, fileCount))
		{
			D3D11_SUBRESOURCE_DATA data[MAX_LEVELS];
			unsigned char *level = cover, *out = blocks;
			int w = width, h = height, levels = 0;
			for (;;)
			{
				EncodeJob e = {t, pictures, level, w, h, out};
				const int across = (w + 3) / 4, down = (h + 3) / 4;
				ParallelFor(EncodeRow, &e, down);
				data[levels].pSysMem = out;
				data[levels].SysMemPitch = (unsigned)across * 16;
				data[levels++].SysMemSlicePitch = (unsigned)(across * down) * 16;
				out += (__SIZE_TYPE__)(across * down) * 16;
				if ((w == 1 && h == 1) || levels == MAX_LEVELS)
					break;
				unsigned char *const next = level + (__SIZE_TYPE__)w * (__SIZE_TYPE__)h;
				HalveLevel(level, w, h, next);
				level = next;
				w = w > 1 ? w / 2 : 1;
				h = h > 1 ? h / 2 : 1;
			}
			Image_Release(image);
			Image_Create2DTexture_PC(image, (unsigned short)width, (unsigned short)height, levels, 0, DXGI_FORMAT_BC3_UNORM, data);
			// the image keeps the size the game knows it by
			image->width = (unsigned short)t->width;
			image->height = (unsigned short)t->height;
		}
	}
	free(fileRoom);
	free(blocks);
	free(cover);
}
}

void R_KeepFontImage(const GfxImage *image, const void *data)
{
	if (!data || image->format != DXGI_FORMAT_BC3_UNORM || image->mapType != MAPTYPE_2D || image->width % 4 || image->height % 4 ||
	    image->width < 4 || image->height < 4 || !IsFontImage(image))
		return;
	unsigned char *const texels = (unsigned char *)malloc((__SIZE_TYPE__)4 * image->width * image->height);
	if (!texels)
		return;
	DecodeBC3((const unsigned char *)data, image->width, image->height, texels);
	free(s_texture.texels);
	memset(&s_texture, 0, sizeof(s_texture));
	s_texture.width = image->width;
	s_texture.height = image->height;
	s_texture.texels = texels;
}

// Store 140629C70 (faithful: src/gfx_d3d/r_font.cpp). The font is remembered for its texture.
Font_s *R_RegisterFont(const char *fontName, int imageTrack)
{
	const XAssetHeader header = DB_FindXAssetHeader(ASSET_TYPE_FONT, fontName, imageTrack != 10);
	Font_s *const font = *(Font_s *const *)&header;
	if (!font || !s_texture.texels || font->glyphCount <= 0)
		return font;
	const GfxImage *const image = FontImage(font);
	if (!image || !IsFontImage(image))
		return font;
	for (int i = 0; i < s_texture.fontCount; ++i)
		if (s_texture.fonts[i] == font)
			return font;
	if (s_texture.fontCount < MAX_ATLAS_FONTS)
		s_texture.fonts[s_texture.fontCount++] = font;
	return font;
}

void R_UpdateFontTexture()
{
	FontTexture *const t = &s_texture;
	const int lines = vidConfig.displayHeight;
	if (!t->fontCount || lines <= 0 || (t->drawnFonts == t->fontCount && t->drawnLines == lines) || !Sys_IsMainThread())
		return;
	GfxImage *const image = FontImage(t->fonts[0]);
	t->drawnFonts = t->fontCount;
	t->drawnLines = lines;
	if (!image || !image->texture.basemap.resource)
		return;
	R_SyncRenderThread();
	MakeTexture(image, lines);
}
