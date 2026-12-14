/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/save_transfer.h"

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include "bgi/codec.h"
#include "bgi/save_progress.h"
#include "bgi/sysobj/database.h"
#include "bgi/sysobj/flags.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__ANDROID__)
#include <linux/fs.h>
#include <sys/syscall.h>
#endif

#define TRANSFER_LIMIT (64u * 1024u * 1024u)
#define SLOT_DECODED_LIMIT (32u * 1024u * 1024u)
#define PROGRESS_NAME "BGI.gdb"
#define PROGRESS_RECOVERY "BGI.gdb.before-import"

typedef struct TransferName
{
	char name[32];
	int progress;
	int fvhd;
	int slot;
	uint32_t profile;
	int renamed;
} TransferName_t;

static int MatchName(const char* profile, const char* name, TransferName_t* match, int allowRenamed)
{
	const char* prefix;
	size_t count;
	if(!profile || !name)
		return 0;
	static const char* profiles[] = {"fvhd-en", "fvhd-ja", "steam-en", "steam-full-en"};
	for(match->profile = 1; match->profile <= 4; ++match->profile)
		if(strcmp(profile, profiles[match->profile - 1]) == 0)
			break;
	if(match->profile > 4)
		return 0;
	match->fvhd = match->profile <= 2;
	match->renamed = 0;
	match->progress = strcasecmp(name, PROGRESS_NAME) == 0;
	if(match->progress)
	{
		strcpy(match->name, PROGRESS_NAME);
		return 1;
	}
	prefix = match->fvhd ? "SubarashikihibiHD" : "SubarashikihibiENG";
	count = strlen(prefix);
	if(strlen(name) != count + 7 || strncasecmp(name, prefix, count) != 0 ||
		strspn(name + count, "0123456789") != 3 || strcasecmp(name + count + 3, ".sud") != 0)
	{
		const char* extension = strrchr(name, '.');
		/* Files can rename a duplicate export. Only a tagged file can prove
		 * the matching profile when its original slot name is unavailable. */
		if(!allowRenamed || !extension || strcasecmp(extension, ".sud") != 0)
			return 0;
		match->slot = 0;
		match->renamed = 1;
		return 1;
	}
	match->slot = (name[count] - '0') * 100 + (name[count + 1] - '0') * 10 + name[count + 2] - '0';
	snprintf(match->name, sizeof match->name, "%s%.3s.sud", prefix, name + count);
	return 1;
}

static int VisibleSlotOrProgress(const TransferName_t* match)
{
	/* Steam and FVHD show eight slots per page, across eight and twelve pages. */
	return match->progress || match->slot < (match->fvhd ? 96 : 64);
}

static uint16_t ReadU16(const uint8_t* at)
{
	return (uint16_t)(at[0] | (uint16_t)at[1] << 8);
}

/* The authored .sud is not the engine's BGIxxxx.cad format. Both title
 * families put a SYSTEMTIME and preview data before a checked SDC image. */
static int ValidateSlot(const uint8_t* bytes, uint32_t size, const TransferName_t* match)
{
	const uint8_t* encoded;
	uint8_t* decoded;
	uint32_t decodedSize;
	int valid;
	if(size <= SAVE_SLOT_PAYLOAD + sizeof(SdcHeader_t) ||
		ReadU16(bytes) < 2000 || ReadU16(bytes) > 9999 ||
		ReadU16(bytes + 2) < 1 || ReadU16(bytes + 2) > 12 || ReadU16(bytes + 4) > 6 ||
		ReadU16(bytes + 6) < 1 || ReadU16(bytes + 6) > 31 ||
		ReadU16(bytes + 8) > 23 || ReadU16(bytes + 10) > 59 || ReadU16(bytes + 12) > 59 ||
		ReadU16(bytes + 14) > 999)
		return 0;
	encoded = bytes + SAVE_SLOT_PAYLOAD;
	SaveSlotHistory_t history;
	uint32_t payload = SaveProgress_SlotPayload(encoded, size - SAVE_SLOT_PAYLOAD, &history);
	if(!payload || (history.profile && history.profile != match->profile) || (match->renamed && !history.profile))
		return 0;
	decodedSize = SdcOutSize(encoded);
	if(decodedSize == 0 || decodedSize > SLOT_DECODED_LIMIT)
		return 0;
	decoded = malloc(decodedSize);
	if(!decoded)
		return 0;
	valid = SdcDecodeSized(decoded, decodedSize, encoded, payload) == decodedSize;
	free(decoded);
	return valid;
}

/* Open a private copy staged by the platform's document picker. Recheck
 * actual size on the opened file and reject special files and symlinks. */
static uint8_t* ReadFile(const char* path, uint32_t* size)
{
	struct stat info;
	uint8_t* bytes = NULL;
	FILE* input;
	int fd;
	if(!path || !*path)
		return NULL;
	fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
	if(fd < 0)
		return NULL;
	if(fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_size <= 0 || info.st_size > TRANSFER_LIMIT ||
		!(input = fdopen(fd, "rb")))
	{
		close(fd);
		return NULL;
	}
	*size = (uint32_t)info.st_size;
	bytes = malloc(*size);
	if(bytes && (fread(bytes, 1, *size, input) != *size || fgetc(input) != EOF || ferror(input)))
	{
		free(bytes);
		bytes = NULL;
	}
	fclose(input);
	return bytes;
}

static uint8_t* ReadValidated(const char* source, const TransferName_t* match, uint32_t* size, int includedFvhd)
{
	uint8_t* bytes = ReadFile(source, size);
	if(bytes && !(match->progress ? (includedFvhd ? GlobalDB_ValidateFvhdImport(bytes, *size)
		: GlobalDB_ValidateSubahibiImport(bytes, *size)) : ValidateSlot(bytes, *size, match)))
	{
		free(bytes);
		bytes = NULL;
	}
	return bytes;
}

int SaveTransfer_Validate(const char* source, const char* profile, const char* name)
{
	TransferName_t match;
	uint32_t size;
	uint8_t* bytes;
	if(!MatchName(profile, name, &match, 1) || !VisibleSlotOrProgress(&match) ||
		!(bytes = ReadValidated(source, &match, &size, 0)))
		return 0;
	free(bytes);
	return 1;
}

static int JoinPath(char* path, size_t size, const char* directory, const char* name)
{
	int count;
	if(!directory || !*directory)
		return 0;
	count = snprintf(path, size, "%s/%s", directory, name);
	return count > 0 && (size_t)count < size;
}

static int IsDirectory(const char* path)
{
	struct stat info;
	return path && *path && lstat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

/* Retain any pre-existing spelling on the case-sensitive mobile filesystem.
 * Return -1 if the destination directory could not be read. */
static int FindExisting(const char* directory, const char* name, char* path, size_t size)
{
	struct dirent* entry;
	DIR* scan = opendir(directory);
	int found = 0;
	if(!scan)
		return -1;
	errno = 0;
	while((entry = readdir(scan)) != NULL)
	{
		if(strcasecmp(entry->d_name, name) == 0)
		{
			found = JoinPath(path, size, directory, entry->d_name) ? 1 : -1;
			break;
		}
	}
	if(!entry && errno != 0)
		found = -1;
	closedir(scan);
	return found;
}

static int InstallNewFile(const char* source, const char* dest)
{
#if defined(__ANDROID__)
	return (int)syscall(SYS_renameat2, AT_FDCWD, source, AT_FDCWD, dest, RENAME_NOREPLACE);
#elif defined(__APPLE__)
	return renamex_np(source, dest, RENAME_EXCL);
#else
	return link(source, dest);
#endif
}

/* Stage a complete validated file before publishing it. New numbered
 * slots must remain no-replace even if the game saves concurrently. */
static int Install(const char* directory, const char* dest, const uint8_t* bytes, uint32_t size, int replace)
{
	char temp[PATH_MAX];
	FILE* output;
	int fd, ok, result = 0;
	if(!JoinPath(temp, sizeof temp, directory, ".incoming-save-XXXXXX") || (fd = mkstemp(temp)) < 0)
		return 0;
	output = fdopen(fd, "wb");
	ok = output && fwrite(bytes, 1, size, output) == size && fflush(output) == 0 && fsync(fd) == 0;
	if((output ? fclose(output) : close(fd)) == 0 && ok)
	{
		if((replace ? rename(temp, dest) : InstallNewFile(temp, dest)) == 0)
			result = 1;
		else if(!replace && errno == EEXIST)
			result = -1;
	}
	unlink(temp);
	if(result == 1)
	{
		fd = open(directory, O_RDONLY | O_DIRECTORY);
		if(fd >= 0)
		{
			fsync(fd);
			close(fd);
		}
	}
	return result;
}

static int AddHistory(uint8_t** bytes, uint32_t* size, uint32_t payload, uint32_t profile,
	const uint8_t* flags, uint32_t bits)
{
	uint32_t capacity = SAVE_SLOT_PAYLOAD + payload + FlagBytes(bits) + SAVE_SLOT_HISTORY_FOOTER;
	if(capacity > TRANSFER_LIMIT)
		return 0;
	uint8_t* extended = realloc(*bytes, capacity);
	if(!extended)
		return 0;
	*bytes = extended;
	uint32_t encodedSize = SaveProgress_WriteHistory(extended + SAVE_SLOT_PAYLOAD, payload,
		capacity - SAVE_SLOT_PAYLOAD, profile, flags, bits);
	if(!encodedSize)
		return 0;
	*size = SAVE_SLOT_PAYLOAD + encodedSize;
	return 1;
}

static void AddReadFlags(uint8_t* combined, const uint8_t* flags, uint32_t bits)
{
	for(uint32_t i = 0; i < bits / 8; ++i)
		combined[i] |= flags[i];
	if(bits % 8)
		combined[bits / 8] |= flags[bits / 8] & (0xff << (8 - bits % 8));
}

int SaveTransfer_ExportSlot(const char* root, const char* profile, const char* source,
	const char* name, const char* exportDirectory)
{
	TransferName_t match;
	char dest[PATH_MAX], database[PATH_MAX], scene[SAVE_SLOT_SCENARIO_NAME];
	uint32_t size;
	uint8_t* bytes;
	if(!MatchName(profile, name, &match, 0) || match.progress || !VisibleSlotOrProgress(&match) ||
		!IsDirectory(exportDirectory) || !JoinPath(dest, sizeof dest, exportDirectory, name) ||
		!(bytes = ReadValidated(source, &match, &size, 0)))
		return 0;
	SaveSlotHistory_t history;
	uint32_t payload = SaveProgress_SlotPayload(bytes + SAVE_SLOT_PAYLOAD, size - SAVE_SLOT_PAYLOAD, &history);
	uint32_t dbSize, bits = 0;
	uint8_t* flags = NULL;
	if(SaveProgress_SlotScene(bytes + SAVE_SLOT_PAYLOAD, payload, scene) &&
		FindExisting(root, PROGRESS_NAME, database, sizeof database) == 1)
	{
		uint8_t* db = ReadFile(database, &dbSize);
		if(db)
		{
			flags = GlobalDB_CopyReadFlags(db, dbSize, scene, SAVE_SLOT_HISTORY_LIMIT, &bits);
			free(db);
		}
	}
	uint32_t combinedBits = BGI_MAX(bits, history.bits);
	uint8_t* combined = calloc(FlagBytes(combinedBits) + 1, 1);
	int result = 0;
	if(combined)
	{
		AddReadFlags(combined, history.flags, history.bits);
		AddReadFlags(combined, flags, bits);
		if(AddHistory(&bytes, &size, payload, match.profile, combined, combinedBits))
			result = Install(exportDirectory, dest, bytes, size, 0) == 1;
		free(combined);
	}
	BGI_Free(flags);
	free(bytes);
	return result;
}

static int ImportFile(const char* root, const char* profile, const char* source, const char* name, int includedFvhd, int slot, int replace)
{
	TransferName_t match;
	char folder[PATH_MAX], dest[PATH_MAX];
	const char* directory = root;
	uint8_t* bytes;
	uint32_t size;
	int exists, result = 0;
	if(!IsDirectory(root) || !MatchName(profile, name, &match, slot >= 0) ||
		(includedFvhd ? !match.fvhd : !VisibleSlotOrProgress(&match)) ||
		!(bytes = ReadValidated(source, &match, &size, includedFvhd)))
		return 0;
	if(!match.progress)
	{
		SaveSlotHistory_t history;
		uint32_t payload = SaveProgress_SlotPayload(bytes + SAVE_SLOT_PAYLOAD, size - SAVE_SLOT_PAYLOAD, &history);
		if(!history.profile && !AddHistory(&bytes, &size, payload, match.profile, NULL, 0))
		{
			free(bytes);
			return 0;
		}
		if(!JoinPath(folder, sizeof folder, root, "UserData") ||
			(mkdir(folder, 0700) != 0 && (errno != EEXIST || !IsDirectory(folder))))
		{
			free(bytes);
			return 0;
		}
		directory = folder;
	}
	if(slot >= 0)
		snprintf(match.name, sizeof match.name, "%s%03d.sud",
			match.fvhd ? "SubarashikihibiHD" : "SubarashikihibiENG", slot);
	exists = FindExisting(directory, match.name, dest, sizeof dest);
	if(replace && exists == 1)
	{
		struct stat current;
		if(lstat(dest, &current) != 0)
			result = errno == ENOENT ? -1 : 0;
		else if(S_ISREG(current.st_mode))
			result = Install(directory, dest, bytes, size, 1);
	}
	else if((!replace && exists == 1) || (replace && exists == 0))
		result = -1;
	else if(exists == 0 && JoinPath(dest, sizeof dest, directory, match.name))
		result = Install(directory, dest, bytes, size, 0);
	free(bytes);
	return result;
}

int SaveTransfer_Import(const char* root, const char* profile, const char* source, const char* name)
{
	return ImportFile(root, profile, source, name, 0, -1, 0);
}

int SaveTransfer_ImportSlot(const char* root, const char* profile, const char* source, const char* name, int slot, int replace)
{
	TransferName_t match;
	if(!MatchName(profile, name, &match, 1) || match.progress || slot < 0 || slot >= (match.fvhd ? 96 : 64))
		return 0;
	return ImportFile(root, profile, source, name, 0, slot, replace);
}

int SaveTransfer_ImportIncludedFvhd(const char* root, const char* profile, const char* source, const char* name)
{
	return ImportFile(root, profile, source, name, 1, -1, 0);
}

int SaveTransfer_ReplaceProgress(const char* root, const char* profile, const char* source)
{
	TransferName_t match;
	char dest[PATH_MAX], recovery[PATH_MAX];
	uint8_t* bytes;
	uint32_t size;
	int exists, result = 0;
	if(!IsDirectory(root) || !MatchName(profile, PROGRESS_NAME, &match, 0) ||
		!(bytes = ReadValidated(source, &match, &size, 0)))
		return 0;
	exists = FindExisting(root, PROGRESS_NAME, dest, sizeof dest);
	if(exists == 0 && JoinPath(dest, sizeof dest, root, PROGRESS_NAME))
		result = Install(root, dest, bytes, size, 0) == 1;
	else if(exists == 1 && JoinPath(recovery, sizeof recovery, root, PROGRESS_RECOVERY))
	{
		uint32_t oldSize;
		uint8_t* old = ReadFile(dest, &oldSize);
		if(old && Install(root, recovery, old, oldSize, 1) == 1)
			result = Install(root, dest, bytes, size, 1) == 1;
		free(old);
	}
	free(bytes);
	return result;
}
#endif
