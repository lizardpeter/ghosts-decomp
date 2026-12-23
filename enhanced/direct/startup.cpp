// P0029: bootstrap the independent local profile from the same command line
// used by LaunchDirect.ps1. This does not touch vendor user/license state, game
// dvars, networking, client connection state, or the engine command buffer.
#include "profile.h"

#ifdef _WIN32
extern "C" __declspec(dllimport) char *GetCommandLineA();
#else
extern "C" char *GetCommandLineA();
#endif
extern "C" void Iw6DirectStartupMilestone(const char *);

namespace
{
// The launcher emits ASCII commands, including a quoted player name. Parse
// tokens (not substrings) to avoid mistaking +direct_player within a path or
// quoted argument for a command. Quoted arguments must be terminated.
int NextToken(const char *&cursor, const char *end, char *out, unsigned capacity)
{
    while (cursor < end && (*cursor == ' ' || *cursor == '\t')) ++cursor;
    if (cursor == end || !*cursor) return 0;
    bool quoted = false;
    unsigned count = 0;
    while (cursor < end && *cursor)
    {
        const char c = *cursor;
        if (c == '"') { quoted = !quoted; ++cursor; continue; }
        if (!quoted && (c == ' ' || c == '\t')) break;
        if (count + 1 >= capacity) return -1;
        out[count++] = c;
        ++cursor;
    }
    if (quoted || !count) return -1;
    out[count] = 0;
    return 1;
}
bool Same(const char *a, const char *b)
{
    while (*a && *b && *a == *b) { ++a; ++b; }
    return *a == *b;
}
}

extern "C" int Iw6DirectLoadStartupProfile()
{
    const char *command = GetCommandLineA();
    if (!command) return 0;
    const char *end = command;
    // A bounded command-line scan prevents unexpected unlimited reads.
    for (unsigned length = 0; length < 8192; ++length)
    {
        if (!*end) break;
        ++end;
    }
    if (end == command || *end) return 0;
    const char *cursor = command;
    char token[1024];
    char id[32] = {};
    char name[64] = {};
    unsigned matches = 0;
    for (unsigned tokens = 0; tokens < 256; ++tokens)
    {
        const int found = NextToken(cursor, end, token, sizeof(token));
        if (!found) break;
        if (found < 0) return 0;
        if (!Same(token, "+direct_player")) continue;
        if (++matches != 1) return 0;
        if (NextToken(cursor, end, id, sizeof(id)) != 1) return 0;
        if (NextToken(cursor, end, name, sizeof(name)) != 1) return 0;
    }
    if (cursor < end && *cursor) return 0; // too many tokens or incomplete scan
    if (matches != 1 || !Iw6DirectPlayerConfigure(id, name)) return 0;
    // The engine may not yet have registered its own name dvar. Its normal
    // direct_player command can synchronise those later without affecting us.
    Iw6DirectStartupMilestone("IW6D:LOCAL_PROFILE_PREPARED");
    return 1;
}

// P0062: 140548F80 Sys_DefaultHomePath, which answers null (the installation folder). fs_homepath is a start-up-only
// dvar, registered with this default before Com_Init runs the command line, and this build has no early pass over the
// line's +set commands: by the time "+set fs_homepath" runs the dvar refuses it. So its value is the default. Without
// it every profile's configs and stats would be in the installation.
extern "C" const char *Iw6DirectHomePath()
{
    static char path[200]; // leaves room for "/players2/<file>" in the engine's 256-byte paths
    const int count = *(int *)0x146A7E7C0;                      // com_numConsoleLines
    const char *const *const lines = (const char *const *)0x146A7E7D0; // com_consoleLines
    const char *result = nullptr;
    for (int i = 0; i < count && i < 32; ++i)
    {
        char word[16], name[32], value[sizeof(path)];
        const char *cursor = lines[i], *end = cursor;
        while (*end && *end != '\n') ++end;
        if (NextToken(cursor, end, word, sizeof(word)) != 1 || !Same(word, "set") ||
            NextToken(cursor, end, name, sizeof(name)) != 1 || !Same(name, "fs_homepath") ||
            NextToken(cursor, end, value, sizeof(value)) != 1) continue;
        unsigned int n = 0;
        do path[n] = value[n]; while (value[n++]);
        result = path;
    }
    return result;
}

// P0062: FS_Startup (14052E070) adds "players2" to the search path under fs_basepath only, while the configs are written
// to fs_homepath/players2 (Com_WriteConfiguration): with a folder of its own, a profile's settings and key bindings were
// saved and never read back. This takes the place of its call FS_AddGameDirectory(fs_homepath, "main"), made only when
// the two paths differ. The search path grows at its head, so the profile's folder is searched before the installation's.
extern "C" void Iw6DirectAddHomeDirectory(const char *home, const char *dir)
{
    ((void (*)(const char *, const char *, int, int))0x14052BEB0)(home, "players2", 0, 0); // FS_AddSearchPath
    ((void (*)(const char *, const char *))0x14052C1A0)(home, dir);                         // FS_AddGameDirectory
}
