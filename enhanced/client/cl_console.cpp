// client/cl_console.cpp, enhanced: the developer console, as in the PC games (P0073).
//
// The Store build has none: no key opens it, nothing draws it, nothing prints to it. What the 360 client's does (x360_mp_0909,
// client/cl_console.cpp and cl_keys.cpp) is written here on the parts the Store build does have: its text fields, its command
// buffer, its dvars and its 2D drawing. The matching and the looks are Black Ops II's.
//
//   ~            opens and closes it; Shift+~ opens it with its output window, or shows and hides that
//   Enter        runs the line (a slash before it doesn't matter)
//   Tab          completes the command, the dvar or an enum dvar's value; again, or Down, goes through the matches
//   Up, Down     the lines entered before (also Ctrl+P, Ctrl+N)
//   Page Up, Page Down, the wheel, Ctrl+Home, Ctrl+End   scroll the output
//   Ctrl+L       clears the output
//   Escape       drops the match gone to, else closes the console
//
// Under the line: what matches it, or all about the one dvar it names. While it is open nothing else gets a key, except that
// keys held before still go up. monkeytoy 1 (the game's own dvar, "Restrict console access") keeps it shut.
//
// Everything here runs on the main thread: keys and characters in Com_EventLoop, drawing in SCR_UpdateScreen, printing from
// commands.

#include "client/client.h"
#include "client/screen_placement.h"
#include "enhanced/console.h"
#include "gfx_d3d/r_draw2d.h"
#include "gfx_d3d/r_font.h"
#include "qcommon/cmd.h"
#include "qcommon/dvar.h"
#include "qcommon/qcommon.h"
#include "qcommon/threads.h"

#include <ctype.h>
#include <string.h>

#include "iw6_static.h"
#define IW6_SOURCE "qcommon/cmd.cpp"
IW6_STATIC cmd_function_s *cmd_functions IW6_AT("", "cmd_functions");

extern "C" char *getBuildNumber();
void Com_sprintf(char *dest, int size, const char *fmt, ...);
void Field_Clear(field_t *edit);
void Key_AddCatcher(LocalClientNum_t localClientNum, int orMask);
void Field_AdjustScroll(const ScreenPlacement *scrPlace, field_t *edit);
bool Field_KeyDownEvent(LocalClientNum_t localClientNum, const ScreenPlacement *scrPlace, field_t *edit, int key);
bool Field_CharEvent(LocalClientNum_t localClientNum, const ScreenPlacement *scrPlace, field_t *edit, int ch);

#define CON_HISTORY 32
#define CON_MATCHES_SHOWN 24
#define CON_LINES 1024
#define CON_LINE_SIZE 256
#define CON_MARGIN 6.0f  // between a box and its text, and between the window's edge and the console

struct ConsoleMatch
{
	const char *name;
	const dvar_t *dvar;  // null: a command
};

// What the line's word (its first, or the dvar's name after "set" and the like) matches
struct ConsoleMatches
{
	char text[CON_LINE_SIZE];
	int start;           // the word's place in the line
	int end;
	bool dvarsOnly;
	bool more;           // something follows the word
	int kind;            // how names are compared (ConsoleMatchKind)
	int count;           // all of them; the first CON_MATCHES_SHOWN are kept, sorted by name
	const ConsoleMatch *exact;
	int prefixCount;     // those that start with the word, and what these have in common
	char common[CON_LINE_SIZE];
	ConsoleMatch list[CON_MATCHES_SHOWN];
	ConsoleMatch exactMatch;
};

enum ConsoleMatchKind
{
	CON_MATCH_PREFIX,
	CON_MATCH_INSIDE,
	CON_MATCH_LETTERS,  // the word's letters in order, others between
};

field_t con_field;
field_t con_history[CON_HISTORY];
int con_historyLine;      // the line shown
int con_nextHistoryLine;  // the lines entered so far
int con_choice = -1;      // the match gone to, in ConsoleMatches::list
bool con_outputVisible;
char con_lines[CON_LINES][CON_LINE_SIZE];
int con_lineCount;        // lines printed so far
int con_scrolledBack;     // lines between the window's last one and the newest
static ConsoleMatches s_matches;

static const dvar_t *con_matchPrefixOnly;
static const dvar_t *con_inputBoxColor;
static const dvar_t *con_inputHintBoxColor;
static const dvar_t *con_outputWindowColor;
static const dvar_t *con_outputBarColor;
static const dvar_t *con_outputSliderColor;

static const float s_versionColor[4] = {1.0f, 1.0f, 0.0f, 1.0f};
static const float s_commandColor[4] = {0.8f, 0.8f, 1.0f, 1.0f};
static const float s_dvarColor[4] = {1.0f, 1.0f, 0.8f, 1.0f};
static const float s_valueColor[4] = {1.0f, 1.0f, 1.0f, 1.0f};
static const float s_inactiveColor[4] = {0.8f, 0.8f, 0.8f, 1.0f};
static const float s_choiceColor[4] = {0.4f, 1.0f, 0.4f, 1.0f};

// ==== the output ====

// How much larger than its bitmap the console's font is drawn: as in a window 1080 pixels high, but no smaller than the bitmap.
static float Con_Scale()
{
	const float scale = (float)cls.vidConfig.displayHeight / 1080.0f;
	return scale > 1.0f ? scale : 1.0f;
}

static float Con_LineHeight()
{
	return (float)(int)((float)R_TextHeight(cls.consoleFont) * Con_Scale());
}

static float Con_OutputTextWidth()
{
	return (float)cls.vidConfig.displayWidth - 6.0f * CON_MARGIN - 10.0f;
}

void Con_Print(const char *text)
{
	while (*text)
	{
		int size = 0;
		while (text[size] && text[size] != '\n' && size < CON_LINE_SIZE - 1)
			size++;
		char *line = con_lines[con_lineCount % CON_LINES];
		memcpy(line, text, size);
		line[size] = 0;
		if (cls.consoleFont && cls.vidConfig.displayWidth)
		{
			// too long for the window: broken after its last space that fits, or where it must be
			const float width = Con_OutputTextWidth() / Con_Scale();
			int fits = size;
			while (fits > 1 && (float)R_TextWidth(line, 0, cls.consoleFont) > width)
				line[--fits] = 0;
			if (fits < size)
			{
				int space = fits;
				while (space > 0 && text[space] != ' ')
					space--;
				if (space > 0)
					fits = space;
				line[fits] = 0;
				size = fits;
			}
		}
		con_lineCount++;
		if (con_scrolledBack && con_scrolledBack < CON_LINES - 1)
			con_scrolledBack++;  // what is being read stays where it is
		text += size;
		if (*text == '\n' || (*text == ' ' && size))
			text++;
	}
}

static int Con_LinesKept()
{
	return con_lineCount < CON_LINES ? con_lineCount : CON_LINES;
}

static float Con_OutputTop()
{
	return CON_MARGIN + Con_LineHeight() + 3.0f * CON_MARGIN;
}

static int Con_VisibleLines()
{
	return (int)(((float)cls.vidConfig.displayHeight - Con_OutputTop() - 3.0f * CON_MARGIN) / Con_LineHeight());
}

static void Con_Scroll(int lines)
{
	con_scrolledBack += lines;
	const int most = Con_LinesKept() - Con_VisibleLines();
	if (con_scrolledBack > most)
		con_scrolledBack = most;
	if (con_scrolledBack < 0)
		con_scrolledBack = 0;
}

// ==== what matches the line ====

static bool Con_IsDvarCommand(const char *word)
{
	return !I_stricmp(word, "set") || !I_stricmp(word, "seta") || !I_stricmp(word, "reset") || !I_stricmp(word, "toggle") ||
	       !I_stricmp(word, "togglep") || !I_stricmp(word, "setfromdvar");
}

static bool Con_NameMatches(const char *name, const char *text, int kind)
{
	const int len = (int)strlen(text);
	switch (kind)
	{
	case CON_MATCH_PREFIX:
		return !I_strnicmp(name, text, len);
	case CON_MATCH_INSIDE:
		for (; *name; name++)
		{
			if (!I_strnicmp(name, text, len))
				return true;
		}
		return false;
	default:
		for (; *name && *text; name++)
		{
			if (tolower((unsigned char)*name) == tolower((unsigned char)*text))
				text++;
		}
		return !*text;
	}
}

static void Con_AddMatch(ConsoleMatches *matches, const char *name, const dvar_t *dvar)
{
	if (!Con_NameMatches(name, matches->text, matches->kind))
		return;
	const ConsoleMatch match = {name, dvar};
	if (matches->count < CON_MATCHES_SHOWN)
	{
		int i = matches->count;
		for (; i > 0 && I_stricmp(matches->list[i - 1].name, name) > 0; i--)
			matches->list[i] = matches->list[i - 1];
		matches->list[i] = match;
	}
	matches->count++;
	if (!I_stricmp(name, matches->text))
	{
		matches->exactMatch = match;
		matches->exact = &matches->exactMatch;
	}
	if (I_strnicmp(name, matches->text, (int)strlen(matches->text)))
		return;
	if (!matches->prefixCount++)
	{
		I_strncpyz(matches->common, name, sizeof(matches->common));
		return;
	}
	int i = 0;
	while (matches->common[i] && tolower((unsigned char)matches->common[i]) == tolower((unsigned char)name[i]))
		i++;
	matches->common[i] = 0;
}

static void Con_AddDvarMatch(const dvar_t *dvar, void *matches)
{
	Con_AddMatch((ConsoleMatches *)matches, dvar->name, dvar);
}

static void Con_MatchNames(ConsoleMatches *matches, int kind)
{
	matches->kind = kind;
	matches->count = 0;
	matches->prefixCount = 0;
	matches->common[0] = 0;
	matches->exact = nullptr;
	if (!matches->dvarsOnly)
	{
		for (const cmd_function_s *cmd = cmd_functions; cmd; cmd = cmd->next)
		{
			if (cmd->name)
				Con_AddMatch(matches, cmd->name, nullptr);
		}
	}
	Dvar_ForEach(Con_AddDvarMatch, matches);
}

static int Con_SkipSpaces(const char *text, int at)
{
	while (isspace((unsigned char)text[at]))
		at++;
	return at;
}

static int Con_SkipWord(const char *text, int at)
{
	while (text[at] && !isspace((unsigned char)text[at]))
		at++;
	return at;
}

// The line's word and its matches. With con_matchPrefixOnly names that have the word anywhere count too, as long as there are few
// enough of them to show; without it, those with its letters in order.
static const ConsoleMatches *Con_FindMatches()
{
	ConsoleMatches *matches = &s_matches;
	const char *line = con_field.buffer;
	matches->start = Con_SkipSpaces(line, 0);
	if (line[matches->start] == '/' || line[matches->start] == '\\')
		matches->start = Con_SkipSpaces(line, matches->start + 1);
	matches->end = Con_SkipWord(line, matches->start);
	matches->dvarsOnly = false;
	for (int word = 0; word < 2; word++)
	{
		const int size = matches->end - matches->start;
		memcpy(matches->text, &line[matches->start], size);
		matches->text[size] = 0;
		matches->more = line[matches->end] != 0;
		if (word || !matches->more || !Con_IsDvarCommand(matches->text))
			break;
		matches->dvarsOnly = true;
		matches->start = Con_SkipSpaces(line, matches->end);
		matches->end = Con_SkipWord(line, matches->start);
	}
	matches->count = 0;
	matches->exact = nullptr;
	if (!matches->text[0])
		return matches;
	if (!con_matchPrefixOnly || con_matchPrefixOnly->current.enabled)
	{
		Con_MatchNames(matches, CON_MATCH_INSIDE);
		if (matches->count > CON_MATCHES_SHOWN && matches->prefixCount)
			Con_MatchNames(matches, CON_MATCH_PREFIX);
	}
	else
	{
		Con_MatchNames(matches, CON_MATCH_LETTERS);
	}
	return matches;
}

// The matches Tab and Down go through: more than one, all shown, and no arguments being typed.
static bool Con_CanCycle(const ConsoleMatches *matches)
{
	return matches->count > 1 && matches->count <= CON_MATCHES_SHOWN && !(matches->more && matches->exact);
}

static bool Con_CycleChoice(int step)
{
	const ConsoleMatches *matches = Con_FindMatches();
	if (!Con_CanCycle(matches))
		return false;
	con_choice = con_choice < 0 && step < 0 ? matches->count - 1 : (con_choice + step + matches->count) % matches->count;
	return true;
}

static bool Con_CancelChoice()
{
	const bool had = con_choice >= 0;
	con_choice = -1;
	return had;
}

// ==== editing ====

// The field's width and letters in the window's pixels, as Field_AdjustScroll wants them.
static const ScreenPlacement *Con_SizeField()
{
	char prompt[128];
	Com_sprintf(prompt, sizeof(prompt), "iw6mp %s> ", getBuildNumber());
	const float scale = Con_Scale();
	const int promptWidth = (int)((float)R_TextWidth(prompt, 0, cls.consoleFont) * scale);
	con_field.fixedSize = 1;
	con_field.charHeight = (float)cls.consoleFont->pixelHeight * scale;
	con_field.widthInPixels = (int)cls.vidConfig.displayWidth - promptWidth - (int)(6.0f * CON_MARGIN);
	if (con_field.widthInPixels < 100)
		con_field.widthInPixels = 100;  // (with no room for a letter Field_AdjustScroll never ends)
	return ScrPlace_GetFullPlacement();
}

static void Con_ReplaceWord(int start, int end, const char *with, bool space)
{
	char rest[CON_LINE_SIZE];
	I_strncpyz(rest, &con_field.buffer[end], sizeof(rest));
	Com_sprintf(&con_field.buffer[start], (int)sizeof(con_field.buffer) - start, "%s%s", with, space && !rest[0] ? " " : "");
	con_field.cursor = (int)strlen(con_field.buffer);
	const int size = con_field.cursor;
	I_strncpyz(&con_field.buffer[size], rest, (int)sizeof(con_field.buffer) - size);
	Field_AdjustScroll(Con_SizeField(), &con_field);
}

// Puts the match gone to into the line.
static bool Con_CommitChoice()
{
	if (con_choice < 0)
		return false;
	const ConsoleMatches *matches = Con_FindMatches();
	const int choice = con_choice;
	con_choice = -1;
	if (!Con_CanCycle(matches) || choice >= matches->count)
		return false;
	Con_ReplaceWord(matches->start, matches->end, matches->list[choice].name, true);
	return true;
}

// The value being typed for an enum dvar: to what its values that start so have in common.
static void Con_CompleteValue(const ConsoleMatches *matches)
{
	const dvar_t *dvar = matches->exact->dvar;
	if (!dvar || dvar->type != DVAR_TYPE_ENUM)
		return;
	const int start = Con_SkipSpaces(con_field.buffer, matches->end);
	const int end = Con_SkipWord(con_field.buffer, start);
	char common[CON_LINE_SIZE];
	int count = 0;
	for (int i = 0; i < dvar->domain.enumeration.stringCount; i++)
	{
		const char *value = dvar->domain.enumeration.strings[i];
		if (I_strnicmp(value, &con_field.buffer[start], end - start))
			continue;
		if (!count++)
		{
			I_strncpyz(common, value, sizeof(common));
			continue;
		}
		int same = 0;
		while (common[same] && tolower((unsigned char)common[same]) == tolower((unsigned char)value[same]))
			same++;
		common[same] = 0;
	}
	if (count && common[0])
		Con_ReplaceWord(start, end, common, false);
}

static void Con_Complete(int step)
{
	if (con_choice >= 0)
	{
		Con_CycleChoice(step);
		return;
	}
	const ConsoleMatches *matches = Con_FindMatches();
	if (!matches->count)
		return;
	if (matches->more && matches->exact)
	{
		Con_CompleteValue(matches);
		return;
	}
	if (matches->count == 1)
	{
		Con_ReplaceWord(matches->start, matches->end, matches->list[0].name, true);
		return;
	}
	if (matches->prefixCount && strlen(matches->common) > strlen(matches->text))
	{
		Con_ReplaceWord(matches->start, matches->end, matches->common, false);
		return;
	}
	Con_CycleChoice(step);
}

// ==== keys ====

static void Con_Close()
{
	Field_Clear(&con_field);
	con_choice = -1;
	con_outputVisible = false;
	Key_RemoveCatcher(LOCAL_CLIENT_0, ~KEYCATCH_CONSOLE);
}

static void Con_Open()
{
	Field_Clear(&con_field);
	Con_SizeField();
	con_choice = -1;
	con_historyLine = con_nextHistoryLine;
	con_scrolledBack = 0;
	Key_AddCatcher(LOCAL_CLIENT_0, KEYCATCH_CONSOLE);
}

static void Con_Enter(LocalClientNum_t localClientNum)
{
	const char *line = con_field.buffer;
	const int start = Con_SkipSpaces(line, 0);
	if (!line[start])
		return;
	char echo[CON_LINE_SIZE + 4];
	Com_sprintf(echo, sizeof(echo), "]%s\n", line);
	Con_Print(echo);
	con_scrolledBack = 0;
	Cbuf_AddText(localClientNum, &line[line[start] == '/' || line[start] == '\\' ? start + 1 : start]);
	Cbuf_AddText(localClientNum, "\n");
	if (!con_nextHistoryLine || strcmp(con_history[(con_nextHistoryLine - 1) % CON_HISTORY].buffer, line))
		con_history[con_nextHistoryLine++ % CON_HISTORY] = con_field;
	con_historyLine = con_nextHistoryLine;
	Field_Clear(&con_field);
	Con_SizeField();
}

static void Con_History(int step)
{
	const int oldest = con_nextHistoryLine > CON_HISTORY ? con_nextHistoryLine - CON_HISTORY : 0;
	const int line = con_historyLine + step;
	if (line < oldest || line > con_nextHistoryLine)
		return;
	con_historyLine = line;
	con_choice = -1;
	if (line == con_nextHistoryLine)
		Field_Clear(&con_field);
	else
		con_field = con_history[line % CON_HISTORY];
	Field_AdjustScroll(Con_SizeField(), &con_field);
}

// (360 client's Console_Key)
static void Con_Key(LocalClientNum_t localClientNum, int key)
{
	const KeyState *keys = playerKeys[localClientNum].keys;
	const bool shift = keys[K_SHIFT].down != 0;
	const bool ctrl = keys[K_CTRL].down != 0;
	const int page = ctrl ? 3 * Con_VisibleLines() : Con_VisibleLines() / 2 + 1;

	switch (key)
	{
	case K_ENTER:
	case K_KP_ENTER:
		if (!Con_CommitChoice())
			Con_Enter(localClientNum);
		return;
	case K_TAB:
		Con_Complete(shift ? -1 : 1);
		return;
	case K_UPARROW:
	case K_KP_UPARROW:
		if (con_choice >= 0)
			Con_CycleChoice(-1);
		else
			Con_History(-1);
		return;
	case K_DOWNARROW:
	case K_KP_DOWNARROW:
		if (con_historyLine != con_nextHistoryLine || !Con_CycleChoice(1))
			Con_History(1);
		return;
	case K_PGUP:
		Con_Scroll(page);
		return;
	case K_PGDN:
		Con_Scroll(-page);
		return;
	case K_MWHEELUP:
		Con_Scroll(ctrl ? page : 3);
		return;
	case K_MWHEELDOWN:
		Con_Scroll(ctrl ? -page : -3);
		return;
	case K_ESCAPE:
		if (!Con_CancelChoice())
			Con_Close();
		return;
	case K_HOME:
	case K_END:
		if (ctrl)
		{
			Con_Scroll(key == K_HOME ? CON_LINES : -CON_LINES);
			return;
		}
		break;
	default:
		if (ctrl && tolower(key) == 'l')
		{
			Cbuf_AddText(localClientNum, "clear\n");
			return;
		}
		if (ctrl && (tolower(key) == 'p' || tolower(key) == 'n'))
		{
			Con_History(tolower(key) == 'p' ? -1 : 1);
			return;
		}
		break;
	}
	// the keys that edit; the letters come as characters
	if (key == K_DEL && Con_CancelChoice())
		return;
	if (key == K_LEFTARROW || key == K_RIGHTARROW || key == K_HOME || key == K_END)
		Con_CommitChoice();
	const int size = (int)strlen(con_field.buffer);
	Field_KeyDownEvent(localClientNum, Con_SizeField(), &con_field, key);
	if ((int)strlen(con_field.buffer) != size)
		con_choice = -1;
}

// Every key, before anything else gets it (called by CL_KeyEvent, which has already dropped the repeats of ~ and Escape)
bool CL_ConsoleKeyEvent(LocalClientNum_t localClientNum, int key, int down)
{
	if (!down || !cls.rendererStarted || !cls.consoleFont)
		return false;
	const bool open = Key_IsCatcherActive(localClientNum, KEYCATCH_CONSOLE);
	if (key == '`' || key == '~')
	{
		if (!open && Dvar_GetBool("monkeytoy"))
			return false;
		const bool shift = playerKeys[localClientNum].keys[K_SHIFT].down != 0;
		if (open && (!shift || con_outputVisible))
		{
			Con_Close();
			return true;
		}
		if (!open)
			Con_Open();
		con_outputVisible = shift;
		return true;
	}
	if (!open)
		return false;
	Con_Key(localClientNum, key);
	return true;
}

// A character while the console is open
void CL_ConsoleCharEvent(LocalClientNum_t localClientNum, int key)
{
	if (!cls.consoleFont)
		return;
	if (key == '\b' && Con_CancelChoice())
		return;
	if (key >= ' ')
	{
		const bool committed = Con_CommitChoice();
		if (committed && key == ' ')
			return;  // the match brought its space
	}
	if (Field_CharEvent(localClientNum, Con_SizeField(), &con_field, key))
		con_choice = -1;
}

// ==== drawing ====

static float s_scale;
static float s_lineHeight;

static void Con_Box(float x, float y, float w, float h, const dvar_t *colorDvar)
{
	float color[4];
	for (int i = 0; i < 4; i++)
		color[i] = (float)colorDvar->current.color[i] / 255.0f;
	if (color[3] == 0.0f || !cls.whiteMaterial)
		return;
	R_AddCmdDrawStretchPic(x, y, w, h, 0.0f, 0.0f, 0.0f, 0.0f, color, cls.whiteMaterial);
	const float border[4] = {color[0] * 0.5f, color[1] * 0.5f, color[2] * 0.5f, color[3]};
	R_AddCmdDrawStretchPic(x, y, 2.0f, h, 0.0f, 0.0f, 0.0f, 0.0f, border, cls.whiteMaterial);
	R_AddCmdDrawStretchPic(x + w - 2.0f, y, 2.0f, h, 0.0f, 0.0f, 0.0f, 0.0f, border, cls.whiteMaterial);
	R_AddCmdDrawStretchPic(x, y, w, 2.0f, 0.0f, 0.0f, 0.0f, 0.0f, border, cls.whiteMaterial);
	R_AddCmdDrawStretchPic(x, y + h - 2.0f, w, 2.0f, 0.0f, 0.0f, 0.0f, 0.0f, border, cls.whiteMaterial);
}

// Text whose line starts at y (the renderer places it by its base line).
static void Con_Text(float x, float y, const char *text, int maxChars, const float *color)
{
	R_AddCmdDrawText(text, maxChars, cls.consoleFont, x, y + s_lineHeight, s_scale, s_scale, 0.0f, color, 0);
}

static float Con_TextWidth(const char *text)
{
	return (float)R_TextWidth(text, 0, cls.consoleFont) * s_scale;
}

// A box of lines under the input line, or under the box before
static float Con_HintBox(float x, float *y, int lines)
{
	Con_Box(x - CON_MARGIN, *y, (float)cls.vidConfig.displayWidth - x, (float)lines * s_lineHeight + 2.0f * CON_MARGIN,
	        con_inputHintBoxColor);
	const float top = *y + CON_MARGIN;
	*y += (float)lines * s_lineHeight + 3.0f * CON_MARGIN;
	return top;
}

static void Con_DrawMatchList(float x, float y, const ConsoleMatches *matches)
{
	float valueX = 0.0f;
	for (int i = 0; i < matches->count; i++)
	{
		const float width = Con_TextWidth(matches->list[i].name);
		if (width > valueX)
			valueX = width;
	}
	valueX += x + 24.0f * s_scale;
	y = Con_HintBox(x, &y, matches->count);
	for (int i = 0; i < matches->count; i++)
	{
		const ConsoleMatch *match = &matches->list[i];
		Con_Text(x, y, match->name, 0x7FFFFFFF, i == con_choice ? s_choiceColor : match->dvar ? s_dvarColor : s_commandColor);
		if (match->dvar)
			Con_Text(valueX, y, Dvar_DisplayableValue(match->dvar), 60, s_valueColor);
		y += s_lineHeight;
	}
}

static int Con_CountLines(const char *text)
{
	int lines = 1;
	for (; *text; text++)
		lines += *text == '\n';
	return lines;
}

static float Con_TextLines(float x, float y, const char *text, const float *color)
{
	while (*text)
	{
		char line[CON_LINE_SIZE];
		int size = 0;
		while (text[size] && text[size] != '\n' && size < CON_LINE_SIZE - 1)
		{
			line[size] = text[size];
			size++;
		}
		line[size] = 0;
		Con_Text(x, y, line, 0x7FFFFFFF, color);
		y += s_lineHeight;
		text += size;
		if (*text == '\n')
			text++;
	}
	return y;
}

static void Con_DrawDvar(float x, float y, const dvar_t *dvar)
{
	const bool isLatched = !Dvar_ValuesEqual(dvar->type, dvar->current, dvar->latched);
	const float valueX = x + 200.0f * s_scale > x + Con_TextWidth(dvar->name) + 24.0f * s_scale
	                         ? x + 200.0f * s_scale : x + Con_TextWidth(dvar->name) + 24.0f * s_scale;
	float line = Con_HintBox(x, &y, isLatched ? 3 : 2);
	Con_Text(x, line, dvar->name, 0x7FFFFFFF, s_dvarColor);
	Con_Text(valueX, line, Dvar_DisplayableValue(dvar), 100, s_valueColor);
	line += s_lineHeight;
	if (isLatched)
	{
		Con_Text(x, line, "  latched value", 0x7FFFFFFF, s_inactiveColor);
		Con_Text(valueX, line, Dvar_DisplayableLatchedValue(dvar), 100, s_inactiveColor);
		line += s_lineHeight;
	}
	Con_Text(x, line, "  default", 0x7FFFFFFF, s_inactiveColor);
	Con_Text(valueX, line, Dvar_ValueToString(dvar, dvar->reset), 100, s_inactiveColor);

	char domain[2048];
	Dvar_DomainToString(dvar, domain, sizeof(domain));
	const char *description = Dvar_GetDescription(dvar);
	line = Con_HintBox(x, &y, (description ? Con_CountLines(description) : 0) + Con_CountLines(domain));
	if (description)
		line = Con_TextLines(x, line, description, s_valueColor);
	Con_TextLines(x, line, domain, s_commandColor);
}

static void Con_DrawInput()
{
	Con_Box(CON_MARGIN, CON_MARGIN, (float)cls.vidConfig.displayWidth - 2.0f * CON_MARGIN, s_lineHeight + 2.0f * CON_MARGIN,
	        con_inputBoxColor);
	char prompt[128];
	Com_sprintf(prompt, sizeof(prompt), "iw6mp %s> ", getBuildNumber());
	const float y = 2.0f * CON_MARGIN;
	Con_Text(2.0f * CON_MARGIN, y, prompt, 0x7FFFFFFF, s_versionColor);
	const float x = 2.0f * CON_MARGIN + Con_TextWidth(prompt);

	const ConsoleMatches *matches = Con_FindMatches();
	if (con_choice >= 0 && (!Con_CanCycle(matches) || con_choice >= matches->count))
		con_choice = -1;
	const char cursor = playerKeys[LOCAL_CLIENT_0].overstrikeMode ? '_' : '|';
	char line[2 * CON_LINE_SIZE];
	if (con_choice >= 0)
	{
		// the line as it will be with the match gone to
		char before[CON_LINE_SIZE];
		memcpy(before, con_field.buffer, matches->start);
		before[matches->start] = 0;
		Com_sprintf(line, sizeof(line), "%s^2%s^7 ", before, matches->list[con_choice].name);
		R_AddCmdDrawTextWithCursor(line, 0x7FFFFFFF, cls.consoleFont, x, y + s_lineHeight, s_scale, s_scale, 0.0f, s_valueColor, 0,
		                           (int)strlen(line), cursor);
	}
	else
	{
		I_strncpyz(line, &con_field.buffer[con_field.scroll], CON_LINE_SIZE);
		R_AddCmdDrawTextWithCursor(line, con_field.drawWidth ? con_field.drawWidth : CON_LINE_SIZE, cls.consoleFont, x,
		                           y + s_lineHeight, s_scale, s_scale, 0.0f, s_valueColor, 0,
		                           con_field.cursor - con_field.scroll, cursor);
	}

	float hintY = s_lineHeight + 4.0f * CON_MARGIN;
	if (!matches->count)
		return;
	if (matches->count > CON_MATCHES_SHOWN && !(matches->exact && matches->more))
	{
		Com_sprintf(line, sizeof(line), "%i matches (too many to show here)", matches->count);
		Con_Text(x, Con_HintBox(x, &hintY, 1), line, 0x7FFFFFFF, s_dvarColor);
		return;
	}
	const ConsoleMatch *only = matches->more && matches->exact ? matches->exact : matches->count == 1 ? &matches->list[0] : nullptr;
	if (!only)
		Con_DrawMatchList(x, hintY, matches);
	else if (only->dvar)
		Con_DrawDvar(x, hintY, only->dvar);
	else
		Con_Text(x, Con_HintBox(x, &hintY, 1), only->name, 0x7FFFFFFF, s_commandColor);
}

static void Con_DrawOutput()
{
	const float x = CON_MARGIN;
	const float y = s_lineHeight + 4.0f * CON_MARGIN;
	const float w = (float)cls.vidConfig.displayWidth - 2.0f * CON_MARGIN;
	const float h = (float)cls.vidConfig.displayHeight - y - CON_MARGIN;
	Con_Box(x, y, w, h, con_outputWindowColor);
	Con_Scroll(0);  // (within what a window of this size can show)

	const int visible = Con_VisibleLines();
	const int kept = Con_LinesKept();
	const int shown = kept < visible ? kept : visible;
	const float bottom = y + h - CON_MARGIN;
	for (int i = 0; i < shown; i++)
	{
		const int line = con_lineCount - con_scrolledBack - 1 - i;
		if (con_lines[line % CON_LINES][0])
			Con_Text(x + CON_MARGIN, bottom - (float)(i + 1) * s_lineHeight, con_lines[line % CON_LINES], 0x7FFFFFFF, s_valueColor);
	}

	const float barX = x + w - CON_MARGIN - 10.0f;
	const float barY = y + CON_MARGIN;
	const float barH = h - 2.0f * CON_MARGIN;
	Con_Box(barX, barY, 10.0f, barH, con_outputBarColor);
	float sliderH = barH;
	float sliderY = barY;
	if (kept > visible)
	{
		sliderH = barH * (float)visible / (float)kept;
		if (sliderH < 10.0f)
			sliderH = 10.0f;
		sliderY = barY + (barH - sliderH) * (1.0f - (float)con_scrolledBack / (float)(kept - visible));
	}
	Con_Box(barX, sliderY, 10.0f, sliderH, con_outputSliderColor);
}

// ==== its commands and dvars ====

static void Con_Clear_f()
{
	con_lineCount = 0;
	con_scrolledBack = 0;
}

static void Con_Echo_f()
{
	char text[1024];
	text[0] = 0;
	for (int i = 1; i < Cmd_Argc(); i++)
	{
		const int size = (int)strlen(text);
		Com_sprintf(&text[size], (int)sizeof(text) - size, i > 1 ? " %s" : "%s", Cmd_Argv(i));
	}
	Con_Print(text[0] ? text : " ");
}

static int s_listed;

static void Con_ListDvar(const dvar_t *dvar, void *filter)
{
	if (!Con_NameMatches(dvar->name, (const char *)filter, CON_MATCH_INSIDE))
		return;
	char text[1024];
	Com_sprintf(text, sizeof(text), "  %s \"%s^7\"\n", dvar->name, Dvar_DisplayableValue(dvar));
	Con_Print(text);
	s_listed++;
}

static void Con_PrintListed(const char *what)
{
	char text[64];
	Com_sprintf(text, sizeof(text), "%i %s\n", s_listed, what);
	Con_Print(text);
}

static void Con_DvarList_f()
{
	s_listed = 0;
	Dvar_ForEach(Con_ListDvar, (void *)Cmd_Argv(1));
	Con_PrintListed("dvars");
}

static void Con_CmdList_f()
{
	s_listed = 0;
	for (const cmd_function_s *cmd = cmd_functions; cmd; cmd = cmd->next)
	{
		if (!cmd->name || !Con_NameMatches(cmd->name, Cmd_Argv(1), CON_MATCH_INSIDE))
			continue;
		char text[256];
		Com_sprintf(text, sizeof(text), "  %s\n", cmd->name);
		Con_Print(text);
		s_listed++;
	}
	Con_PrintListed("commands");
}

static void Con_Register()
{
	static cmd_function_s clearVar, echoVar, dvarListVar, cmdListVar;
	Cmd_AddCommand("clear", Con_Clear_f, clearVar);
	Cmd_AddCommand("echo", Con_Echo_f, echoVar);
	Cmd_AddCommand("dvarlist", Con_DvarList_f, dvarListVar);
	Cmd_AddCommand("cmdlist", Con_CmdList_f, cmdListVar);
	con_inputBoxColor = Dvar_RegisterColor("con_inputBoxColor", 0.25f, 0.25f, 0.2f, 1.0f, 0, "Color of the console input box");
	con_inputHintBoxColor =
		Dvar_RegisterColor("con_inputHintBoxColor", 0.4f, 0.4f, 0.35f, 1.0f, 0, "Color of the console input hint box");
	con_outputBarColor =
		Dvar_RegisterColor("con_outputBarColor", 1.0f, 1.0f, 0.95f, 0.6f, 0, "Color of the console output slider bar");
	con_outputSliderColor =
		Dvar_RegisterColor("con_outputSliderColor", 0.15f, 0.15f, 0.1f, 0.6f, 0, "Color of the console slider");
	con_outputWindowColor =
		Dvar_RegisterColor("con_outputWindowColor", 0.35f, 0.35f, 0.3f, 0.75f, 0, "Color of the console output");
	con_matchPrefixOnly = Dvar_RegisterBool("con_matchPrefixOnly", true, 0, "Only match the prefix when listing matching Dvars");
}

// The end of each frame's 2D (enhanced/client_mp/cl_scrn_mp.cpp)
void Con_DrawConsole()
{
	if (!Sys_IsMainThread())
		return;  // (as the 360 client's) the render thread draws the loading screen while the main thread is busy
	if (!con_matchPrefixOnly)
		Con_Register();
	if (!Key_IsCatcherActive(LOCAL_CLIENT_0, KEYCATCH_CONSOLE) || !cls.consoleFont)
		return;
	s_scale = Con_Scale();
	s_lineHeight = Con_LineHeight();
	R_AddCmdProjectionSet2D();
	if (con_outputVisible)
		Con_DrawOutput();
	Con_DrawInput();
}
