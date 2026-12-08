/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/gfx/launch_resume.h"
#include "bgi/gfx/portrait_panel.h"
#include "bgi/os.h"
#include "bgi/panel.h"

#if defined(__ANDROID__) || defined(BGI_APPLE)
#include "bgi/os_posix.h"
#include "bgi/save_transfer.h"
#include <stdio.h>
#include <stdlib.h>

enum { RESUME_SLOT_COUNT = 8, RESUME_STEP_TIMEOUT = 8000 };
static enum { RESUME_DISABLED, RESUME_TITLE, RESUME_PAGE, RESUME_CONFIRM } gResumePhase;
static int gResumeSlot, gRequestedPage;
static uint32_t gResumeSince;

void LaunchResume_Reset(int enabled)
{
	/* The checkpoint controller must still open the screen it selected. */
	gResumePhase = enabled && (!getenv("BGI_PREVIEW_PRESENTATION") || getenv("BGI_PREVIEW_TEST_RESUME"))
		? RESUME_TITLE : RESUME_DISABLED;
}

static uint32_t SystemTimeWord(const unsigned char* time, int index)
{
	return time[index * 2] | (uint32_t)time[index * 2 + 1] << 8;
}

static uint64_t SavedTime(const char* path)
{
	unsigned char time[16];
	OsFile_t* file = OS_FileOpenRead(path);
	size_t bytes = file ? OS_FileRead(file, time, sizeof time) : 0;
	OS_FileClose(file);
	if(bytes != sizeof time)
		return 0;
	const int fields[] = {1, 3, 4, 5, 6};
	uint64_t stamp = SystemTimeWord(time, 0);
	for(size_t i = 0; i < BGI_COUNTOF(fields); ++i)
	{
		unsigned value = SystemTimeWord(time, fields[i]);
		if(value > 99)
			return 0;
		stamp = stamp * 100 + value;
	}
	return stamp * 1000 + SystemTimeWord(time, 7);
}

static int LatestSlot(int steam)
{
	unsigned slots = (steam ? 8 : 12) * RESUME_SLOT_COUNT;
	const char* prefix = steam ? "SubarashikihibiENG" : "SubarashikihibiHD";
	const char* profile = steam ? "steam-en" : "fvhd-en";
	uint64_t newest = 0;
	int selected = -1;
	for(unsigned i = 0; i < slots; ++i)
	{
		char name[32], virtualPath[64], hostPath[4096];
		snprintf(name, sizeof name, "%s%03u.sud", prefix, i);
		snprintf(virtualPath, sizeof virtualPath, "C:\\UserData\\%s", name);
		uint64_t stamp = SavedTime(virtualPath);
		if(stamp <= newest)
			continue;
		OsPosix_Path(virtualPath, hostPath, sizeof hostPath);
		/* Save families share the validator across their own language/patch profiles. */
		if(SaveTransfer_Validate(hostPath, profile, name))
		{
			newest = stamp;
			selected = (int)i;
		}
	}
	return selected;
}

void LaunchResume_Title(ButtonPanel_t* panel, int steam)
{
	if(gResumePhase != RESUME_TITLE || !PortraitPanel_Active(panel) || !Panel_Allowed())
		return;
	gResumePhase = RESUME_DISABLED;
	gResumeSlot = LatestSlot(steam);
	/* Action 1 is Load in both fingerprint-checked title scripts. */
	if(gResumeSlot >= 0 && PortraitPanel_Decide(panel, 1))
	{
		gRequestedPage = 0;
		gResumeSince = OS_TicksMs();
		gResumePhase = RESUME_PAGE;
	}
}

void LaunchResume_LoadPanel(ButtonPanel_t* panel)
{
	if(gResumePhase != RESUME_PAGE)
		return;
	if(OS_TicksMs() - gResumeSince >= RESUME_STEP_TIMEOUT)
	{
		gResumePhase = RESUME_DISABLED;
		return;
	}
	if(!PortraitPanel_Active(panel) || !Panel_Allowed())
		return;
	int page = gResumeSlot / RESUME_SLOT_COUNT + 1;
	if(page > (int)panel->groups[0].count)
	{
		gResumePhase = RESUME_DISABLED;
		return;
	}
	if(panel->mobilePage != page)
	{
		if(!gRequestedPage && PortraitPanel_Decide(panel, page - 1))
			gRequestedPage = page;
		return;
	}
	int button = (int)panel->groups[0].count + gResumeSlot % RESUME_SLOT_COUNT;
	if(PortraitPanel_Decide(panel, button))
	{
		gResumeSince = OS_TicksMs();
		gResumePhase = RESUME_CONFIRM;
	}
}

int LaunchResume_ConfirmLoad(uint32_t action, int fromLoadMenu)
{
	if(gResumePhase != RESUME_CONFIRM || !fromLoadMenu || action != 5)
		return 0;
	gResumePhase = RESUME_DISABLED;
	return OS_TicksMs() - gResumeSince < RESUME_STEP_TIMEOUT;
}
#else
void LaunchResume_Reset(int enabled) { (void)enabled; }
void LaunchResume_Title(struct ButtonPanel* panel, int steam) { (void)panel; (void)steam; }
void LaunchResume_LoadPanel(struct ButtonPanel* panel) { (void)panel; }
int LaunchResume_ConfirmLoad(uint32_t action, int fromLoadMenu) { (void)action; (void)fromLoadMenu; return 0; }
#endif
