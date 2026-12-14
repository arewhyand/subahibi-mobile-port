/*
 * This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * database.c - the global database file "BGI.gdb" (inc/bgi/sysobj/database.h)
 *
 * Decoded layout of the file (SDC-encoded on disk):
 *
 *     +000000  window left, top (screen coordinates of the window rectangle)
 *     +000008  the first 0x400 bytes of global memory
 *     +000408  the system area (0x40000 bytes; 0x100000 from 1.616 on, which
 *              moves the sections below up by 0xC0000)
 *     +040408  the name table (GNAME_COUNT * GNAME_SIZE)
 *     +060408  GDB_MAXGROUPS flag-group records {name[0x18], bits, dataOffset}
 *     +070408  the concatenated flag bytes, dataOffset relative to here
 *
 * Original FVHD stores a BURIKO GDB 3.00 image inside the same SDC
 * container. Its names and flags are packed rather than fixed-slot.
 * Both layouts are accepted in FVHD, and imports retain their layout.
 */
#include "bgi/sysobj/database.h"
#include "bgi/sysobj/names.h"
#include "bgi/sysobj/flags.h"
#include "bgi/sysobj/strtables.h"
#include "bgi/codec.h"
#include "bgi/file.h"
#include "bgi/error.h"
#include "bgi/display.h"
#include "bgi/sys.h"
#include "bgi/msg.h"
#include "bgi/os.h"
#include "bgi/version.h"
#include "bgi/engine.h"
#include <stdlib.h>

#define GDB_FILE      "BGI.gdb"
#define GDB_GLOBALS   0x008                        // offset of the global-memory prefix (after the window position)
#define GDB_SYSAREA   0x408                        // offset of the system area
#define GDB_NAMES     (GDB_SYSAREA + gSysAreaSize) // offset of the name table
#define GDB_FLAGS     (GDB_NAMES + 0x20000)        // offset of the flag-group records
#define GDB_FLAGDATA  (GDB_FLAGS + 0x10000)        // offset of the flag bytes
#define GDB_MAXGROUPS 0x800                        // flag-group records in the file (and groups the manager holds)
#define GDB_WORK      0x2000000                    // the work buffer (the decoded file never exceeds it)
#define GDB_STORED_LIMIT (GDB_WORK * 2)             // includes the SDC header and worst-case literals
#define GDB_FVHD_SYS_CAPACITY 0x100000
#define GDB_MISSING   0x80000001u
#define GDB_DAMAGED   0x80000002u
#define GDB_FVHD_MAGIC "BURIKO GDB 3.00" // includes the terminator, 16 bytes
#define GDB_FVHD_PREFIX (sizeof GDB_FVHD_MAGIC + 3 * sizeof(uint32_t))

static int gGdbFvhdFormat; // use the imported layout on subsequent saves
static int gGdbLoadRejected; // preserve an unreadable database for recovery

typedef struct GdbFlagRec // one flag-group record of the file
{
	char name[0x18];     // the group's name, NUL-terminated
	uint32_t bits;       // flags in the group; 0 marks an unused record
	uint32_t dataOffset; // of the bits, from the start of the flag bytes
} GdbFlagRec_t;

/* Where the database lives: next to the game until 1.69 build 444; from
 * build 451 on in the directory "80 39" set (gAltDir), which is the user's
 * data folder in those games). If no alternative directory was selected,
 * qualify the name with the base directory, just as WriteTextFile does.
 * This also makes reads honor the Apple host's save-path redirection. */
static void GdbPath(char* out)
{
	if(gEngine->gen >= GEN_1_69_451)
		sprintf(out, "%s%s", gAltDir[0] ? gAltDir : gBaseDir, GDB_FILE);
	else
		strcpy(out, GDB_FILE);
}

static uint8_t* GdbDecode(const uint8_t* encoded, uint32_t size, uint32_t* decodedSize)
{
	uint8_t* db;
	uint32_t output;
	if(size < sizeof(SdcHeader_t) || size > GDB_STORED_LIMIT || !SdcIsFormat(encoded))
		return NULL;
	output = SdcOutSize(encoded);
	if(output == 0 || output > GDB_WORK)
		return NULL;
	db = (uint8_t*)BGI_Alloc(output);
	*decodedSize = SdcDecodeSized(db, output, encoded, size);
	if(*decodedSize == 0)
	{
		BGI_Free(db);
		return NULL;
	}
	return db;
}

/* Read and validate the SDC container from one open file. The older
 * builds still check the alternate directory when the base file is absent. */
static uint32_t GdbRead(uint8_t** decoded, uint32_t* decodedSize)
{
	char path[0x210];
	OsFile_t* file;
	uint8_t *encoded, *db;
	uint32_t size, output;
	if(gEngine->gen < GEN_1_69_451)
		snprintf(path, sizeof path, "%s%s", gBaseDir, GDB_FILE);
	else
		GdbPath(path);
	file = OS_FileOpenRead(path);
	if(!file && gEngine->gen < GEN_1_69_451 && gAltDir[0])
	{
		snprintf(path, sizeof path, "%s%s", gAltDir, GDB_FILE);
		file = OS_FileOpenRead(path);
	}
	if(!file)
		return GDB_MISSING;
	size = OS_FileSize(file);
	if(size < sizeof(SdcHeader_t) || size > GDB_STORED_LIMIT)
	{
		OS_FileClose(file);
		return GDB_DAMAGED;
	}
	encoded = (uint8_t*)BGI_Alloc(size);
	output = OS_FileRead(file, encoded, size);
	OS_FileClose(file);
	db = output == size ? GdbDecode(encoded, size, decodedSize) : NULL;
	BGI_Free(encoded);
	if(!db)
		return GDB_DAMAGED;
	if(getenv("BGI_LOAD_TRACE"))
		fprintf(stderr, "load -:%s %u bytes\n", GDB_FILE, size);
	*decoded = db;
	return 0;
}

static void GdbWriteU32(uint8_t** pos, uint32_t value)
{
	memcpy(*pos, &value, sizeof value);
	*pos += sizeof value;
}

/* Write the original sectioned layout so imported names stay full length. */
static uint8_t* GdbImageFvhd(int wx, int wy, uint32_t* size)
{
	uint32_t count = 0, i, capacity = FlagMgr_Capacity(gFlagMgr);
	int namesSize = StrTab_Gather(NULL, GNAME_TABLE);
	uint64_t total = GDB_FVHD_PREFIX + 4 * sizeof(uint32_t) + 0x400 + gSysAreaSize;
	uint8_t *db, *pos;
	if(namesSize < 0)
		return NULL;
	total += namesSize;
	for(i = 0; i < capacity; i++)
	{
		const FlagGroup_t* group = FlagMgr_Group(gFlagMgr, i);
		if(group->bits)
		{
			total += strlen(group->name) + 1 + sizeof(uint32_t) + FlagBytes(group->bits);
			count++;
		}
	}
	if(total > GDB_WORK)
		return NULL;
	*size = (uint32_t)total;
	db = (uint8_t*)BGI_Alloc(*size);
	memcpy(db, GDB_FVHD_MAGIC, sizeof GDB_FVHD_MAGIC);
	pos = db + sizeof GDB_FVHD_MAGIC;
	GdbWriteU32(&pos, *size);
	GdbWriteU32(&pos, (uint32_t)wx);
	GdbWriteU32(&pos, (uint32_t)wy);
	GdbWriteU32(&pos, 0x400);
	memcpy(pos, gGlobalMem, 0x400);
	pos += 0x400;
	GdbWriteU32(&pos, gSysAreaSize);
	memcpy(pos, gSysArea, gSysAreaSize);
	pos += gSysAreaSize;
	GdbWriteU32(&pos, (uint32_t)StrTab_Count(GNAME_TABLE));
	pos += StrTab_Gather((char*)pos, GNAME_TABLE);
	GdbWriteU32(&pos, count);
	for(i = 0; i < capacity; i++)
	{
		const FlagGroup_t* group = FlagMgr_Group(gFlagMgr, i);
		if(group->bits)
		{
			size_t nameSize = strlen(group->name) + 1;
			uint32_t bytes = FlagBytes(group->bits);
			memcpy(pos, group->name, nameSize);
			pos += nameSize;
			GdbWriteU32(&pos, group->bits);
			memcpy(pos, group->data, bytes);
			pos += bytes;
		}
	}
	return db;
}

static uint8_t* GdbImageFlat(int wx, int wy, uint32_t* size)
{
	uint8_t* db = (uint8_t*)BGI_Alloc(GDB_WORK);
	GdbFlagRec_t* rec = (GdbFlagRec_t*)(db + GDB_FLAGS);
	uint32_t dataOff = 0, i;

	memcpy(db + 0, &wx, 4);
	memcpy(db + 4, &wy, 4);
	memcpy(db + GDB_GLOBALS, gGlobalMem, 0x400);
	memcpy(db + GDB_SYSAREA, gSysArea, gSysAreaSize);
	GName_ToSlots((char(*)[GNAME_SIZE])(db + GDB_NAMES));

	for(i = 0; i < GDB_MAXGROUPS; i++, rec++)
	{
		const FlagGroup_t* g = i < FlagMgr_Capacity(gFlagMgr) ? FlagMgr_Group(gFlagMgr, i) : NULL;
		memset(rec, 0, sizeof *rec);
		if(g && g->bits != 0)
		{
			uint32_t n = FlagBytes(g->bits);
			if(n > GDB_WORK - GDB_FLAGDATA - dataOff)
			{
				BGI_Free(db);
				return NULL;
			}
			strcpy(rec->name, g->name);
			rec->bits = g->bits;
			rec->dataOffset = dataOff;
			memcpy(db + GDB_FLAGDATA + dataOff, g->data, n);
			dataOff += n;
		}
	}
	*size = GDB_FLAGDATA + dataOff;
	return db;
}

/* Encode and replace the file only after a complete serialization. */
int GlobalDB_Save(void)
{
	uint8_t *db, *enc;
	uint32_t total, encSize;
	int wx, wy, ww, wh, ok = 0;
	if(gGdbLoadRejected)
		return 0;
	OS_WindowGetRect(&wx, &wy, &ww, &wh);
	db = gGdbFvhdFormat ? GdbImageFvhd(wx, wy, &total) : GdbImageFlat(wx, wy, &total);
	if(!db)
		return 0;

	enc = (uint8_t*)BGI_Alloc(total * 2);
	encSize = SdcEncode(enc, db, total);
	if(encSize == 0)
	{
		WriteTextFile("BGIError.txt", db, total);
		ShowErrorBox(MSG_SDC_ENCODE_FAILED);
	}
	else
	{
		char path[0x210];
		GdbPath(path);
		ok = WriteSaveFile(path, enc, encSize);
	}
	BGI_Free(enc);
	BGI_Free(db);
	return ok;
}

static int SubahibiFlag(int flag)
{
	return (gGlobalMem[160 + flag / 8] & (1 << (flag % 8))) != 0;
}

/* Early Apple releases could lose the menu flags on restart. A surviving
 * ending or later menu entry proves its prerequisite chapters were reached.
 * Restore only that access: a Kimika ending (214) must not grant 232, which
 * requires the main ending (213). Other completion/read flags stay intact. */
static void RepairSubahibiProgress(void)
{
	int last = 229, flag, repaired = 0;
	if(!gRepairSubahibiProgress || gEngine->gen != GEN_1_647)
		return;
	if(SubahibiFlag(211))
		last = 230;
	if(SubahibiFlag(212) || SubahibiFlag(214))
		last = 231;
	if(SubahibiFlag(213))
		last = 232;
	for(flag = 230; flag <= 238; flag++)
		if(flag > last && SubahibiFlag(flag))
			last = flag;
	for(flag = 230; flag <= last; flag++)
		if(!SubahibiFlag(flag))
		{
			gGlobalMem[160 + flag / 8] |= 1 << (flag % 8);
			repaired++;
		}
	if(repaired)
		fprintf(stderr, "bgi: restored %d prerequisite chapter entries through flag %d\n", repaired, last);
}

static int GdbValidateFlat(const uint8_t* db, uint32_t size, uint32_t systemCapacity)
{
	const GdbFlagRec_t* rec;
	const uint32_t namesStart = GDB_SYSAREA + systemCapacity;
	const uint32_t groupsStart = namesStart + 0x20000;
	const uint32_t flagsStart = groupsStart + 0x10000;
	uint32_t remaining, flagSize;
	int i;
	if(size < flagsStart)
		return 0;
	for(i = 0; i < GNAME_COUNT; i++)
		if(!memchr(db + namesStart + i * GNAME_SIZE, 0, GNAME_SIZE))
			return 0;
	flagSize = remaining = size - flagsStart;
	rec = (const GdbFlagRec_t*)(db + groupsStart);
	for(i = 0; i < GDB_MAXGROUPS; i++, rec++)
	{
		uint32_t bytes;
		if(rec->bits == 0)
			continue;
		if(rec->bits > UINT32_MAX - 7 || !rec->name[0] || !memchr(rec->name, 0, sizeof rec->name))
			return 0;
		bytes = FlagBytes(rec->bits);
		if(bytes > remaining || rec->dataOffset > flagSize || bytes > flagSize - rec->dataOffset)
			return 0;
		remaining -= bytes;
	}
	return remaining == 0;
}

typedef struct GdbSection
{
	const uint8_t* data;
	uint32_t remaining;
} GdbSection_t;

static const uint8_t* GdbTake(GdbSection_t* section, uint32_t bytes)
{
	const uint8_t* data = section->data;
	if(bytes > section->remaining)
		return NULL;
	section->data += bytes;
	section->remaining -= bytes;
	return data;
}

static int GdbTakeU32(GdbSection_t* section, uint32_t* value)
{
	const uint8_t* source = GdbTake(section, sizeof *value);
	if(!source)
		return 0;
	memcpy(value, source, sizeof *value);
	return 1;
}

static const char* GdbTakeString(GdbSection_t* section)
{
	const uint8_t* end = memchr(section->data, 0, section->remaining);
	return end ? (const char*)GdbTake(section, (uint32_t)(end - section->data + 1)) : NULL;
}

static int GdbIsFvhd(const uint8_t* db, uint32_t size)
{
	return size >= sizeof GDB_FVHD_MAGIC && memcmp(db, GDB_FVHD_MAGIC, sizeof GDB_FVHD_MAGIC) == 0;
}

static int GdbFvhdHeader(const uint8_t* db, uint32_t size)
{
	uint32_t declared;
	if(size < GDB_FVHD_PREFIX)
		return 0;
	memcpy(&declared, db + sizeof GDB_FVHD_MAGIC, sizeof declared);
	return declared == size;
}

/* FVHD has window coordinates, sized global/system blocks, and two lists.
 * Each list begins with its count. Flag records hold a name, bit count,
 * and the exact bytes for those bits. Validate every field before applying it. */
static int GdbProcessFvhd(const uint8_t* db, uint32_t size, uint32_t systemCapacity,
	uint32_t groupCapacity, int restore, GdbSection_t* flags)
{
	GdbSection_t section, groups;
	const uint8_t *global, *system;
	const char* names;
	uint32_t globalSize, systemSize, nameCount, groupCount, i, bits;
	if(!GdbFvhdHeader(db, size))
		return 0;
	section.data = db + GDB_FVHD_PREFIX;
	section.remaining = size - GDB_FVHD_PREFIX;
	if(!GdbTakeU32(&section, &globalSize) || globalSize > 0x400 || !(global = GdbTake(&section, globalSize)) ||
	   !GdbTakeU32(&section, &systemSize) || systemSize > systemCapacity || !(system = GdbTake(&section, systemSize)) ||
	   !GdbTakeU32(&section, &nameCount) || nameCount > section.remaining)
		return 0;
	names = (const char*)section.data;
	for(i = 0; i < nameCount; i++)
		if(!GdbTakeString(&section))
			return 0;
	if(!GdbTakeU32(&section, &groupCount) || groupCount > groupCapacity)
		return 0;
	groups = section;
	for(i = 0; i < groupCount; i++)
	{
		const char* name = GdbTakeString(&section);
		if(!name || !name[0] || strlen(name) >= sizeof(((FlagGroup_t*)0)->name) ||
		   !GdbTakeU32(&section, &bits) || bits == 0 || bits > UINT32_MAX - 7 || !GdbTake(&section, FlagBytes(bits)))
			return 0;
	}
	if(section.remaining != 0)
		return 0;
	if(flags)
		*flags = groups;
	if(!restore)
		return 1;
	memcpy(gGlobalMem, global, globalSize);
	memset(gGlobalMem + globalSize, 0, 0x400 - globalSize);
	memcpy(gSysArea, system, systemSize);
	memset(gSysArea + systemSize, 0, gSysAreaSize - systemSize);
	StrTab_SetAll(GNAME_TABLE, (int)nameCount, names);
	FlagMgr_Clear(gFlagMgr);
	for(i = 0; i < groupCount; i++)
	{
		const char* name = GdbTakeString(&groups);
		GdbTakeU32(&groups, &bits);
		FlagMgr_RegisterWithData(gFlagMgr, name, bits, GdbTake(&groups, FlagBytes(bits)));
	}
	return 1;
}

int GlobalDB_ValidateFvhdImport(const uint8_t* encoded, uint32_t size)
{
	uint32_t decodedSize;
	uint8_t* db = GdbDecode(encoded, size, &decodedSize);
	int valid = db && GdbIsFvhd(db, decodedSize) &&
		GdbProcessFvhd(db, decodedSize, GDB_FVHD_SYS_CAPACITY, GDB_MAXGROUPS, 0, NULL);
	BGI_Free(db);
	return valid;
}

int GlobalDB_ValidateSubahibiImport(const uint8_t* encoded, uint32_t size)
{
	uint32_t decodedSize;
	uint8_t* db = GdbDecode(encoded, size, &decodedSize);
	int valid = db && (GdbIsFvhd(db, decodedSize)
		? GdbProcessFvhd(db, decodedSize, GDB_FVHD_SYS_CAPACITY, GDB_MAXGROUPS, 0, NULL)
		: GdbValidateFlat(db, decodedSize, GDB_FVHD_SYS_CAPACITY));
	BGI_Free(db);
	return valid;
}

uint8_t* GlobalDB_CopyReadFlags(const uint8_t* encoded, uint32_t size,
	const char* scene, uint32_t limit, uint32_t* bits)
{
	uint32_t decodedSize, bitCount = 0;
	uint8_t* db = GdbDecode(encoded, size, &decodedSize);
	const uint8_t* flags = NULL;
	uint8_t* result = NULL;
	*bits = 0;
	if(!db)
		return NULL;
	if(GdbIsFvhd(db, decodedSize))
	{
		GdbSection_t groups;
		if(GdbProcessFvhd(db, decodedSize, GDB_FVHD_SYS_CAPACITY, GDB_MAXGROUPS, 0, &groups))
			while(groups.remaining)
			{
				const char* name = GdbTakeString(&groups);
				GdbTakeU32(&groups, &bitCount);
				const uint8_t* data = GdbTake(&groups, FlagBytes(bitCount));
				if(strcmp(name, scene) == 0)
				{
					flags = data;
					break;
				}
			}
	}
	else if(GdbValidateFlat(db, decodedSize, GDB_FVHD_SYS_CAPACITY))
	{
		const uint8_t* records = db + GDB_SYSAREA + GDB_FVHD_SYS_CAPACITY + 0x20000;
		const GdbFlagRec_t* group = (const GdbFlagRec_t*)records;
		for(unsigned i = 0; i < GDB_MAXGROUPS; ++i, ++group)
			if(group->bits && strcmp(group->name, scene) == 0)
			{
				flags = records + 0x10000 + group->dataOffset;
				bitCount = group->bits;
				break;
			}
	}
	if(flags && limit)
	{
		*bits = BGI_MIN(bitCount, limit);
		result = BGI_Alloc(FlagBytes(*bits));
		memcpy(result, flags, FlagBytes(*bits));
	}
	BGI_Free(db);
	return result;
}

/* Validate the whole database before modifying any of the live state. */
uint32_t GlobalDB_Load(void)
{
	uint8_t* db;
	const GdbFlagRec_t* rec;
	uint32_t size, result = GdbRead(&db, &size);
	int i;
	if(result != 0)
	{
		gGdbLoadRejected = result == GDB_DAMAGED;
		return result;
	}
	gGdbLoadRejected = 1;
	if(GdbIsFvhd(db, size))
	{
		int restored = gEngine->gen == GEN_1_647 &&
			GdbProcessFvhd(db, size, gSysAreaSize, FlagMgr_Capacity(gFlagMgr), 1, NULL);
		BGI_Free(db);
		if(!restored)
			return GDB_DAMAGED;
		gGdbFvhdFormat = 1;
		gGdbLoadRejected = 0;
		RepairSubahibiProgress();
		return 0;
	}
	if(!GdbValidateFlat(db, size, gSysAreaSize))
	{
		BGI_Free(db);
		return GDB_DAMAGED;
	}
	memcpy(gGlobalMem, db + GDB_GLOBALS, 0x400);
	memcpy(gSysArea, db + GDB_SYSAREA, gSysAreaSize);
	GName_FromSlots((const char(*)[GNAME_SIZE])(db + GDB_NAMES));
	FlagMgr_Clear(gFlagMgr);
	rec = (const GdbFlagRec_t*)(db + GDB_FLAGS);
	for(i = 0; i < GDB_MAXGROUPS; i++, rec++)
		if(rec->bits != 0)
			FlagMgr_RegisterWithData(gFlagMgr, rec->name, rec->bits, db + GDB_FLAGDATA + rec->dataOffset);
	BGI_Free(db);
	gGdbFvhdFormat = 0;
	gGdbLoadRejected = 0;
	RepairSubahibiProgress();
	return 0;
}

/* The saved window position, accepted only while a window of the
 * picture size plus its frame still fits on the screen from there. */
int SavedWindowPos_Load(int* x, int* y)
{
	uint8_t* db;
	uint32_t size;
	int ok = 0;
	int fvhd;

	if(GdbRead(&db, &size) != 0)
		return 0;
	fvhd = GdbIsFvhd(db, size);
	if(fvhd ? GdbFvhdHeader(db, size) : size >= GDB_FLAGDATA)
	{
		int sw, sh, fw, fh, px, py, maxX, maxY, winW, winH;
		const uint8_t* coords = db + (fvhd ? sizeof GDB_FVHD_MAGIC + sizeof(uint32_t) : 0);
		OS_ScreenSize(&sw, &sh);
		OS_FrameMetrics(&fw, &fh);
		Display_GetPictureSize(&winW, &winH);
		maxX = sw - winW - fw;
		maxY = sh - winH - fh;
		memcpy(&px, coords, 4);
		memcpy(&py, coords + 4, 4);
		if(px >= 0 && px <= maxX && py >= 0 && py <= maxY)
		{
			*x = px;
			*y = py;
			ok = 1;
		}
	}
	BGI_Free(db);
	return ok;
}

// Clear the system area, create the flag manager, empty the names (both storages, names.h).
void SysArea_Init(void)
{
	gGdbFvhdFormat = 0;
	gGdbLoadRejected = 0;
	memset(gSysArea, 0, gSysAreaSize);
	gFlagMgr = FlagMgr_New(GDB_MAXGROUPS);
	memset(gNameTable, 0, sizeof gNameTable);
	StrTab_Remove(GNAME_TABLE);
}

void SysArea_Shutdown(void)
{
	if(gFlagMgr)
	{
		FlagMgr_Delete(gFlagMgr);
		gFlagMgr = NULL;
	}
}
