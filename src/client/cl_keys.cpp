// client/cl_keys.cpp
//
// Reconstructed from the PS4 dedicated server (iw6_ds_ps4, PDB iw6mp64_dh_server_orbis, changelist 715098), which
// keeps the binding and key-state half of this file; the key-event half is client-only and comes from the
// Microsoft Store build (iw6mp64_MSStore_ship), tagged with Store addresses: CL_KeyEvent and CL_CharEvent, named and
// placed after Black Ops' (server PDB, client/cl_keys.cpp:2219 and 2759; IW6 line numbers unknown). Functions appear in
// original line order; each is tagged with its address in that build and its original line.

#include <ctype.h>
#include <string.h>
#include <windows.h>

#include <iw6_static.h>

#include "client/client.h"
#include "client/screen_placement.h"
#include "gfx_d3d/r_font.h"
#include "qcommon/cmd.h"
#include "qcommon/dvar.h"
#include "qcommon/qcommon.h"

#define IW6_SOURCE "client/cl_keys.cpp"

// Elsewhere in the client (Store build; docs/input.md, "The key path")
extern const dvar_t *cl_bypassMouseInput;      // client_mp/cl_main_mp.cpp
extern bool unk_14416A0F9[1];                  // per local client: Escape in game opens the main menu, not the in-game one (name unknown)
void Message_Key(LocalClientNum_t localClientNum, int key);
bool Field_CharEvent(LocalClientNum_t localClientNum, const ScreenPlacement *scrPlace, field_t *edit, int ch);
Font_s *UI_GetFontHandle(const ScreenPlacement *scrPlace, int fontEnum, float scale);  // ui_mp/ui_main_mp.cpp
float ScrPlace_HiResGetScaleX();
float ScrPlace_HiResGetScaleY();
void CL_DrawTextWithCursor(const ScreenPlacement *scrPlace, const char *text, int maxChars, Font_s *font, float x, float y,
                           int horzAlign, int vertAlign, float xScale, float yScale, const float *const color, int style,
                           int cursorPos, char cursor);                                // client_mp/cl_main_mp.cpp
int SEH_PrintStrlen(const char *string);                                // stringed/stringed_hooks.cpp
char *Sys_GetClipboardData();                                            // win32/win_main.cpp
extern "C" void free(void *ptr);
void Field_Clear(field_t *edit);                                         // qcommon/common.cpp
void Com_sprintf(char *dest, int size, const char *fmt, ...);
void CL_AddReliableCommand(LocalClientNum_t localClientNum, const char *cmd);
extern const dvar_t *cl_textChatEnabled;                                // client_mp/cl_main_mp.cpp
extern const float colorWhite[4];
const ScreenPlacement *sub_140344A20(LocalClientNum_t localClientNum);  // the placement the chat line is drawn with
void CL_StopLogoOrCinematic(LocalClientNum_t localClientNum);           // client_mp/cl_main_mp.cpp, Store 140316A40
int UI_SetActiveMenu(LocalClientNum_t localClientNum, int menu);         // ui_mp/ui_main_mp.cpp
int sub_140527D90(LocalClientNum_t localClientNum);                     // the menu Escape opens while disconnected
bool sub_140222E90();                                                   // LUI: always true in the Store build
void sub_140222ED0(LocalClientNum_t localClientNum, int controllerIndex, int key, int down, int keyCatchers);  // LUI key event
void sub_140221EC0(LocalClientNum_t localClientNum, int ch);            // LUI character event
int sub_140503AD0(LocalClientNum_t localClientNum, int key);            // the menu wants this key despite cl_bypassMouseInput
bool CL_IsGamepadEnabled(LocalClientNum_t localClientNum);              // client_mp/cl_input.cpp

// g_bindCommands indices CL_KeyEvent tests (the Store build's table, 1409919F0 + 10 entries: 101 commands)
#define BIND_ATTACK 0x1                     // +attack
#define BIND_ATTACK_AKIMBO_ACCESSIBLE 0x27  // +attack_akimbo_accessible
#define BIND_TALK 0x51                      // +talk; 0x52 -talk
#define BIND_LAST_HELD 0x54                 // bindings up to here come in +/- pairs (odd +, even -)
#define BIND_CHATMODEPUBLIC 0x58
#define BIND_CHATMODETEAM 0x59

// The bindable commands; a key's binding is an index into this table (0 = unbound). File static.
IW6_STATIC const char *g_bindCommands[45] IW6_AT("", "g_bindCommands");

// ==== text fields: the chat line, the menus' edit boxes, and in the enhanced build the console's input line ====
// A character from 0x80 to 0xFF is kept as two bytes, 0xC2 and itself, which the editing treats as one.

#define FIELD_LEAD_BYTE ((char)0xC2)

// Store 14030FB30 (360 client's Field_AdjustScroll, client/cl_keys.cpp:664). Moves the scroll position so the cursor shows, and
// sets how many letters fit the field.
void Field_AdjustScroll(const ScreenPlacement *scrPlace, field_t *edit)
{
	float widthInPixels = (float)edit->widthInPixels;
	float scale = edit->charHeight / 48.0f;
	Font_s *font;
	if (edit->fixedSize)
	{
		const float scaleX = ScrPlace_HiResGetScaleX();
		scale = scale / scaleX * scrPlace->scaleRealToVirtual[0];
		const float scaleY = ScrPlace_HiResGetScaleY();
		widthInPixels = widthInPixels / scaleY * scrPlace->scaleRealToVirtual[1];
		font = cls.consoleFont;
	}
	else
	{
		font = UI_GetFontHandle(scrPlace, 0, scale);
	}
	const float normalizedScale = R_NormalizedTextScale(font, scale);

	if (widthInPixels > (float)R_TextWidth(edit->buffer, 0, font) * normalizedScale)
	{
		edit->scroll = 0;
		edit->drawWidth = SEH_PrintStrlen(edit->buffer);
		return;
	}

	// back while the text from there on still fits
	float width = 0.0f;
	while (width < widthInPixels && edit->scroll > 0)
	{
		width = (float)R_TextWidth(&edit->buffer[edit->scroll - 1], 0, font) * normalizedScale;
		if (width >= widthInPixels)
			break;
		edit->scroll--;
	}

	// one step at a time until the cursor is inside
	float cursorPixel;
	do
	{
		const float scrollWidth = (float)R_TextWidth(&edit->buffer[edit->scroll], 0, font) * normalizedScale;
		const float cursorWidth = (float)R_TextWidth(&edit->buffer[edit->cursor], 0, font) * normalizedScale;
		cursorPixel = scrollWidth - cursorWidth;
		if (cursorPixel < 0.0f)
		{
			if (!edit->scroll)
				cursorPixel = 0.0f;
			else
				edit->scroll--;
		}
		else if (cursorPixel >= widthInPixels)
		{
			edit->scroll++;
		}
	} while (cursorPixel < 0.0f || cursorPixel >= widthInPixels);

	const int len = (int)strlen(&edit->buffer[edit->scroll]);
	edit->drawWidth = edit->cursor - edit->scroll;
	width = 0.0f;
	while (width < widthInPixels && edit->drawWidth < len)
	{
		width = (float)R_TextWidth(&edit->buffer[edit->scroll], edit->drawWidth + 1, font) * normalizedScale;
		if (width < widthInPixels)
			edit->drawWidth++;
	}
}

// Store 14030FF90 (360 client, client/cl_keys.cpp:644, with Field_DrawTextOverride :578 inlined)
void Field_Draw(LocalClientNum_t localClientNum, field_t *edit, int x, int y, int horzAlign, int vertAlign)
{
	char str[1024];

	if (!edit->drawWidth)
		edit->drawWidth = 256;
	I_strncpyz(str, &edit->buffer[edit->scroll], 256 - edit->scroll);

	const int cursorPos = edit->cursor - edit->scroll;
	const int drawLen = edit->drawWidth;
	const ScreenPlacement *scrPlace = ScrPlace_GetActivePlacement(localClientNum);
	const char cursorChar = playerKeys[localClientNum].overstrikeMode ? '_' : '|';
	Font_s *font;
	float xScale = 1.0f;
	float yScale = 1.0f;
	int style = 0;
	if (edit->fixedSize)
	{
		font = cls.consoleFont;
	}
	else
	{
		const float scale = edit->charHeight / 48.0f;
		font = UI_GetFontHandle(scrPlace, 0, scale);
		xScale = R_NormalizedTextScale(font, scale);
		yScale = xScale;
		if (vertAlign == 5)
		{
			xScale = ScrPlace_HiResGetScaleX() * xScale * scrPlace->scaleVirtualToReal[0];
			yScale = ScrPlace_HiResGetScaleY() * yScale * scrPlace->scaleVirtualToReal[1];
		}
		style = 3;
	}
	const int height = R_TextHeight(font);
	CL_DrawTextWithCursor(scrPlace, str, drawLen, font, (float)x, (float)(y + (int)((float)height * yScale)), horzAlign,
	                      vertAlign, xScale, yScale, colorWhite, style, cursorPos, cursorChar);
}

// Store 140310420 (360 client's Field_Paste, client/cl_keys.cpp:741; Field_CharEvent inlined). Types the clipboard's text.
bool Field_Paste(LocalClientNum_t localClientNum, const ScreenPlacement *scrPlace, field_t *edit)
{
	char *cbd = Sys_GetClipboardData();
	if (!cbd)
		return false;
	const int pasteLen = (int)strlen(cbd);
	for (int i = 0; i < pasteLen; i++)
		Field_CharEvent(localClientNum, scrPlace, edit, cbd[i]);
	free(cbd);
	return true;
}

static void Field_NextCharacter(field_t *edit, int len)
{
	if (edit->cursor < len && edit->buffer[edit->cursor] == FIELD_LEAD_BYTE)
		edit->cursor++;
}

static void Field_PreviousCharacter(field_t *edit)
{
	edit->cursor--;
	if (edit->cursor > 0 && edit->buffer[edit->cursor - 1] == FIELD_LEAD_BYTE)
		edit->cursor--;
}

// Store 1403101A0 (360 client's Field_KeyDownEvent, client/cl_keys.cpp:776). True if the text changed: but Delete, which
// changes it, says no.
bool Field_KeyDownEvent(LocalClientNum_t localClientNum, const ScreenPlacement *scrPlace, field_t *edit, int key)
{
	PlayerKeyState *keyState = &playerKeys[localClientNum];
	const int isCtrlDown = keyState->keys[K_CTRL].down;
	const int len = (int)strlen(edit->buffer);
	bool isModified = false;

	if ((key == K_INS || key == K_KP_INS) && keyState->keys[K_SHIFT].down)
	{
		isModified = Field_Paste(localClientNum, scrPlace, edit);
	}
	else if (key == K_DEL)
	{
		if (edit->cursor < len)
		{
			// (the length moved takes the byte after the end along for a two-byte character)
			const int size = edit->buffer[edit->cursor] == FIELD_LEAD_BYTE ? 2 : 1;
			memmove(&edit->buffer[edit->cursor], &edit->buffer[edit->cursor + size], len - edit->cursor);
		}
	}
	else if (key == K_RIGHTARROW)
	{
		Field_NextCharacter(edit, len);
		if (edit->cursor < len)
			edit->cursor++;
		if (isCtrlDown)
		{
			while (edit->cursor < len && isalnum(edit->buffer[edit->cursor]))
			{
				Field_NextCharacter(edit, len);
				edit->cursor++;
			}
			while (edit->cursor < len && !isalnum(edit->buffer[edit->cursor]))
			{
				Field_NextCharacter(edit, len);
				edit->cursor++;
			}
		}
	}
	else if (key == K_LEFTARROW)
	{
		if (edit->cursor > 0)
			Field_PreviousCharacter(edit);
		if (isCtrlDown)
		{
			while (edit->cursor > 0 && isalnum(edit->buffer[edit->cursor - 1]))
				Field_PreviousCharacter(edit);
		}
		if (edit->cursor < edit->scroll)
			edit->scroll = edit->cursor;
	}
	else if (key == K_HOME || (tolower(key) == 'a' && isCtrlDown))
	{
		edit->cursor = 0;
	}
	else if (key == K_END || (tolower(key) == 'e' && isCtrlDown))
	{
		edit->cursor = len;
	}
	else if (key == K_INS)
	{
		keyState->overstrikeMode = !keyState->overstrikeMode;
	}

	if (cls.uiStarted)
		Field_AdjustScroll(scrPlace, edit);
	return isModified;
}

// Store 14030FD40 (360 client's Field_CharEvent, client/cl_keys.cpp:858, with the Store build's own two-byte characters).
// Control characters: 1 (Ctrl+A) to the start, 3 (Ctrl+C) clears, 5 (Ctrl+E) to the end, 8 rubs out, 0x16 (Ctrl+V) pastes.
bool Field_CharEvent(LocalClientNum_t localClientNum, const ScreenPlacement *scrPlace, field_t *edit, int ch)
{
	int len = (int)strlen(edit->buffer);
	bool isModified;

	switch (ch)
	{
	case 'v' - 'a' + 1:
		isModified = Field_Paste(localClientNum, scrPlace, edit);
		break;
	case 'c' - 'a' + 1:
		Field_Clear(edit);
		isModified = true;
		break;
	case 'h' - 'a' + 1:
		isModified = edit->cursor > 0;
		if (isModified)
		{
			const int size = edit->cursor > 1 && edit->buffer[edit->cursor - 2] == FIELD_LEAD_BYTE ? 2 : 1;
			memmove(&edit->buffer[edit->cursor - size], &edit->buffer[edit->cursor], len + 1 - edit->cursor);
			edit->cursor -= size;
		}
		break;
	case 'a' - 'a' + 1:
		edit->cursor = 0;
		edit->scroll = 0;
		return false;
	case 'e' - 'a' + 1:
		edit->cursor = len;
		isModified = false;
		break;
	default:
	{
		if (ch < ' ' || ch > 0xFF)
			return false;
		const int overstrike = playerKeys[localClientNum].overstrikeMode;
		if (overstrike && edit->cursor == 255)
			return false;
		const bool isTwoBytes = (ch >> 7) & 1;
		if (len >= (overstrike ? 256 : 255) - isTwoBytes)
			return false;

		if (overstrike && edit->buffer[edit->cursor] == FIELD_LEAD_BYTE)
		{
			// over a two-byte character
			if (isTwoBytes)
			{
				edit->cursor++;
			}
			else
			{
				memmove(&edit->buffer[edit->cursor], &edit->buffer[edit->cursor + 1], len - edit->cursor);
				len--;
			}
			edit->buffer[edit->cursor] = (char)ch;
		}
		else
		{
			if (isTwoBytes)
			{
				// (moves the text without its end)
				memmove(&edit->buffer[edit->cursor + 1], &edit->buffer[edit->cursor], len - edit->cursor);
				edit->buffer[edit->cursor] = FIELD_LEAD_BYTE;
				edit->cursor++;
			}
			if (!overstrike)
				memmove(&edit->buffer[edit->cursor + 1], &edit->buffer[edit->cursor], len + 1 - edit->cursor);
			edit->buffer[edit->cursor] = (char)ch;
		}
		edit->cursor++;
		if (edit->cursor == len + 1)
			edit->buffer[edit->cursor] = 0;
		isModified = true;
		break;
	}
	}
	Field_AdjustScroll(scrPlace, edit);
	return isModified;
}

// Store 140311190 (Black Ops' and the 360 client's Message_Key, client/cl_keys.cpp:1553 on the 360). The chat line's keys.
void Message_Key(LocalClientNum_t localClientNum, int key)
{
	PlayerKeyState *keyState = &playerKeys[localClientNum];
	char buffer[1024];

	if (cl_textChatEnabled->current.enabled && key != K_ESCAPE)
	{
		if (key != K_ENTER && key != K_KP_ENTER)
		{
			Field_KeyDownEvent(localClientNum, sub_140344A20(localClientNum), &keyState->chatField, key);
			return;
		}
		if (keyState->chatField.buffer[0] && clientUIActives[0].connectionState == CA_ACTIVE)
		{
			Com_sprintf(buffer, sizeof(buffer), keyState->chat_team ? "say_team \"\x1f%s\"\n" : "say \"\x1f%s\"\n",
			            keyState->chatField.buffer);
			CL_AddReliableCommand(localClientNum, buffer);
		}
	}
	clientUIActives[0].keyCatchers &= ~KEYCATCH_MESSAGE;
	Field_Clear(&keyState->chatField);
}

// 1400AD210  client/cl_keys.cpp:1697
int Key_GetOverstrikeMode(LocalClientNum_t localClientNum)
{
	return playerKeys[localClientNum].overstrikeMode;
}

// 1400AD4B0  client/cl_keys.cpp:1703
void Key_SetOverstrikeMode(LocalClientNum_t localClientNum, int state)
{
	playerKeys[localClientNum].overstrikeMode = state;
}

// 1400AD240  client/cl_keys.cpp:1709
int Key_IsDown(LocalClientNum_t localClientNum, int keynum)
{
	if (keynum == -1)
		return 0;
	return playerKeys[localClientNum].keys[keynum].down;
}

// 1400AD4F0  client/cl_keys.cpp:1731
int Key_StringToKeynum(const char *str)
{
	if (!str || !str[0])
		return -1;
	if (!str[1])
		return str[0];

	// "0x" followed by two hex digits
	if (str[0] == '0' && str[1] == 'x' && strlen(str) == 4)
	{
		int n1 = str[2];
		if (n1 >= '0' && n1 <= '9')
			n1 -= '0';
		else if (n1 >= 'a' && n1 <= 'f')
			n1 = n1 - 'a' + 10;
		else
			n1 = 0;

		int n2 = str[3];
		if (n2 >= '0' && n2 <= '9')
			n2 -= '0';
		else if (n2 >= 'a' && n2 <= 'f')
			n2 = n2 - 'a' + 10;
		else
			n2 = 0;

		return n1 * 16 + n2;
	}

	for (const keyname_t *kn = keynames; kn->name; kn++)
	{
		if (!I_stricmp(str, kn->name))
			return kn->keynum;
	}
	return -1;
}

// 1400AD270  client/cl_keys.cpp:1792
bool Key_IsValidGamePadChar(const char key)
{
	return (key >= K_FIRSTGAMEPADBUTTON_RANGE_1 && key <= K_LASTGAMEPADBUTTON_RANGE_1)
	    || (key >= K_FIRSTGAMEPADBUTTON_RANGE_2 && key <= K_LASTGAMEPADBUTTON_RANGE_2)
	    || (key >= K_FIRSTGAMEPADBUTTON_RANGE_3 && key <= K_LASTGAMEPADBUTTON_RANGE_3);
}

// 1400AD290  client/cl_keys.cpp:1805
const char *Key_KeynumToString(int keynum, int translate, int gamePadOnly)
{
	IW6_STATIC char tinystr[5] IW6_AT("Key_KeynumToString", "tinystr");

	if (keynum == -1)
		return "<KEY NOT FOUND>";
	if (keynum < 0 || keynum > 255)
		return "<OUT OF RANGE>";

	if (translate && SEH_GetCurrentLanguage() == LANGUAGE_FRENCH && keynum >= '0' && keynum <= '9')
		return frenchNumberKeysMap[keynum - '0'];

	const keyname_t *kn;
	if (keynum > ' ' && keynum < 127 && keynum != '"')
	{
		// printable ascii; ';' has a name of its own, used when not translating
		tinystr[0] = (char)toupper(keynum);
		tinystr[1] = 0;
		if (keynum != ';' || translate)
			return tinystr;
		kn = keynames;
	}
	else if (translate)
	{
		if (gamePadOnly == 1 && Key_IsValidGamePadChar((char)keynum))
		{
			tinystr[0] = (char)keynum;
			tinystr[1] = 0;
			return tinystr;
		}
		kn = keynames_localized;
	}
	else
	{
		kn = keynames;
	}

	for (; kn->name; kn++)
	{
		if (keynum == kn->keynum)
			return kn->name;
	}

	// make a hex string
	const int i = keynum >> 4;
	const int j = keynum & 15;
	tinystr[0] = '0';
	tinystr[1] = 'x';
	tinystr[2] = (char)(i > 9 ? i + 'a' - 10 : i + '0');
	tinystr[3] = (char)(j > 9 ? j + 'a' - 10 : j + '0');
	tinystr[4] = 0;
	return tinystr;
}

// 1400AD440  client/cl_keys.cpp:1898
void Key_SetBinding(LocalClientNum_t localClientNum, int keynum, int binding)
{
	if (keynum == -1)
		return;
	playerKeys[localClientNum].keys[keynum].binding = binding;
	dvar_modifiedFlags |= DVAR_ARCHIVE;
}

// 1400AD000  client/cl_keys.cpp:1929
int Key_GetBindingForCmd(const char *command)
{
	for (int i = 0; i < 45; i++)
	{
		if (!I_stricmp(command, g_bindCommands[i]))
			return i;
	}
	return 0;
}

// 1400ACFE0  client/cl_keys.cpp:1955
int Key_GetBinding(LocalClientNum_t localClientNum, int keynum)
{
	return playerKeys[localClientNum].keys[keynum].binding;
}

// 1400AD120  client/cl_keys.cpp:1963
int Key_GetCommandAssignmentInternal(LocalClientNum_t localClientNum, const char *command, int *const twokeys,
                                     int gamePadOnly)
{
	twokeys[0] = -1;
	twokeys[1] = -1;

	const int bindNum = Key_GetBindingForCmd(command);
	if (!bindNum)
		return 0;

	int count = 0;
	for (int keynum = 0; keynum < 256; keynum++)
	{
		if (gamePadOnly == 1 && !Key_IsValidGamePadChar((char)keynum))
			continue;
		if (playerKeys[localClientNum].keys[keynum].binding == bindNum)
		{
			twokeys[count] = keynum;
			count++;
			if (count == 2)
				return 2;
		}
	}
	return count;
}

// 1400AD060  client/cl_keys.cpp:2030
int Key_GetCommandAssignment(LocalClientNum_t localClientNum, const char *command, int *const twokeys)
{
	twokeys[0] = -1;
	twokeys[1] = -1;

	const int bindNum = Key_GetBindingForCmd(command);
	if (!bindNum)
		return 0;

	int count = 0;
	for (int keynum = 0; keynum < 256; keynum++)
	{
		if (playerKeys[localClientNum].keys[keynum].binding == bindNum)
		{
			twokeys[count] = keynum;
			count++;
			if (count == 2)
				return 2;
		}
	}
	return count;
}

// 1400AD720  client/cl_keys.cpp:2055
void Key_Unbind_f()
{
	if (Cmd_Argc() != 2)
		return;

	const int b = Key_StringToKeynum(Cmd_Argv(1));
	if (b == -1)
		return;
	Key_SetBinding(LOCAL_CLIENT_0, b, 0);
}

// 1400AD790  client/cl_keys.cpp:2076
void Key_Unbindall_f()
{
	for (int i = 0; i < 256; i++)
		Key_SetBinding(LOCAL_CLIENT_0, i, 0);
}

// 1400ACEA0  client/cl_keys.cpp:2092
void Key_Bind_f()
{
	const int c = Cmd_Argc();
	if (c < 2)
		return;

	int b = Key_StringToKeynum(Cmd_Argv(1));
	if (b == -1)
		return;
	b = tolower(b);
	if (c == 2)
		return;

	const int bindNum = Key_GetBindingForCmd(Cmd_Argv(2));
	if (bindNum)
		Key_SetBinding(LOCAL_CLIENT_0, b, bindNum);
}

// 1400AD5F0  client/cl_keys.cpp:2163
void Key_SwapBind_f()
{
	int keys[2];
	int bindings[2];

	if (Cmd_Argc() != 3)
		return;

	for (int i = 0; i < 2; i++)
	{
		keys[i] = Key_StringToKeynum(Cmd_Argv(i + 1));
		if (keys[i] == -1)
			return;
		keys[i] = tolower(keys[i]);
		bindings[i] = Key_GetBinding(LOCAL_CLIENT_0, keys[i]);
		if (!bindings[i])
			return;
	}

	Key_SetBinding(LOCAL_CLIENT_0, keys[0], bindings[1]);
	Key_SetBinding(LOCAL_CLIENT_0, keys[1], bindings[0]);
}

// The Store build has no developer console; what the 360 client does for one at these two places is done by these functions, so
// that enhanced/client/cl_console.cpp can. A key: true if the console took it.
bool CL_ConsoleKeyEvent(LocalClientNum_t localClientNum, int key, int down)
{
	return false;
}

// (360 client, client/cl_keys.cpp)
void CL_ConsoleCharEvent(LocalClientNum_t localClientNum, int key)
{
}

// Store 14030F710 (Black Ops' CL_KeyEvent, client/cl_keys.cpp:2219: lineage). A key or mouse button went down or up
// (Com_EventLoop's SE_KEY, or CL_GamepadButtonEvent for keys that aren't gamepad buttons). Updates the key state,
// then gives the key to the first taker: location selection, Escape, LUI (which sees every key unless the console
// has them), the console, a menu, the chat line, and last the key's binding (CL_ExecBinding). `time` isn't used:
// the button handlers take com_frameTime.
void CL_KeyEvent(LocalClientNum_t localClientNum, int key, int down, unsigned int time)
{
	PlayerKeyState *keyState = &playerKeys[localClientNum];
	if (keyState->keys[K_ALT].down && key == K_F4 && down)
	{
		PostQuitMessage(0);
		return;
	}

	clientUIActive_t *uiGlobals = CL_GetLocalClientUIGlobals(localClientNum);
	KeyState *keys = &keyState->keys[key];
	const int prevDown = keys->down;
	keys->down = down;
	if (down)
	{
		keys->repeats++;
		if (keys->repeats == 1)
			keyState->anyKeyDown++;
		if (keys->repeats > 1)
		{
			// auto-repeat reaches only the console, the chat line, and a menu's arrow and page keys
			if (!(uiGlobals->keyCatchers & (KEYCATCH_CONSOLE | KEYCATCH_MESSAGE)))
			{
				if (!(uiGlobals->keyCatchers & KEYCATCH_UI))
					return;
				switch (key)
				{
				case K_UPARROW:
				case K_DOWNARROW:
				case K_LEFTARROW:
				case K_RIGHTARROW:
				case K_PGDN:
				case K_PGUP:
					break;
				default:
					return;
				}
			}
			if (key == '`' || key == '~' || key == K_ESCAPE)
				return;
		}
	}
	else
	{
		keys->repeats = 0;
		keyState->anyKeyDown--;
		if (keyState->anyKeyDown < 0)
			keyState->anyKeyDown = 0;
	}

	if (CL_ConsoleKeyEvent(localClientNum, key, down))
		return;

	// selecting a location (airstrike map): Escape cancels, a fire key confirms, everything else is eaten
	if ((uiGlobals->keyCatchers & KEYCATCH_LOCATION_SELECTION) && down > 0)
	{
		if (key == K_ESCAPE)
			keyState->locSelInputState = LOC_SEL_INPUT_CANCEL;
		else if (keys->binding == BIND_ATTACK || keys->binding == BIND_ATTACK_AKIMBO_ACCESSIBLE)
			keyState->locSelInputState = LOC_SEL_INPUT_CONFIRM;
		return;
	}

	const connstate_t clcState = uiGlobals->connectionState;
	keyState->locSelInputState = LOC_SEL_INPUT_NONE;

	if (key == K_ESCAPE && down)
	{
		if (uiGlobals->keyCatchers & KEYCATCH_MESSAGE)
		{
			Message_Key(localClientNum, K_ESCAPE);
			return;
		}
		if (!(uiGlobals->keyCatchers & (KEYCATCH_UI | KEYCATCH_UNKNOWN_40)))
		{
			switch (clcState)
			{
			case CA_CINEMATIC:
			case CA_LOGO:
				CL_StopLogoOrCinematic(localClientNum);
				return;
			case CA_CONNECTING:
			case CA_CHALLENGING:
			case CA_CONNECTED:
			case CA_SENDINGSTATS:
			case CA_SYNCHRONIZING_DATA:
			case CA_PRIMED:
				return;
			case CA_ACTIVE:
				UI_SetActiveMenu(localClientNum, unk_14416A0F9[localClientNum] ? UIMENU_MAIN : UIMENU_INGAME);
				return;
			default:
				if (cls.uiStarted)
					UI_SetActiveMenu(localClientNum, sub_140527D90(localClientNum));
				return;
			}
		}
		if (cls.uiStarted && sub_140222E90())
		{
			const int keyCatchers = uiGlobals->keyCatchers;
			const int controllerIndex = CL_ControllerIndexFromClientNum(localClientNum);
			sub_140222ED0(localClientNum, controllerIndex, K_ESCAPE, down, keyCatchers);
		}
		UI_KeyEvent(localClientNum, K_ESCAPE, down);
		return;
	}

	// LUI sees the key first; while it has the keys (KEYCATCH_UNKNOWN_40) a press goes no further, except +talk
	int luiHasKey = 0;
	if (cls.uiStarted && sub_140222E90())
	{
		const int keyCatchers = uiGlobals->keyCatchers;
		if (!(keyCatchers & KEYCATCH_CONSOLE))
		{
			luiHasKey = (keyCatchers >> 6) & 1;
			const int controllerIndex = CL_ControllerIndexFromClientNum(localClientNum);
			sub_140222ED0(localClientNum, controllerIndex, key, down, keyCatchers);
			if (keys->binding == BIND_TALK || keys->binding == BIND_TALK + 1)
				luiHasKey = 0;
		}
	}

	if (!down)
	{
		// a release runs the "-" half of a held binding, whoever has the keys
		const int binding = keys->binding;
		if (binding <= BIND_LAST_HELD && (binding & 1))
			CL_ExecBinding(localClientNum, binding + 1, key, prevDown);
		if ((uiGlobals->keyCatchers & KEYCATCH_UI) && cls.uiStarted)
			UI_KeyEvent(localClientNum, key, 0);
		return;
	}

	if (luiHasKey)
		return;
	if (uiGlobals->keyCatchers & KEYCATCH_CONSOLE)
		return;  // nothing handles the console's keys here in the Store build

	if (uiGlobals->keyCatchers & KEYCATCH_UI)
	{
		if (UI_GetActiveMenu(localClientNum) != UIMENU_SCOREBOARD)
		{
			// cl_bypassMouseInput: the first three mouse buttons, and keys the menu doesn't want, reach the bindings
			bool toMenu = true;
			if (cl_bypassMouseInput && cl_bypassMouseInput->current.enabled)
			{
				if ((unsigned int)(key - K_MOUSE1) <= K_MOUSE3 - K_MOUSE1)
					toMenu = false;
				else if (!cls.uiStarted)
					return;
				else if (!sub_140503AD0(localClientNum, key))
					toMenu = false;
			}
			if (toMenu)
			{
				if (cls.uiStarted)
					UI_KeyEvent(localClientNum, key, down);
				return;
			}
		}
	}

	if (uiGlobals->keyCatchers & KEYCATCH_MESSAGE)
	{
		Message_Key(localClientNum, key);
		return;
	}

	const int binding = keys->binding;
	if ((unsigned int)(binding - BIND_TALK) > 1)
	{
		if (clcState == CA_DISCONNECTED)
			return;
		if (!binding)
			return;
		// with the gamepad on, keyboard bindings other than the chat keys are ignored
		const bool gamepad = CL_IsGamepadEnabled(localClientNum);
		if (gamepad && binding != BIND_CHATMODETEAM && binding != BIND_CHATMODEPUBLIC)
			return;
	}
	else if (!binding)
	{
		return;
	}
	CL_ExecBinding(localClientNum, binding, key, 0);
}

// Store 14030F4B0 (Black Ops' CL_CharEvent, client/cl_keys.cpp:2759: lineage). A character (WM_CHAR, Com_EventLoop's
// SE_CHAR) for the chat line, a menu or LUI; without one of their catchers it is dropped.
void CL_CharEvent(LocalClientNum_t localClientNum, int key)
{
	if (key == '`' || key == '~')
		return;
	const int keyCatchers = CL_GetLocalClientUIGlobals(localClientNum)->keyCatchers;
	if (keyCatchers & KEYCATCH_CONSOLE)
	{
		CL_ConsoleCharEvent(localClientNum, key);
		return;
	}
	if (keyCatchers & KEYCATCH_MESSAGE)
	{
		Field_CharEvent(localClientNum, sub_140344A20(localClientNum), &playerKeys[localClientNum].chatField, key);
		return;
	}
	if (keyCatchers & KEYCATCH_UI)
	{
		UI_KeyEvent(localClientNum, key | K_CHAR_FLAG, 1);
		return;
	}
	if (keyCatchers & KEYCATCH_UNKNOWN_40)
		sub_140221EC0(localClientNum, key);
}

// 1400ACE30  client/cl_keys.cpp:2356
void CL_InitKeyCommands()
{
	IW6_STATIC cmd_function_s Key_Bind_f_VAR IW6_AT("CL_InitKeyCommands", "Key_Bind_f_VAR");
	IW6_STATIC cmd_function_s Key_SwapBind_f_VAR IW6_AT("CL_InitKeyCommands", "Key_SwapBind_f_VAR");
	IW6_STATIC cmd_function_s Key_Unbind_f_VAR IW6_AT("CL_InitKeyCommands", "Key_Unbind_f_VAR");
	IW6_STATIC cmd_function_s Key_Unbindall_f_VAR IW6_AT("CL_InitKeyCommands", "Key_Unbindall_f_VAR");

	Cmd_AddCommand("bind", Key_Bind_f, Key_Bind_f_VAR);
	Cmd_AddCommand("bind_swap", Key_SwapBind_f, Key_SwapBind_f_VAR);
	Cmd_AddCommand("unbind", Key_Unbind_f, Key_Unbind_f_VAR);
	Cmd_AddCommand("unbindall", Key_Unbindall_f, Key_Unbindall_f_VAR);
}

// 1400ACF50  client/cl_keys.cpp:3157
void Key_ClearStates(LocalClientNum_t localClientNum)
{
	PlayerKeyState *keyState = &playerKeys[localClientNum];
	keyState->anyKeyDown = 0;
	for (int i = 0; i < 256; i++)
	{
		if (keyState->keys[i].down && !Com_ErrorEntering())
			CL_GamepadButtonEvent(localClientNum, CL_ControllerIndexFromClientNum(localClientNum), i, 0, 0);
		keyState->keys[i].down = 0;
		keyState->keys[i].repeats = 0;
	}
}

// 1400ACD80  client/cl_keys.cpp:3169
int CL_GetKeyBindingInternal(LocalClientNum_t localClientNum, const char *command, char (*const keyNames)[128],
                             int gamePadOnly)
{
	int twokeys[2];

	Sys_EnterCriticalSection(CRITSECT_KEY_BINDINGS);
	keyNames[1][0] = 0;
	const int count = Key_GetCommandAssignmentInternal(localClientNum, command, twokeys, gamePadOnly);
	if (count == 0)
	{
		strcpy(keyNames[0], "KEY_UNBOUND");
	}
	else
	{
		Key_KeynumToStringBuf(twokeys[0], keyNames[0], 128, gamePadOnly);
		if (count == 2)
			Key_KeynumToStringBuf(twokeys[1], keyNames[1], 128, gamePadOnly);
	}
	Sys_LeaveCriticalSection(CRITSECT_KEY_BINDINGS);
	return count;
}

// 1400ACD70  client/cl_keys.cpp:3206
int CL_GetGamePadBinding(LocalClientNum_t localClientNum, const char *command, char (*const keyNames)[128])
{
	return CL_GetKeyBindingInternal(localClientNum, command, keyNames, 1);
}

// 1400AD4D0  client/cl_keys.cpp:3249
void Key_Shutdown()
{
	for (int i = 0; i < 256; i++)
		playerKeys[0].keys[i].binding = 0;
}

// 1400AD230  client/cl_keys.cpp:3271
bool Key_IsCatcherActive(LocalClientNum_t localClientNum, int mask)
{
	return (CL_GetLocalClientUIGlobals(localClientNum)->keyCatchers & mask) != 0;
}

// 1400AD430  client/cl_keys.cpp:3289
void Key_RemoveCatcher(LocalClientNum_t localClientNum, int andMask)
{
	// callers pass the complement of the catcher to remove
	CL_GetLocalClientUIGlobals(localClientNum)->keyCatchers &= andMask;
}

// Store 1403106C0 (Black Ops' Key_AddCatcher, client/cl_keys.cpp; not in the PS4 server)
void Key_AddCatcher(LocalClientNum_t localClientNum, int orMask)
{
	CL_GetLocalClientUIGlobals(localClientNum)->keyCatchers |= orMask;
}

// 1400AD490  client/cl_keys.cpp:3301
void Key_SetCatcher(LocalClientNum_t localClientNum, int catcher)
{
	clientUIActive_t *uiGlobals = CL_GetLocalClientUIGlobals(localClientNum);
	if (uiGlobals->keyCatchers & KEYCATCH_CONSOLE)
		catcher |= KEYCATCH_CONSOLE;  // the console stays up
	uiGlobals->keyCatchers = catcher;
}
