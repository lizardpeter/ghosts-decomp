// database/: the fastfile loader's types (PS4/Xbox One server PDB layouts; the Store build uses the same ones,
// docs/fastfiles.md).
#pragma once

typedef unsigned char byte_t;

#include "database/xasset_type.h"

enum
{
	XFILE_BLOCK_TEMP = 0,
	XFILE_BLOCK_PHYSICAL = 1,
	XFILE_BLOCK_RUNTIME = 2,
	XFILE_BLOCK_VIRTUAL = 3,
	XFILE_BLOCK_LARGE = 4,
	XFILE_BLOCK_CALLBACK = 5,
	XFILE_BLOCK_SCRIPT = 6,
	MAX_XFILE_COUNT = 7,
};

enum DB_CompressorType
{
	DB_COMPRESSOR_INVALID = -1,
	DB_COMPRESSOR_ZLIB = 0,
	DB_COMPRESSOR_LZX = 1,
	DB_COMPRESSOR_PASSTHROUGH = 2,
};

enum scr_string_t
{
};

// A pointer in the stream: 0, an offset packed by DB_GetPackedOffsetStreamPos, or one of these markers.
#define DB_PTR_INLINE ((unsigned long long)0xFDFDFDFFFFFFFFFFull)   // the data follows in the stream
#define DB_PTR_INSERT ((unsigned long long)0xFDFDFDFFFFFFFFFEull)   // follows, and reserves an alias slot

struct XBlock  // 0x10
{
	unsigned char *data;
	unsigned long long size;
};

struct XZoneMemory  // 0x70
{
	XBlock blocks[MAX_XFILE_COUNT];
};

struct XFile  // 0x48: the first bytes of the decompressed zone
{
	unsigned long long size;
	unsigned long long externalSize;
	unsigned long long blockSize[MAX_XFILE_COUNT];
};

struct StreamPosInfo  // 0x10
{
	unsigned char *pos;
	unsigned int index;
};

struct ScriptStringList  // 0x10
{
	int count;
	const char **strings;
};

union XAssetHeader
{
	void *data;
	const char **name;  // most types start with their name; see DB_GetXAssetName for the others
};

struct XAsset  // 0x10
{
	XAssetType type;
	XAssetHeader header;
};

struct XGfxGlobals;

struct XGlobals  // 0x8
{
	XGfxGlobals *gfxGlobals;
};

struct XAssetList  // 0x28
{
	ScriptStringList stringList;
	int assetCount;
	XAsset *assets;
	XGlobals *globals;
};

struct DBFile  // 0x58
{
	void *handle;
	unsigned long long memoryBufferSize;
	unsigned char *memoryBuffer;
	char name[64];
};

// A streamed image row of the fastfile header (docs/fastfiles.md 11): where one stream level of an image is.
struct StreamImageRow  // 0x18
{
	unsigned short localized;  // the pak is <language>_imagefile<N>.pak
	unsigned short fileIndex;  // N; 0: the fastfile itself (sub_1403497F0)
	unsigned int pad;
	unsigned long long offset;  // the level's zlib stream: [offset, end) of the file
	unsigned long long end;     // 0: no such level
};

// An image pak opened for streamed images (Load_ImageStream; the index is read by sub_140375350)
struct DBImageFile  // 0x70
{
	DBFile file;                // handle, and name "imagefile<N>"
	unsigned int indexCount;    // +0x58: the pak's decrypted index (sub_140375350)
	unsigned int pad5C;
	void *index;                // +0x60
	bool used;                  // +0x68: a zone being loaded has rows in it
	unsigned char pad69;
	unsigned short localized;   // +0x6A
	unsigned short fileIndex;   // +0x6C
	unsigned short pad6E;
};

// Load_ImageStream's per-image entry: one per stream level
struct DBImageStreamLevel  // 0x18
{
	unsigned long long offset;
	unsigned long long end;
	DBFile *file;  // null when the level has no row
};

// stream (db_stream.cpp, db_stream_load.cpp, db_fastfile_pointer.cpp)
extern unsigned char *g_streamPos;
extern unsigned char *g_streamPosArray[MAX_XFILE_COUNT];
extern unsigned int g_streamPosIndex;
extern XZoneMemory *g_streamZoneMem;

void DB_InitStreams(XZoneMemory *mem);
void DB_PushStreamPos(unsigned int index);
void DB_PopStreamPos();
unsigned char *DB_InsertPointer();
void Load_Stream(bool atStreamStart, void *ptr, unsigned long long size);
void DB_ConvertOffsetToAlias(unsigned long long *data);
void DB_ConvertOffsetToPointer(unsigned long long *data);
void DB_GetPackedOffsetStreamPos(unsigned long long packed, unsigned int *__restrict blockIndex,
                                 unsigned long long *__restrict offset);
void Load_XStringCustom(const char **str);
void Load_TempStringCustom(const char **str);
void Load_ScriptStringCustom(scr_string_t *var);

// file reading (db_file_load.cpp)
void DB_ReadXFile(unsigned char *pos, unsigned long long size, int flush);
void DB_ReadXFileUncompressed(unsigned char *pos, unsigned long long size);

// the generated loaders' current-object pointers (db_load: varXAssetList, varXString, ...)
extern XAssetList *varXAssetList;
extern XAsset *varXAsset;
extern ScriptStringList *varScriptStringList;
extern XGlobals **varXGlobalsPtr;
extern const char **varXString;
extern const char *varConstChar;
extern const char **varTempString;

scr_string_t SL_GetString(const char *str, unsigned int user);
