/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/file.h"
#include "bgi/os.h"
#include <stdio.h>

#if !defined(BGI_WASM)
static int failures;

#define CHECK(condition)                                                \
	do                                                                  \
	{                                                                   \
		if(!(condition))                                                \
		{                                                               \
			fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #condition); \
			failures++;                                                 \
		}                                                               \
	} while(0)

static int Matches(const char* path, const char* expected)
{
	char actual[32];
	OsFile_t* file = OS_FileOpenRead(path);
	uint32_t count;
	if(!file)
		return 0;
	count = OS_FileRead(file, actual, sizeof actual);
	OS_FileClose(file);
	return count == strlen(expected) && memcmp(actual, expected, count) == 0;
}
#endif

int main(void)
{
#if !defined(BGI_WASM)
	char scratch[80], save[100], directory[100], pattern[100];
	OsFindData_t entry;
	OsFind_t* leftovers;
	if(!OS_Init())
		return 1;
	snprintf(scratch, sizeof scratch, "bin\\atomic-save-%u", OS_TicksMs());
	if(!OS_DirCreate(scratch))
	{
		fprintf(stderr, "Could not create %s\n", scratch);
		OS_Shutdown();
		return 1;
	}
	snprintf(save, sizeof save, "%s\\test.sud", scratch);
	snprintf(directory, sizeof directory, "%s\\directory.sud", scratch);
	snprintf(pattern, sizeof pattern, "%s\\*.tmp-*", scratch);

	CHECK(WriteSaveFile(save, "previous", 8));
	CHECK(Matches(save, "previous"));
	CHECK(!WriteSaveFile(save, "", 0));
	CHECK(Matches(save, "previous"));
#if defined(BGI_WIN32)
	{
		// The open reader denies deletion of the file during replacement.
		OsFile_t* reader = OS_FileOpenRead(save);
		CHECK(reader != NULL);
		CHECK(!WriteSaveFile(save, "denied", 6));
		OS_FileClose(reader);
		CHECK(Matches(save, "previous"));
	}
#endif
	CHECK(WriteSaveFile(save, "new", 3));
	CHECK(Matches(save, "new"));
	CHECK(OS_DirCreate(directory));
	CHECK(!WriteSaveFile(directory, "no", 2));
	CHECK(OS_DirRemove(directory));
	leftovers = OS_FindFirst(pattern, &entry);
	CHECK(leftovers == NULL);
	OS_FindClose(leftovers);
	CHECK(OS_FileDelete(save));
	CHECK(OS_DirRemove(scratch));
	OS_Shutdown();
	printf("atomic_save: %d failures\n", failures);
	return failures != 0;
#else
	return 0;
#endif
}
