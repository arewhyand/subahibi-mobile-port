/* Saved progress must be reloaded from the same redirected location it was
 * written to, even while a different BGI.gdb ships beside the game. */
#include "bgi/sysobj/database.h"
#include "bgi/sysobj/flags.h"
#include "bgi/sysobj/names.h"
#include "bgi/sys.h"
#include "bgi/file.h"
#include "bgi/os.h"
#include "bgi/codec.h"
#include "bgi/version.h"
#include "bgi/engine.h"
#include <stdio.h>
#if defined(BGI_POSIX) && !defined(BGI_WASM)
#include "bgi/os_posix.h"
#include <unistd.h>
#include <sys/stat.h>
#endif

static int fails;
#define CHECK(c)                                                 \
	do                                                           \
	{                                                            \
		if(!(c))                                                 \
		{                                                        \
			fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); \
			fails++;                                             \
		}                                                        \
	} while(0)
#if defined(BGI_POSIX) && !defined(BGI_WASM)
static char savePath[512];
static int Redirect(const char* rel, char* out, size_t n)
{
	if(strcmp(rel, "BGI.gdb"))
		return 0;
	snprintf(out, n, "%s", savePath);
	return 1;
}
#endif

#if !defined(BGI_WASM)
static void PutU32(uint8_t* data, uint32_t value)
{
	memcpy(data, &value, sizeof value);
}

static void TestFvhdDatabase(void)
{
	static const char name[] = "a registered gallery marker longer than a legacy slot";
	static const char group[] = "chapter-flags";
	uint8_t image[2048] = "BURIKO GDB 3.00", encoded[4096];
	uint32_t pos = 0x44c, length, bits;
	PutU32(image + 0x1c, 0x400); // globals
	image[0x20 + 160 + 101 / 8] = 1 << (101 % 8);
	PutU32(image + 0x420, 0x24); // shortened system block
	image[0x424 + 17] = 74;
	PutU32(image + 0x448, 1); // packed names
	memcpy(image + pos, name, sizeof name);
	pos += sizeof name;
	PutU32(image + pos, 1);   // one flag group
	pos += sizeof(uint32_t);
	memcpy(image + pos, group, sizeof group);
	pos += sizeof group;
	PutU32(image + pos, 9);
	pos += sizeof(uint32_t);
	image[pos++] = 0;
	image[pos++] = 0x80;
	PutU32(image + 0x10, pos);
	length = SdcEncode(encoded, image, pos);
	CHECK(length > 0 && GlobalDB_ValidateFvhdImport(encoded, length));
	CHECK(!GlobalDB_ValidateFvhdImport(encoded, length - 1));
	CHECK(!GName_Exists(name) && gSysArea[17] == 91);
	CHECK(length > 0 && WriteSaveFile("BGI.gdb", encoded, length));
	CHECK(GlobalDB_Load() == 0);
	CHECK((gGlobalMem[160 + 101 / 8] & (1 << (101 % 8))) != 0);
	CHECK(gSysArea[17] == 74 && gSysArea[0x24] == 0);
	CHECK(GName_Exists(name));
	CHECK(FlagMgr_GetBit(gFlagMgr, &bits, group, 8) == FLAG_OK && bits != 0);
	CHECK(GlobalDB_Save());
	ClearGlobalMem();
	memset(gSysArea, 0, gSysAreaSize);
	CHECK(GlobalDB_Load() == 0);
	CHECK(GName_Exists(name) && gSysArea[17] == 74);
	CHECK(FlagMgr_GetBit(gFlagMgr, &bits, group, 8) == FLAG_OK && bits != 0);
	PutU32(image + 0x10, pos - 1);
	length = SdcEncode(encoded, image, pos - 1);
	CHECK(length > 0 && !GlobalDB_ValidateFvhdImport(encoded, length));
	CHECK(length > 0 && WriteSaveFile("BGI.gdb", encoded, length));
	CHECK(GlobalDB_Load() == 0x80000002u);
	CHECK(GName_Exists(name) && gSysArea[17] == 74);
	CHECK(!GlobalDB_Save());
	CHECK(GlobalDB_Load() == 0x80000002u);
}
#endif
int main(void)
{
#if defined(BGI_WASM)
	return 0;
#else
#if defined(BGI_WIN32)
	char exeDir[0x104], dir[0x104];
	int length;
	if(!OS_Init())
		return 1;
	OS_ExeDir(exeDir, sizeof exeDir);
	length = snprintf(dir, sizeof dir, "%sdatabase-%u", exeDir, OS_TicksMs());
	if(length < 0 || (size_t)length >= sizeof dir - 1 || !OS_DirCreate(dir))
		return 1;
	snprintf(gBaseDir, sizeof gBaseDir, "%s\\", dir);
#else
	char dir[] = "/tmp/subahibi-database-XXXXXX";
	if(!mkdtemp(dir) || chdir(dir))
		return 1;
	OS_Init();
	SetBaseDir(NULL);
#endif
	Engine_SelectProfile("1.647");
	SetGlobalMemSize(4);
	gSysAreaSize = 0x100000;
	gSysArea = BGI_Calloc(gSysAreaSize);
	SysArea_Init();
	CHECK(GlobalDB_Load() == 0x80000001u);
	CHECK(GlobalDB_Save()); // original game's database: no chapter progress
#if !defined(BGI_WIN32)
	snprintf(savePath, sizeof savePath, "%s/player.gdb", dir);
	gPosixPathRedirect = Redirect;
#endif
	gGlobalMem[160 + 230 / 8] |= 1 << (230 % 8);
	gSysArea[17] = 91;
	GName_Add("earned-scene");
	FlagMgr_Register(gFlagMgr, "read-lines", 17);
	FlagMgr_SetBit(gFlagMgr, "read-lines", 16, 1);
	CHECK(GlobalDB_Save());
	ClearGlobalMem();
	memset(gSysArea, 0, gSysAreaSize);
	CHECK(GlobalDB_Load() == 0);
	CHECK((gGlobalMem[160 + 230 / 8] & (1 << (230 % 8))) != 0);
	CHECK(gSysArea[17] == 91);
	CHECK(GName_Exists("earned-scene"));
	CHECK(FlagMgr_Group(gFlagMgr, 0)->bits == 17);
	/* A surviving Kimika completion proves the first two chapters were
	 * reached, even if their menu bits were lost in an older release. */
	ClearGlobalMem();
	gGlobalMem[160 + 214 / 8] |= 1 << (214 % 8);
	CHECK(GlobalDB_Save());
	gRepairSubahibiProgress = 0;
	CHECK(GlobalDB_Load() == 0);
	CHECK((gGlobalMem[160 + 230 / 8] & (1 << (230 % 8))) == 0);
	gRepairSubahibiProgress = 1;
	CHECK(GlobalDB_Load() == 0);
	CHECK((gGlobalMem[160 + 230 / 8] & (1 << (230 % 8))) != 0);
	CHECK((gGlobalMem[160 + 231 / 8] & (1 << (231 % 8))) != 0);
	CHECK((gGlobalMem[160 + 232 / 8] & (1 << (232 % 8))) == 0);
	CHECK((gGlobalMem[160 + 214 / 8] & (1 << (214 % 8))) != 0);
	CHECK(GlobalDB_Save());
	ClearGlobalMem();
	CHECK(GlobalDB_Load() == 0);
	CHECK((gGlobalMem[160 + 231 / 8] & (1 << (231 % 8))) != 0);
	/* Fresh progress must not acquire any chapter unlocks. */
	ClearGlobalMem();
	CHECK(GlobalDB_Save());
	CHECK(GlobalDB_Load() == 0);
	CHECK(gGlobalMem[160 + 230 / 8] == 0);
	/* A main ending recovers its next entry even if an earlier menu bit
	 * survived; later existing entries also imply their prerequisites. */
	ClearGlobalMem();
	gGlobalMem[160 + 213 / 8] |= 1 << (213 % 8);
	gGlobalMem[160 + 230 / 8] |= 1 << (230 % 8);
	CHECK(GlobalDB_Save());
	CHECK(GlobalDB_Load() == 0);
	CHECK((gGlobalMem[160 + 232 / 8] & (1 << (232 % 8))) != 0);
	CHECK((gGlobalMem[160 + 233 / 8] & (1 << (233 % 8))) == 0);
	ClearGlobalMem();
	gGlobalMem[160 + 234 / 8] |= 1 << (234 % 8);
	gGlobalMem[160 + 247 / 8] |= 1 << (247 % 8);
	CHECK(GlobalDB_Save());
	CHECK(GlobalDB_Load() == 0);
	for(int flag = 230; flag <= 234; flag++)
		CHECK((gGlobalMem[160 + flag / 8] & (1 << (flag % 8))) != 0);
	CHECK((gGlobalMem[160 + 235 / 8] & (1 << (235 % 8))) == 0);
	CHECK((gGlobalMem[160 + 247 / 8] & (1 << (247 % 8))) != 0);
	CHECK(WriteTextFile("BGI.gdb", "SDC", 3) == 3);
	CHECK(GlobalDB_Load() == 0x80000002u);
	CHECK((gGlobalMem[160 + 247 / 8] & (1 << (247 % 8))) != 0);
	CHECK(GName_Exists("earned-scene"));
	CHECK(FlagMgr_Group(gFlagMgr, 0)->bits == 17);
	gRepairSubahibiProgress = 0;
	TestFvhdDatabase();
#if !defined(BGI_WIN32)
	gPosixPathRedirect = NULL;
#endif
	SysArea_Shutdown();
	BGI_Free(gSysArea);
	gSysArea = NULL;
	BGI_Free(gGlobalMem);
	gGlobalMem = NULL;
#if defined(BGI_WIN32)
	{
		char database[0x110];
		snprintf(database, sizeof database, "%s\\BGI.gdb", dir);
		CHECK(OS_FileDelete(database));
		CHECK(OS_DirRemove(dir));
	}
#else
	unlink("BGI.gdb");
	unlink("player.gdb");
	chdir("/");
	rmdir(dir);
#endif
	OS_Shutdown();
	printf("database: %d failures\n", fails);
	return fails != 0;
#endif
}
