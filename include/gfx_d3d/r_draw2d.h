// gfx_d3d/r_rendercmds.cpp: drawing in 2D.
#pragma once

// The 2D front end: what these add to the frame's command list, RB_ExecuteRenderCommands draws after the scene. Colors are
// four floats (null is white). A list with no room left drops the command.
struct Font_s;
struct Material;
struct GfxCmdHeader
{
	unsigned short id;         // GfxRenderCommand
	unsigned short byteCount;  // the command's, a multiple of 4
};
struct GfxCmdArray
{
	unsigned char *cmds;
	unsigned long long usedTotal;
	unsigned long long usedCritical;  // by the commands below 9, for which the last 0x2000 bytes are kept
	GfxCmdHeader *lastCmd;
};
#define RC_STRETCH_PIC 9
#define RC_DRAW_TEXT_2D 0x11
#define RC_PROJECTION_SET 0x19

struct GfxCmdStretchPic  // 0x38
{
	GfxCmdHeader header;
	const Material *material;
	float x, y, w, h;
	float s0, t0, s1, t1;
	unsigned char color[4];
};
static_assert(sizeof(GfxCmdStretchPic) == 0x38, "GfxCmdStretchPic");

struct GfxCmdDrawText2D  // the text follows
{
	GfxCmdHeader header;
	float x;
	float y;
	float rotation;
	Font_s *font;
	float xScale;
	float yScale;
	unsigned char color[4];
	int maxChars;
	int renderFlags;
	int cursorPos;
	char cursorLetter;
	unsigned char glowAndEffects[0x5C - 0x31];  // what the glowing and typed texts' commands fill
	char text[4];
};
static_assert(__builtin_offsetof(GfxCmdDrawText2D, font) == 0x10, "GfxCmdDrawText2D");
static_assert(__builtin_offsetof(GfxCmdDrawText2D, text) == 0x5C, "GfxCmdDrawText2D");

void R_AddCmdProjectionSet2D();
void R_AddCmdDrawStretchPic(float x, float y, float w, float h, float s0, float t0, float s1, float t1,
                            const float *const color, Material *material);
void R_AddCmdDrawText(const char *text, int maxChars, Font_s *font, float x, float y, float xScale, float yScale,
                      float rotation, const float *const color, int style);
void R_AddCmdDrawTextWithCursor(const char *text, int maxChars, Font_s *font, float x, float y, float xScale, float yScale,
                                float rotation, const float *const color, int style, int cursorPos, char cursor);
void R_ConvertColorToBytes(const float *const colorFloat, unsigned char *const colorBytes);  // gfx_d3d/r_utils.cpp
