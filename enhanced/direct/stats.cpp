// P0061: the player's stats come from this machine.
//
// The Store game keeps them in Demonware's user storage as two files, "mpdata" (mp/playerdata.def) and "mpdataex"
// (mp/playerdata_ex.def), and CL_MapLoading (140315D70) doesn't go on until they have been fetched: 14044EF90 loops
// until the lobby service is connected, which it never is here (dwGetLobbyService answers null, P0006).
//
// Only the transfer is replaced. The files hold what the engine uploads (the CRC-32 of the stats, then the stats
// compressed) and live in fs_homepath/players2, beside the game's configs. The engine's own completion functions,
// 14045E1C0 and 14045DF40, still do everything with them: decompress, check the CRC and the definition's version,
// convert, and build the default stats when Demonware's "no such file" is the answer. So the two "stats received"
// flags are set by the engine, when there are stats.
#include "stats.h"

// dllimport: recon.dll's own import; the others go through the exe's import table
extern "C" __declspec(dllimport) void *CreateFileA(
    const char *, unsigned int, unsigned int, void *, unsigned int, unsigned int, void *);
extern "C" int ReadFile(void *, void *, unsigned int, unsigned int *, void *);
extern "C" int WriteFile(void *, const void *, unsigned int, unsigned int *, void *);
extern "C" int CloseHandle(void *);
extern "C" int DeleteFileA(const char *);
extern "C" __declspec(dllimport) int MoveFileExA(const char *, const char *, unsigned int);
extern "C" __declspec(dllimport) int FlushFileBuffers(void *);
extern "C" __declspec(dllimport) unsigned int GetLastError();
extern "C" __declspec(dllimport) void OutputDebugStringA(const char *);

namespace
{
template<class T> T &State(unsigned long long address) { return *(T *)address; }

constexpr unsigned int STATS_SIZE = 0x93FC;     // mp/playerdata.def
constexpr unsigned int LOADOUTS_SIZE = 0x2414;  // mp/playerdata_ex.def
constexpr int TASK_READ_STATS = 3;
constexpr int TASK_READ_LOADOUTS = 5;
constexpr int BD_NO_ERROR = 0;
constexpr int BD_NO_FILE = 1000;
constexpr int TASK_COMPLETE = 1;
constexpr int TASK_ERROR = 2;
constexpr int ASSET_TYPE_RAWFILE = 0x2C;
constexpr int ASSET_TYPE_STRUCTURED_DATA_DEF = 0x30;
constexpr int LOADED_UI = 2;                    // DB_GetLoadedFlags: ui_mp and the front end's zones

// dwFileTask, the fields the stats use
struct FileTask
{
    const char *name;
    int error;
    unsigned int fileSize;
    char _10[0x198 - 0x10];
    unsigned int bufferSize;
    unsigned char *buffer;
};
static_assert(__builtin_offsetof(FileTask, bufferSize) == 0x198 && __builtin_offsetof(FileTask, buffer) == 0x1A0, "");

// Addresses, not references: nothing runs recon.dll's static initializers.
// One controller's storage; the exe has room for one (0x17068 bytes from 146A55AB0). All of it is byte-packed.
unsigned char *const statsFile = (unsigned char *)0x146A55AB0;     // CRC, then the stats
unsigned char *const stats = statsFile + 4;
constexpr unsigned long long HAVE_STATS = 0x146A5EEB0;
constexpr unsigned long long RETRY_WRITE = 0x146A5EEB1;
constexpr unsigned long long WRITE_NEEDED = 0x146A5EEB2;
unsigned char *const statsPacked = (unsigned char *)0x146A5EEB8;    // CRC, then the stats compressed
unsigned char *const loadoutsFile = (unsigned char *)0x146A682BC;
unsigned char *const loadouts = loadoutsFile + 4;
constexpr unsigned long long HAVE_LOADOUTS = 0x146A6A6D4;
unsigned char *const loadoutsPacked = (unsigned char *)0x146A6A6D8;
constexpr unsigned long long STATS_TASK = 0x146A6CB00, LOADOUTS_TASK = 0x146A6CB10;
void *const storageTasks = (void *)0x146A76C50;

const char statsName[] = "mpdata";
const char loadoutsName[] = "mpdataex";
// A file that is there but can't be read isn't "no file": the session runs on default stats, but they must not
// replace the player's.
bool keepFiles;

int TaskInProgress(int type, int controller)
{
    return ((unsigned char (*)(void *, int, int))0x14045F4C0)(storageTasks, type, controller);
}
unsigned char *NewTask(int controller, int type)
{
    return ((unsigned char *(*)(void *, unsigned char, int))0x14045F3B0)(storageTasks, (unsigned char)controller, type);
}
void ClearTask(void *task) { ((void (*)(void *))0x14045F1C0)(task); }

// false when the path is too long for the engine's 256 bytes: FS_BuildOSPath makes that a fatal error.
bool Path(const char *name, const char *suffix, char (&path)[256])
{
    const char *home = State<const char *>(State<unsigned long long>(0x149B041F0) + 0x10);  // fs_homepath
    char file[32];
    unsigned int homeLength = 0, length = 0;
    while (home[homeLength]) ++homeLength;
    for (; *name; ++name) file[length++] = *name;
    for (; *suffix; ++suffix) file[length++] = *suffix;
    file[length] = 0;
    if (homeLength + 8 + length + 3 > 255) return false;
    ((void (*)(const char *, const char *, const char *, char *))0x14052C210)(home, "players2", file, path);
    return true;
}

// Leaves the file in the task's buffer, and Demonware's answer in its error and size.
void Read(FileTask *task)
{
    task->error = BD_NO_FILE;
    task->fileSize = 0;
    char path[256];
    if (!Path(task->name, "", path)) { keepFiles = true; return; }
    void *file = CreateFileA(path, 0x80000000, 1, nullptr, 3, 0, nullptr);  // GENERIC_READ, share read, OPEN_EXISTING
    if (file == (void *)-1)
    {
        const unsigned int why = GetLastError();
        if (why != 2 && why != 3) keepFiles = true;  // ERROR_FILE_NOT_FOUND, ERROR_PATH_NOT_FOUND
        return;
    }
    unsigned int count = 0, more = 0;
    unsigned char extra;
    const bool read = ReadFile(file, task->buffer, task->bufferSize, &count, nullptr) &&
                      ReadFile(file, &extra, 1, &more, nullptr);
    CloseHandle(file);
    if (!read) { keepFiles = true; return; }
    task->error = BD_NO_ERROR;
    // The engine takes a size over the buffer's as a corrupt file. A file with no stats after its CRC is one too:
    // four bytes alone would be Demonware's message that it reset the stats online.
    task->fileSize = more || count <= 4 ? task->bufferSize + 1 : count;
}

// A crash or a full disk must not cost the player's stats: written beside the old file, then moved over it.
bool Write(const char *name, const unsigned char *data, unsigned int size)
{
    char path[256], fresh[256];
    if (!Path(name, "", path) || !Path(name, ".new", fresh)) return false;
    void *file = CreateFileA(fresh, 0x40000000, 0, nullptr, 2, 0, nullptr);  // GENERIC_WRITE, CREATE_ALWAYS
    if (file == (void *)-1)
    {
        // The first write in a new fs_homepath: the engine's own open for writing makes the folders.
        char newName[32];
        unsigned int n = 0;
        for (const char *s = name; *s; ++s) newName[n++] = *s;
        for (const char *s = ".new"; *s; ++s) newName[n++] = *s;
        newName[n] = 0;
        const long long handle = ((long long (*)(const char *, const char *, int))0x14052D2F0)(newName, "players2", 0);
        if (handle) ((void (*)(long long))0x14052C580)(handle);
        file = CreateFileA(fresh, 0x40000000, 0, nullptr, 2, 0, nullptr);
        if (file == (void *)-1) return false;
    }
    unsigned int written = 0;
    bool good = WriteFile(file, data, size, &written, nullptr) && written == size;
    good = FlushFileBuffers(file) && good;
    good = CloseHandle(file) && good;
    good = good && MoveFileExA(fresh, path, 1 | 8);  // REPLACE_EXISTING, WRITE_THROUGH
    if (!good) DeleteFileA(fresh);
    return good;
}

unsigned int Pack(const unsigned char *data, unsigned int size, unsigned char *packed)
{
    const int length = ((int (*)(const void *, unsigned int, void *, int))0x14044E130)(data, size, packed + 4, (int)size);
    if (length < 1) return 0;
    const unsigned int *const table = (const unsigned int *)0x140BC9090;  // g_crc32Table
    unsigned int crc = 0xFFFFFFFF;
    for (unsigned int i = 0; i < size; ++i) crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    crc = ~crc;
    for (int i = 0; i < 4; ++i) packed[i] = (unsigned char)(crc >> (8 * i));
    return (unsigned int)length + 4;
}

bool Start(int controller)
{
    if (controller != 0) return false;
    if (TaskInProgress(TASK_READ_STATS, controller) || TaskInProgress(TASK_READ_LOADOUTS, controller)) return true;
    State<unsigned char>(HAVE_LOADOUTS) = 0;
    State<unsigned char>(HAVE_STATS) = 0;
    if (State<int>(0x143E96890) >= 3) return false;  // the engine refuses to change stats while connected
    unsigned char *const first = NewTask(controller, TASK_READ_STATS);
    if (!first) return false;
    unsigned char *const second = NewTask(controller, TASK_READ_LOADOUTS);
    if (!second) { ClearTask(first); return false; }
    keepFiles = false;
    FileTask *const statsTask = State<FileTask *>(STATS_TASK), *const loadoutsTask = State<FileTask *>(LOADOUTS_TASK);
    loadoutsTask->name = loadoutsName;
    loadoutsTask->bufferSize = LOADOUTS_SIZE + 4;
    loadoutsTask->buffer = loadoutsFile;
    *(FileTask **)(second + 0x58) = loadoutsTask;
    Read(loadoutsTask);
    statsTask->name = statsName;
    statsTask->bufferSize = STATS_SIZE + 4;
    statsTask->buffer = statsFile;
    *(FileTask **)(first + 0x58) = statsTask;
    Read(statsTask);
    OutputDebugStringA(statsTask->error ? "IW6D:LOCAL_STATS_DEFAULT" : "IW6D:LOCAL_STATS_READ");
    return true;
}

bool Loaded(int type, const char *name)
{
    return !((unsigned char (*)(int, const char *))0x14036D3A0)(type, name);  // DB_IsXAssetDefault
}
}

// The front end is up and what the default stats are made from is loaded.
extern "C" int Iw6LocalStatsReady()
{
    return (((int (*)())0x14036CCC0)() & LOADED_UI) && State<void *>(0x143AF5CF0) &&
           Loaded(ASSET_TYPE_STRUCTURED_DATA_DEF, "mp/playerdata.def") &&
           Loaded(ASSET_TYPE_STRUCTURED_DATA_DEF, "mp/playerdata_ex.def") &&
           Loaded(ASSET_TYPE_RAWFILE, "mp/stats_init.cfg");
}
extern "C" int Iw6LocalHaveStats() { return State<unsigned char>(HAVE_STATS) && State<unsigned char>(HAVE_LOADOUTS); }

// 14045DC40 LiveStorage_DownloadStats. The front end calls it every frame until there are stats, from its first
// frame on. Demonware never answered that early; a local file would, before the zones the stats need are loaded.
extern "C" void Iw6LocalDownloadStats(int controller)
{
    if (Iw6LocalStatsReady()) Start(controller);
}

// 1405D9200 dwFetchFileComplete. Any other file has no request behind it here, so it fails as the original does.
extern "C" int Iw6LocalFetchFileComplete(void *task, const FileTask *file)
{
    if (file && (file->name == statsName || file->name == loadoutsName))
        return file->error == BD_NO_ERROR ? TASK_COMPLETE : TASK_ERROR;
    ClearTask(task);
    return TASK_ERROR;
}

// 14044EF90: stats, now. The original waits here for Demonware to connect.
extern "C" void Iw6LocalGetStats(int controller)
{
    if (Iw6LocalHaveStats()) return;
    ((void (*)())0x14064C5A0)();                 // R_BeginRemoteScreenUpdate
    if (Start(controller)) ((void (*)(int))0x14045DEC0)(controller);  // LiveStorage_FinishDownloadingStats
    ((void (*)())0x14064C6E0)();                 // R_EndRemoteScreenUpdate
    ((void (*)(int))0x1405F2920)(0);             // closes popup_gettingdata
    if (!Iw6LocalHaveStats())
        ((void (*)(int, const char *, ...))0x14045FB30)(1, "The player's stats couldn't be loaded\n");
}

// 14044B8A0: the copy of the stats that the client compares with while it is connected. It had the same wait inlined.
extern "C" void Iw6LocalCacheStats(int localClient)
{
    const int controller = ((int (*)(int))0x140345180)(localClient);
    if (controller != 0) return;
    if (!State<unsigned char>(0x146A785E8)) State<unsigned char>(0x146A785E8) = 1;
    Iw6LocalGetStats(controller);
    if (!State<unsigned char>(HAVE_STATS)) return;
    State<int>(0x146A6CB28) = 1;
    unsigned char *const copy = (unsigned char *)0x146A6CB30;
    for (unsigned int i = 0; i < STATS_SIZE; ++i) copy[i] = stats[i];
}

// 14045E9B0: the upload. The original leaves changed stats marked for a retry when it isn't logged on; so does a
// failed write here, and the front end's frame tries again with the engine's back-off (14045E640).
extern "C" void Iw6LocalSaveStats(int controller)
{
    if (controller != 0 || !State<unsigned char>(HAVE_STATS) || !State<unsigned char>(WRITE_NEEDED) || keepFiles) return;
    const unsigned int size = Pack(stats, STATS_SIZE, statsPacked);
    const unsigned int loadoutsSize = State<unsigned char>(HAVE_LOADOUTS) ? Pack(loadouts, LOADOUTS_SIZE, loadoutsPacked) : 0;
    if (!size || (State<unsigned char>(HAVE_LOADOUTS) && !loadoutsSize) || !Write(statsName, statsPacked, size) ||
        (State<unsigned char>(HAVE_LOADOUTS) && !Write(loadoutsName, loadoutsPacked, loadoutsSize)))
    {
        State<unsigned char>(RETRY_WRITE) = 1;
        return;
    }
    State<unsigned char>(RETRY_WRITE) = 0;
    State<unsigned char>(WRITE_NEEDED) = 0;
    OutputDebugStringA("IW6D:LOCAL_STATS_SAVED");
}
