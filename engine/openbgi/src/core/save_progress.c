/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/save_progress.h"
#include "bgi/codec.h"
#include "bgi/file.h"
#include "bgi/os.h"
#include "bgi/scn.h"
#include "bgi/strutil.h"
#include "bgi/sysobj/flags.h"

enum
{
	SLOT_FRAME_SIZE = 0x1583c,
	SLOT_FRAME_LIMIT = 401,
	SLOT_STREAM_LIMIT = 32 * 1024 * 1024,
	SCENARIO_LIMIT = 4 * 1024 * 1024,
	SCENARIO_PC = 392,
	MODULE_INDEX = 0x65a0,
	MODULE_COUNT = 0x65a4,
	MODULES = 0x65a8,
	MODULE_SIZE = 48,
	MODULE_LIMIT = 32,
	MODULE_CODE_BASE = 40,
	MESSAGE = 0x140
};

typedef struct ScenarioCursor
{
	char name[SAVE_SLOT_SCENARIO_NAME];
	uint32_t offset;
} ScenarioCursor_t;

static uint32_t ReadWord(const uint8_t* data)
{
	return (uint32_t)data[0] | (uint32_t)data[1] << 8 |
		(uint32_t)data[2] << 16 | (uint32_t)data[3] << 24;
}

static void WriteWord(uint8_t* data, uint32_t value)
{
	for(unsigned i = 0; i < 4; ++i)
		data[i] = (uint8_t)(value >> (8 * i));
}

/* The original loader reads the length in the SDC header. Keep its image
 * intact, with a separate versioned footer tying the read flags to that save. */
static const uint8_t historyMagic[8] = {'S', 'U', 'B', 'A', 'R', 'D', '1', 0};

static uint32_t HistoryChecksum(const uint8_t* data, uint32_t size)
{
	uint32_t hash = 2166136261u;
	for(uint32_t i = 0; i < size; ++i)
		hash = (hash ^ data[i]) * 16777619u;
	return hash;
}

uint32_t SaveProgress_SlotPayload(const uint8_t* encoded, uint32_t size, SaveSlotHistory_t* history)
{
	*history = (SaveSlotHistory_t){0};
	if(size < sizeof(SdcHeader_t) || !SdcIsFormat(encoded))
		return 0;
	uint32_t length = ReadWord(encoded + 0x14);
	if(length > size - sizeof(SdcHeader_t))
		return 0;
	length += sizeof(SdcHeader_t);
	if(length == size)
		return length;
	if(size - length < SAVE_SLOT_HISTORY_FOOTER)
		return 0;
	const uint8_t* footer = encoded + size - SAVE_SLOT_HISTORY_FOOTER;
	uint32_t bits = ReadWord(footer + 8), profile = ReadWord(footer + 12);
	if(memcmp(footer, historyMagic, sizeof historyMagic) != 0 || bits > SAVE_SLOT_HISTORY_LIMIT ||
		profile < 1 || profile > 4 || size - length - SAVE_SLOT_HISTORY_FOOTER != FlagBytes(bits) ||
		ReadWord(footer + 16) != HistoryChecksum(encoded, size - 4))
		return 0;
	*history = (SaveSlotHistory_t){encoded + length, bits, profile};
	return length;
}

uint32_t SaveProgress_WriteHistory(uint8_t* encoded, uint32_t nativeSize, uint32_t capacity,
	uint32_t profile, const uint8_t* flags, uint32_t bits)
{
	if(bits > SAVE_SLOT_HISTORY_LIMIT || nativeSize > capacity || profile < 1 || profile > 4 || (bits && !flags))
		return 0;
	uint32_t flagBytes = FlagBytes(bits);
	if(capacity - nativeSize < flagBytes + SAVE_SLOT_HISTORY_FOOTER)
		return 0;
	uint8_t* footer = encoded + nativeSize + flagBytes;
	if(flagBytes)
		memmove(encoded + nativeSize, flags, flagBytes);
	memcpy(footer, historyMagic, sizeof historyMagic);
	WriteWord(footer + 8, bits);
	WriteWord(footer + 12, profile);
	WriteWord(footer + 16, HistoryChecksum(encoded, nativeSize + flagBytes + SAVE_SLOT_HISTORY_FOOTER - 4));
	return nativeSize + flagBytes + SAVE_SLOT_HISTORY_FOOTER;
}

static int ReadRun(const uint8_t** input, const uint8_t* end, uint32_t* value)
{
	*value = 0;
	for(unsigned shift = 0; shift <= 28 && *input < end; shift += 7)
	{
		uint8_t byte = *(*input)++;
		if(shift == 28 && byte > 15)
			return 0;
		*value |= (uint32_t)(byte & 127) << shift;
		if(!(byte & 128))
			return 1;
	}
	return 0;
}

/* The game's DCFS difference stream keeps everything unchanged during a
 * copy run. Apply literal runs to the first frame in place. That recovers
 * the checkpoint the authored loader restores, using one frame of memory. */
static const uint8_t* LastFrame(uint8_t* image, uint32_t size)
{
	if(size < sizeof(DcfsHeader_t) + SLOT_FRAME_SIZE ||
		memcmp(image, DCFS_MAGIC, 16) != 0 || ReadWord(image + 16) != SLOT_FRAME_SIZE)
		return NULL;
	uint32_t count = ReadWord(image + 20);
	if(!count || count > SLOT_FRAME_LIMIT)
		return NULL;
	uint8_t* frame = image + sizeof(DcfsHeader_t);
	const uint8_t* input = frame + SLOT_FRAME_SIZE;
	const uint8_t* end = image + size;
	for(uint32_t i = 1; i < count; ++i)
	{
		uint32_t offset = 0;
		int literal = 0;
		while(offset < SLOT_FRAME_SIZE)
		{
			uint32_t run;
			if(!ReadRun(&input, end, &run) || run > SLOT_FRAME_SIZE - offset)
				return NULL;
			if(literal)
			{
				if(run > (size_t)(end - input))
					return NULL;
				memcpy(frame + offset, input, run);
				input += run;
			}
			offset += run;
			literal = !literal;
		}
	}
	return input == end ? frame : NULL;
}

static int ReadCursor(const uint8_t* frame, ScenarioCursor_t* out)
{
	if(!frame)
		return 0;
	uint32_t index = ReadWord(frame + MODULE_INDEX), count = ReadWord(frame + MODULE_COUNT);
	if(index >= count || count > MODULE_LIMIT)
		return 0;
	const uint8_t* module = frame + MODULES + index * MODULE_SIZE;
	const uint8_t* end = memchr(module, 0, sizeof out->name);
	if(!end || end == module)
		return 0;
	/* Scene names are archive entry keys, even when the authored loader
	 * finds a loose override. Never allow a save to specify a file path. */
	for(const uint8_t* p = module; p < end; ++p)
		if(!((*p >= '0' && *p <= '9') || (*p >= 'A' && *p <= 'Z') ||
			(*p >= 'a' && *p <= 'z') || *p == '-' || *p == '_'))
			return 0;
	uint32_t pc = ReadWord(frame + SCENARIO_PC), base = ReadWord(module + MODULE_CODE_BASE);
	if(pc < base)
		return 0;
	memcpy(out->name, module, (size_t)(end - module) + 1);
	out->offset = pc - base;
	return 1;
}

static int DecodeCursor(const uint8_t* encoded, uint32_t size, ScenarioCursor_t* cursor)
{
	uint32_t decodedSize = SdcOutSize(encoded);
	if(decodedSize < sizeof(DcfsHeader_t) + SLOT_FRAME_SIZE || decodedSize > SLOT_STREAM_LIMIT)
		return 0;
	uint8_t* decoded = BGI_Alloc(decodedSize);
	int valid = SdcDecodeSized(decoded, decodedSize, encoded, size) == decodedSize &&
		ReadCursor(LastFrame(decoded, decodedSize), cursor);
	BGI_Free(decoded);
	return valid;
}

int SaveProgress_SlotScene(const uint8_t* encoded, uint32_t size, char name[SAVE_SLOT_SCENARIO_NAME])
{
	ScenarioCursor_t cursor;
	if(size < sizeof(SdcHeader_t) || !SdcIsFormat(encoded) || !DecodeCursor(encoded, size, &cursor))
		return 0;
	strcpy(name, cursor.name);
	return 1;
}

static uint8_t* ReadSlot(int steam, unsigned slot, uint32_t* size)
{
	char path[0x104];
	int pathLength = snprintf(path, sizeof path, "%sUserData\\Subarashikihibi%s%03u.sud",
		gBaseDir, steam ? "ENG" : "HD", slot);
	if(pathLength < 0 || pathLength >= (int)sizeof path)
		return NULL;
	OsFile_t* file = OS_FileOpenRead(path);
	if(!file)
		return NULL;
	uint32_t length = OS_FileSize(file);
	if(length < SAVE_SLOT_PAYLOAD + sizeof(SdcHeader_t) ||
		length > SAVE_SLOT_PAYLOAD + SLOT_STREAM_LIMIT + SAVE_SLOT_HISTORY_LIMIT / 8 + SAVE_SLOT_HISTORY_FOOTER ||
		!OS_FileSeek(file, SAVE_SLOT_PAYLOAD))
	{
		OS_FileClose(file);
		return NULL;
	}
	*size = length - SAVE_SLOT_PAYLOAD;
	uint8_t* encoded = BGI_Alloc(*size);
	uint32_t bytes = OS_FileRead(file, encoded, *size);
	OS_FileClose(file);
	if(bytes == *size)
		return encoded;
	BGI_Free(encoded);
	return NULL;
}

static uint8_t* LoadScenario(const char* name, uint32_t* size)
{
	const char* archive = "data01xxx.arc";
	uint32_t stored = GetFileSizeFast(archive, name);
	DscHeader_t header;
	if(stored < sizeof header || stored > SCENARIO_LIMIT ||
		LoadFileRange(&header, archive, name, 0, sizeof header) != 0)
		return NULL;
	*size = BGI_IsDsc(&header) ? BGI_DscOutSize(&header) : stored;
	if(*size < sizeof header || *size > SCENARIO_LIMIT)
		return NULL;
	uint8_t* scenario = BGI_Alloc(*size);
	if(LoadFileRangeDecoded(scenario, archive, name, 0, *size) == 0)
		return scenario;
	BGI_Free(scenario);
	return NULL;
}

/* This small token walk needs neither the scenario compiler nor the text
 * strings. The same limits as Scn_Load identify where the tokens end. */
static uint32_t OperandBytes(uint32_t token)
{
	switch(token)
	{
	case SCN_PUSH:
	case SCN_ADDR:
	case SCN_LOCAL:
	case SCN_STR:
	case SCN_LOAD:
	case SCN_STORE:
	case SCN_STORE2:
	case SCN_JCC:
	case SCN_ARGS:
		return 4;
	case SCN_LINE:
		return 8;
	case SCN_SRCINFO:
		return 12;
	default:
		return 0;
	}
}

static const FlagGroup_t* ReadFlags(const char* name)
{
	if(!gFlagMgr)
		return NULL;
	for(uint32_t i = 0; i < FlagMgr_Capacity(gFlagMgr); ++i)
	{
		const FlagGroup_t* group = FlagMgr_Group(gFlagMgr, i);
		if(group->bits && group->data && !strcmp(group->name, name))
			return group;
	}
	return NULL;
}

static SaveProgress_t MeasureScenario(const ScenarioCursor_t* cursor, const uint8_t* file,
	uint32_t size, SaveProgressMode_t mode, const SaveSlotHistory_t* history)
{
	if(memcmp(file, SCN_MAGIC, 28) != 0)
		return (SaveProgress_t){0};
	uint32_t header = ReadWord(file + 28);
	if(header < 8 || header >= size - 28 || header % 4)
		return (SaveProgress_t){0};
	const uint8_t* code = file + 28 + header;
	size -= header + 28;
	const FlagGroup_t* read = mode == SAVE_PROGRESS_CHAPTER_COMPLETION ?
		ReadFlags(cursor->name) : NULL;
	int validCursor = 0;
	uint32_t offset = 0, end = size;
	uint32_t checkpointPassages = 0;
	SaveProgress_t result = {mode, 0, 0, 0};
	while(end - offset >= 4)
	{
		uint32_t token = ReadWord(code + offset);
		uint32_t next = offset + 4 + OperandBytes(token);
		if(next > end || token > 0xffff)
			return (SaveProgress_t){0};
		if(token == SCN_STR || token == SCN_LINE || token == SCN_SRCINFO)
		{
			uint32_t reference = ReadWord(code + offset + (token == SCN_SRCINFO ? 12 : 4));
			if(reference >= size || reference < next)
				return (SaveProgress_t){0};
			end = BGI_MIN(end, reference);
		}
		validCursor |= offset == cursor->offset;
		if(token == MESSAGE)
		{
			/* Native flag vectors can reserve bits for the original string table.
			 * Localized strings can change the file length without changing
			 * the passage offsets the engine uses as flag indices. */
			++result.total;
			checkpointPassages += offset <= cursor->offset;
			int reached = offset <= cursor->offset;
			if(mode == SAVE_PROGRESS_CHAPTER_COMPLETION)
			{
				unsigned mask = 0x80 >> (offset % 8);
				reached = (read && offset < read->bits && (read->data[offset / 8] & mask)) ||
					(offset < history->bits && (history->flags[offset / 8] & mask));
			}
			result.completed += reached;
		}
		offset = next;
	}
	if(!validCursor || offset != end || !result.total)
		return (SaveProgress_t){0};
	/* A Windows or older mobile slot may only know its saved position.
	 * Show that measure by name when no imported read history can explain it. */
	if(mode == SAVE_PROGRESS_CHAPTER_COMPLETION && checkpointPassages > result.completed &&
		(!result.completed || (history->profile && !history->bits)))
	{
		result.mode = SAVE_PROGRESS_CURRENT_PLAYTHROUGH;
		result.completed = checkpointPassages;
	}
	result.percent = result.completed * 100 / result.total;
	return result;
}

SaveProgress_t SaveProgress_Resolve(SaveProgressMode_t mode, int steam, unsigned slot)
{
	ScenarioCursor_t cursor;
	SaveSlotHistory_t history;
	uint32_t encodedSize, size;
	if((mode != SAVE_PROGRESS_CURRENT_PLAYTHROUGH && mode != SAVE_PROGRESS_CHAPTER_COMPLETION) ||
		slot >= (steam ? 64u : 96u))
		return (SaveProgress_t){0};
	uint8_t* encoded = ReadSlot(steam, slot, &encodedSize);
	if(!encoded)
		return (SaveProgress_t){0};
	uint32_t nativeSize = SaveProgress_SlotPayload(encoded, encodedSize, &history);
	SaveProgress_t result = {0};
	if(nativeSize && DecodeCursor(encoded, nativeSize, &cursor))
	{
		uint8_t* scenario = LoadScenario(cursor.name, &size);
		if(scenario)
		{
			result = MeasureScenario(&cursor, scenario, size, mode, &history);
			BGI_Free(scenario);
		}
	}
	BGI_Free(encoded);
	return result;
}

int SaveProgress_Label(const SaveProgress_t* progress, int japanese, char* text, size_t capacity)
{
	if(!capacity)
		return 0;
	text[0] = 0;
	if(!progress || !progress->total || progress->mode == SAVE_PROGRESS_OFF)
		return 0;
	char label[96];
	int size;
	if(progress->mode == SAVE_PROGRESS_CURRENT_PLAYTHROUGH)
		size = snprintf(label, sizeof label, japanese ? "現在の進行度: %u%%" : "Current playthrough: %u%%",
			progress->percent);
	else
		size = snprintf(label, sizeof label, japanese ? "章の達成度: %u/%u (%u%%)" :
			"Chapter completion: %u/%u (%u%%)", progress->completed, progress->total, progress->percent);
	if(size < 0 || size >= (int)sizeof label || (size_t)size >= capacity)
		return 0;
	if(japanese && !gTextUtf8)
		return OS_Utf8ToSjis(label, text, capacity) != 0;
	memcpy(text, label, (size_t)size + 1);
	return 1;
}
