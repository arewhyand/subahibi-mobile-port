/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/gfx/chapter.h"
#include "bgi/display.h"
#include "bgi/gfx.h"
#include "bgi/gfx/bmpops.h"
#include "bgi/gfx/portrait_panel.h"
#include "bgi/gfx/reading.h"
#include "bgi/gfx/touch_feedback.h"
#include "bgi/panel.h"
#include "bgi/sys.h"
#include <stdio.h>
#include <stdlib.h>

static ButtonPanel_t* gSelector;
static Bmp_t gMap;
static MobileViewport_t gOutput, gSafe, gPicture;
static uint32_t gIdentity, gPixels, gDownAt;
static int gDown = -1, gFocus = -1, gHeld, gDownX, gDownY, gReported, gFocusFromPad;
static int gLastPadFocus = -1;

enum ChapterShard
{
	NO_SHARD, UPPER_RIGHT, RIGHT_EDGE, LOWER_CENTER, UPPER_CENTER, UPPER_LEFT,
	LEFT_EDGE, LOWER_LEFT, LOWER_RIGHT, CENTER_SHARD, SHARD_COUNT
};

/* Rows follow the native button indices. Candidates follow the shared
 * edges of the authored hit masks, with in-direction alternatives for
 * locked shards. The empty directions deliberately stop at the edge. */
static const uint8_t kShardNeighbors[SHARD_COUNT][4][3] = {
	[UPPER_RIGHT]  = {{0}, {RIGHT_EDGE, CENTER_SHARD, LOWER_CENTER}, {UPPER_CENTER, UPPER_LEFT}, {0}},
	[RIGHT_EDGE]   = {{UPPER_RIGHT, UPPER_CENTER}, {LOWER_RIGHT}, {CENTER_SHARD, LOWER_CENTER, LEFT_EDGE}, {0}},
	[LOWER_CENTER] = {{CENTER_SHARD, UPPER_CENTER, UPPER_RIGHT}, {0}, {LEFT_EDGE, LOWER_LEFT, UPPER_LEFT}, {LOWER_RIGHT, RIGHT_EDGE}},
	[UPPER_CENTER] = {{0}, {CENTER_SHARD, LEFT_EDGE, LOWER_CENTER}, {UPPER_LEFT}, {UPPER_RIGHT, RIGHT_EDGE}},
	[UPPER_LEFT]   = {{0}, {LEFT_EDGE, LOWER_LEFT}, {0}, {UPPER_CENTER, CENTER_SHARD, UPPER_RIGHT}},
	[LEFT_EDGE]    = {{UPPER_LEFT, UPPER_CENTER}, {LOWER_LEFT, LOWER_CENTER}, {0}, {LOWER_CENTER, CENTER_SHARD, RIGHT_EDGE}},
	[LOWER_LEFT]   = {{LEFT_EDGE, UPPER_LEFT, UPPER_CENTER}, {0}, {0}, {LOWER_CENTER, LOWER_RIGHT}},
	[LOWER_RIGHT]  = {{RIGHT_EDGE, UPPER_RIGHT}, {0}, {LOWER_CENTER, LOWER_LEFT}, {0}},
	[CENTER_SHARD] = {{UPPER_CENTER, UPPER_RIGHT}, {LOWER_CENTER}, {LEFT_EDGE, UPPER_LEFT}, {RIGHT_EDGE, LOWER_RIGHT}}
};

static int ChapterSelectable(ButtonPanel_t* panel, int index)
{
	if((unsigned)index >= (unsigned)panel->total)
		return 0;
	const PanelInfo_t* shard = &panel->buttons[index];
	return shard->hasBitmap && shard->virt && shard->button->enabled &&
		PANEL_VT(panel)->canDecide(panel, shard->group, shard->index);
}

static int FirstPadShard(ButtonPanel_t* panel)
{
	if(ChapterSelectable(panel, gLastPadFocus))
		return gLastPadFocus;
	for(int i = 0; i < panel->total; ++i)
		if(ChapterSelectable(panel, i))
			return i;
	return -1;
}

static uint32_t NextMapSerial(uint32_t serial)
{
	return CHAPTER_MAP_SERIAL | ((serial + 1) & 0x1fffffffu);
}

static void ClearPress(void)
{
	gDown = -1;
	gHeld = 0;
}

void ChapterPanel_Show(ButtonPanel_t* panel)
{
	if(gSelector || panel->total != SHARD_COUNT - 1)
		return;
	gSelector = panel;
	gIdentity = NextMapSerial(gIdentity);
	gFocus = MobilePad_IsActive() ? FirstPadShard(panel) : -1;
	gFocusFromPad = gFocus >= 0;
	gReported = 0;
	ClearPress();
}

void ChapterPanel_Hide(const ButtonPanel_t* panel)
{
	if(panel != gSelector)
		return;
	gSelector = NULL;
	gFocus = -1;
	ClearPress();
	Bmp_Free(&gMap);
}

void ChapterPanel_Viewport(MobileViewport_t output, MobileViewport_t safe)
{
	int sizeChanged = output.width != gOutput.width || output.height != gOutput.height;
	if(sizeChanged)
		Bmp_Free(&gMap);
	if(sizeChanged || safe.x != gSafe.x || safe.y != gSafe.y ||
		safe.width != gSafe.width || safe.height != gSafe.height)
	{
		gIdentity = NextMapSerial(gIdentity);
		if(!gFocusFromPad)
			gFocus = -1;
		gReported = 0;
		ClearPress();
	}
	gOutput = output;
	gSafe = safe;
}

const Bmp_t* ChapterPanel_Bitmap(uint32_t* serial, uint32_t* identity)
{
	if(!PortraitPanel_Active(gSelector) || gOutput.width <= 0 || gOutput.height <= 0)
		return NULL;
	const Bmp_t* art = &gGfx->back;
	if(!art->pixels ||
		(!gMap.pixels && !Bmp_Alloc(&gMap, gOutput.width, gOutput.height, PM_RGB32)))
		return NULL;
	gPicture = MobileViewport_Fit(art->w, art->h, gSafe);
	if(!gPicture.width || !gPicture.height)
		return NULL;
	Bmp_Clear(&gMap, NULL);
	const Bmp_t* backdrop = Reading_SceneBackdrop(art, gOutput, gPicture);
	if(backdrop)
		PortraitPanel_Stamp(&gMap, backdrop, 0, 0, gMap.w, gMap.h);
	art = Reading_FeatherLandscapeEdges(art, backdrop, gOutput, gPicture);
	PortraitPanel_Stamp(&gMap, art, gPicture.x, gPicture.y, gPicture.width, gPicture.height);
	*serial = gPixels = NextMapSerial(gPixels);
	*identity = gIdentity;
	if(!gReported && getenv("BGI_PREVIEW_PRESENTATION"))
	{
		fprintf(stderr, "mobile: chapter map ready picture=%d,%d,%d,%d\n",
			gPicture.x, gPicture.y, gPicture.width, gPicture.height);
		gReported = 1;
	}
	return &gMap;
}

int ChapterPanel_Focus(const ButtonPanel_t* panel, int nativeFocus)
{
	if(panel != gSelector)
		return nativeFocus;
	return gFocusFromPad && !MobilePad_IsActive() ? -1 : gFocus;
}

static int Hit(int x, int y)
{
	if((unsigned)x >= 65536 || (unsigned)y >= 65536 || !gPicture.width || !gPicture.height)
		return -1;
	x = x * gOutput.width / 65536 - gPicture.x;
	y = y * gOutput.height / 65536 - gPicture.y;
	if(x < 0 || y < 0 || x >= gPicture.width || y >= gPicture.height)
		return -1;
	int32_t point[2] = {x * gGfx->back.w / gPicture.width, y * gGfx->back.h / gPicture.height};
	int hit = ButtonPanel_HitTestAt(gSelector, point, NULL, 1);
	return ChapterSelectable(gSelector, hit) ? hit : -1;
}

void ChapterPanel_Update(uint32_t now)
{
	if(gDown < 0 || gHeld || !PortraitPanel_Active(gSelector) ||
		!ChapterSelectable(gSelector, gDown) || now - gDownAt < PANEL_TOUCH_HOVER_MS)
		return;
	gHeld = 1;
	gFocus = gDown;
	TouchFeedback_Haptic(TOUCH_HAPTIC_HOLD);
	if(getenv("BGI_PREVIEW_PRESENTATION"))
		fprintf(stderr, "mobile: chapter held index=%d\n", gFocus);
	Present_RequestFull();
}

int ChapterPanel_Pointer(uint32_t serial, int phase, int x, int y)
{
	if(serial != gIdentity || !PortraitPanel_Active(gSelector))
		return 0;
	int hit = Hit(x, y), previous = gFocus;
	if(gFocusFromPad)
		gFocus = -1;
	gFocusFromPad = 0;
	if(phase == CONFIG_POINTER_HOVER)
		gFocus = hit;
	else if(phase == CONFIG_POINTER_DOWN)
	{
		ClearPress();
		gFocus = -1;
		gDown = hit;
		gDownAt = GetTicks();
		gDownX = x;
		gDownY = y;
	}
	else if(phase == CONFIG_POINTER_MOVE &&
		(hit != gDown || abs(x - gDownX) > 1400 || abs(y - gDownY) > 1400))
	{
		ClearPress();
		gFocus = -1;
	}
	else if(phase == CONFIG_POINTER_UP || phase == CONFIG_POINTER_CANCEL || phase == CONFIG_POINTER_CLICK)
	{
		int tap = phase == CONFIG_POINTER_CLICK || (phase == CONFIG_POINTER_UP &&
			hit == gDown && !gHeld);
		ClearPress();
		gFocus = -1;
		if(tap && hit >= 0 && PortraitPanel_Decide(gSelector, hit) && getenv("BGI_PREVIEW_PRESENTATION"))
			fprintf(stderr, "mobile: chapter selected index=%d\n", hit);
	}
	if(previous != gFocus)
		Present_RequestFull();
	return 1;
}

void ChapterPanel_Pad(MobilePadAction_t action, uint32_t scope)
{
	if(scope != gIdentity || !PortraitPanel_Active(gSelector))
		return;
	if(action != PAD_BACK && action != PAD_CONFIRM && (action < PAD_MOVE_UP || action > PAD_MOVE_RIGHT))
		return;
	ClearPress();
	if(action == PAD_BACK)
	{
		PortraitPanel_Decide(gSelector, -1);
		return;
	}
	int current = gFocus;
	if(!gFocusFromPad || !ChapterSelectable(gSelector, current))
		gFocus = FirstPadShard(gSelector);
	else if(action == PAD_CONFIRM)
	{
		PortraitPanel_Decide(gSelector, current);
		return;
	}
	else
	{
		const uint8_t* choices = kShardNeighbors[current + 1][action - PAD_MOVE_UP];
		for(int i = 0; i < 3 && choices[i]; ++i)
			if(ChapterSelectable(gSelector, choices[i] - 1))
			{
				gFocus = choices[i] - 1;
				break;
			}
	}
	gFocusFromPad = gFocus >= 0;
	if(gFocusFromPad)
		gLastPadFocus = gFocus;
	if(gFocus != current && getenv("BGI_PREVIEW_PRESENTATION"))
		fprintf(stderr, "mobile: chapter pad focus index=%d\n", gFocus);
	Present_RequestFull();
}
