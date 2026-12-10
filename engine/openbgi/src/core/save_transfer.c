/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/save_transfer.h"

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include "bgi/codec.h"
#include "bgi/sysobj/database.h"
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
#define SLOT_SDC_OFFSET 0x38500u
#define PROGRESS_NAME "BGI.gdb"
#define PROGRESS_RECOVERY "BGI.gdb.before-import"

typedef struct TransferName
{
	char name[32];
	int progress;
	int fvhd;
	int slot;
} TransferName_t;

static int MatchName(const char* profile, const char* name, TransferName_t* match)
{
	const char* prefix;
	size_t count;
	if(!profile || !name)
		return 0;
	match->fvhd = strcmp(profile, "fvhd-en") == 0 || strcmp(profile, "fvhd-ja") == 0;
	if(!match->fvhd && strcmp(profile, "steam-en") != 0 && strcmp(profile, "steam-full-en") != 0)
		return 0;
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
		return 0;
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
static int ValidateSlot(const uint8_t* bytes, uint32_t size)
{
	const uint8_t* encoded;
	uint8_t* decoded;
	uint32_t decodedSize;
	int valid;
	if(size <= SLOT_SDC_OFFSET + sizeof(SdcHeader_t) ||
		ReadU16(bytes) < 2000 || ReadU16(bytes) > 9999 ||
		ReadU16(bytes + 2) < 1 || ReadU16(bytes + 2) > 12 || ReadU16(bytes + 4) > 6 ||
		ReadU16(bytes + 6) < 1 || ReadU16(bytes + 6) > 31 ||
		ReadU16(bytes + 8) > 23 || ReadU16(bytes + 10) > 59 || ReadU16(bytes + 12) > 59 ||
		ReadU16(bytes + 14) > 999)
		return 0;
	encoded = bytes + SLOT_SDC_OFFSET;
	if(!SdcIsFormat(encoded))
		return 0;
	decodedSize = SdcOutSize(encoded);
	if(decodedSize == 0 || decodedSize > SLOT_DECODED_LIMIT)
		return 0;
	decoded = malloc(decodedSize);
	if(!decoded)
		return 0;
	valid = SdcDecodeSized(decoded, decodedSize, encoded, size - SLOT_SDC_OFFSET) == decodedSize;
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
		: GlobalDB_ValidateSubahibiImport(bytes, *size)) : ValidateSlot(bytes, *size)))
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
	if(!MatchName(profile, name, &match) || !VisibleSlotOrProgress(&match) ||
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

static int ImportFile(const char* root, const char* profile, const char* source, const char* name, int includedFvhd, int slot, int replace)
{
	TransferName_t match;
	char folder[PATH_MAX], dest[PATH_MAX];
	const char* directory = root;
	uint8_t* bytes;
	uint32_t size;
	int exists, result = 0;
	if(!IsDirectory(root) || !MatchName(profile, name, &match) ||
		(includedFvhd ? !match.fvhd : !VisibleSlotOrProgress(&match)) ||
		!(bytes = ReadValidated(source, &match, &size, includedFvhd)))
		return 0;
	if(!match.progress)
	{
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
	if(!MatchName(profile, name, &match) || match.progress || slot < 0 || slot >= (match.fvhd ? 96 : 64))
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
	if(!IsDirectory(root) || !MatchName(profile, PROGRESS_NAME, &match) ||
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
