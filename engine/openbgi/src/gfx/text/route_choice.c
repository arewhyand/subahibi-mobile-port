/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/engine.h"
#include "bgi/display.h"
#include "bgi/gfx.h"
#include "bgi/gfx/bmpmgr.h"
#include "bgi/gfx/gfxmgr.h"
#include "bgi/gfx/hud_layout.h"
#include "bgi/gfx/portrait_panel.h"
#include "bgi/gfx/reading.h"
#include "bgi/gfx/touch_feedback.h"
#include "bgi/gfx/window.h"
#include "bgi/mobile_viewport.h"
#include "bgi/panel.h"
#include "bgi/sys.h"
#include "bgi/vm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { DOCK_HIT = 0x100 };
enum { MAX_ROWS = 8, WIDTH = 760, ROW_HEIGHT = ROUTE_CHOICE_PLATE_ROW_HEIGHT, MARGIN = 6, INSET = 18 };

typedef struct
{
	int index, centerX, y, height;
} ChoiceRow;

static ButtonPanel_t* gChoice;
static ChoiceRow gRows[MAX_ROWS];
static Bmp_t gPlate;
static Bmp_t gFadePlate;
static int32_t gBitmaps[MAX_ROWS];
static int gCount, gPainted, gCommitted, gTraceReady;
static int gPadChoice = -1, gPointerChoice = -1, gDownChoice = -1, gClickChoice = -1;
static uint32_t gDownAt, gClickAt;
static int gPreparing, gLeaving, gFadeLevel;
static StoryChoiceEdition_t gEdition;
static DispObj_t* gChoiceWindow;
static MobileViewport_t gChoiceSource, gChoiceBox;
static int gChoiceDock;
static uint32_t gChoiceHandle;
static uint32_t gChoiceSerial = ROUTE_CHOICE_SERIAL;
static uint32_t gPaintSerial;

static StoryChoiceEdition_t StoryChoiceEdition(const Thread_t* t, ButtonPanel_t* p)
{
	int sprite = ButtonPanel_IsSprite(p);
	if(!p->modal || p->groupCount != 1 || p->total > MAX_ROWS ||
		p->win->frameVisible || p->win->w != 1280 || p->win->h != (sprite ? 960 : 400))
		return STORY_CHOICE_NONE;
	uint32_t offset = 0;
	StoryChoiceEdition_t edition = Thread_SubahibiStoryChoice(t, &offset);
	return offset == (sprite ? 0x19adu : 0x0a65u) ? edition : STORY_CHOICE_NONE;
}

/* The script reveals its source window before creating the interactive panel.
 * Keep that window out of the mobile scene while its native timer runs. */
void RouteChoice_TrackEntry(const Thread_t* t, uint32_t handle, int level)
{
	if(level != 0 || gChoice || !gGfx)
		return;
	uint32_t offset = 0;
	StoryChoiceEdition_t edition = Thread_SubahibiStoryChoice(t, &offset);
	if(edition == STORY_CHOICE_NONE || (offset != 0x0a3e && offset != 0x1986))
		return;
	DispObj_t* window = Gfx_FindObject(gGfx, handle);
	if(!window || window->vt != &Window_Vtbl)
		return;
	Bmp_Free(&gFadePlate);
	if(!Bmp_Alloc(&gFadePlate, WIDTH, ROW_HEIGHT, PM_ARGB32))
		return;
	Bmp_Clear(&gFadePlate, NULL);
	gChoiceWindow = window;
	gChoiceHandle = handle;
	gEdition = edition;
	gPreparing = 1;
	gLeaving = 0;
	gFadeLevel = -1;
	gPaintSerial = ROUTE_CHOICE_SERIAL | ((gPaintSerial + 1) & 0x0fffffffu);
}

void RouteChoice_Start(const Thread_t* t, ButtonPanel_t* p)
{
	StoryChoiceEdition_t edition = StoryChoiceEdition(t, p);
	if(gChoice || edition == STORY_CHOICE_NONE)
		return;
	gPreparing = gLeaving = 0;
	gChoiceDock = 0;
	gPadChoice = gPointerChoice = gDownChoice = gClickChoice = -1;
	gChoiceSource = gChoiceBox = (MobileViewport_t){0};
	Bmp_Free(&gPlate);
	int count = 0;
	for(int i = 0; i < p->total; ++i)
	{
		const PanelInfo_t* info = &p->buttons[i];
		if(!info->hasBitmap)
			continue;
		const PanelButton_t* source = info->button;
		Bmp_t bitmap;
		if(!BmpMgr_GetInfo(gPanelBmpMgr, &bitmap, source->bmpNormal) || bitmap.w <= 0 || bitmap.h <= 0)
			return;
		int row = count++;
		while(row > 0 && gRows[row - 1].y > source->y)
		{
			gRows[row] = gRows[row - 1];
			--row;
		}
		gRows[row] = (ChoiceRow){i, source->x + bitmap.w / 2, source->y, bitmap.h};
	}
	/* Keep image maps and bespoke arrangements in their original composition. */
	for(int row = 1; row < count; ++row)
		if(gRows[row].y < gRows[row - 1].y + gRows[row - 1].height ||
			abs(gRows[row].centerX - gRows[0].centerX) > 80)
			return;
	if(!count || !Bmp_Alloc(&gPlate, WIDTH, count * ROW_HEIGHT, PM_ARGB32))
		return;
	gChoice = p;
	/* Hold an empty mobile layer while the authored input wait arms. */
	if(!gFadePlate.pixels)
		Bmp_Alloc(&gFadePlate, WIDTH, ROW_HEIGHT, PM_ARGB32);
	if(gFadePlate.pixels)
		Bmp_Clear(&gFadePlate, NULL);
	gEdition = edition;
	gCount = count;
	gPainted = gCommitted = 0;
	gTraceReady = getenv("BGI_PREVIEW_PRESENTATION") != NULL;
	gChoiceSerial = ROUTE_CHOICE_SERIAL | ((gChoiceSerial + 1) & 0x0fffffffu);
}

int RouteChoice_Active(void)
{
	return PortraitPanel_Active(gChoice);
}

int RouteChoice_Presenting(void)
{
	return gPreparing || gLeaving || (gChoice && (gCommitted || RouteChoice_Active()));
}

int RouteChoice_IsFvhd(void)
{
	return gEdition == STORY_CHOICE_FVHD;
}

int RouteChoice_OwnsWindow(const DispObj_t* window)
{
	return window && ((gChoice && window == &gChoice->win->obj) ||
		((gPreparing || gLeaving) && window == gChoiceWindow));
}

void RouteChoice_TraceReady(const ButtonPanel_t* p)
{
	if(!gTraceReady || p != gChoice || !PortraitPanel_Active(p) || !Panel_Allowed())
		return;
	fprintf(stderr, "mobile: route choice ready rows=%d\n", gCount);
	gTraceReady = 0;
}

void RouteChoice_Hide(const ButtonPanel_t* p)
{
	if(gChoice == p)
	{
		gChoice = NULL;
		gPadChoice = gPointerChoice = gDownChoice = gClickChoice = -1;
		/* Deleting the input layer precedes the authored fade out. */
		gLeaving = gCommitted && gPainted && gChoiceWindow == &p->win->obj;
		if(!gLeaving)
			Bmp_Free(&gPlate);
	}
}

static int PaintOptions(const int32_t bitmaps[MAX_ROWS])
{
	Bmp_t labels[MAX_ROWS];
	int width = 0, height = 0;
	for(int row = 0; row < gCount; ++row)
	{
		if(!BmpMgr_GetInfo(gPanelBmpMgr, &labels[row], bitmaps[row]) || labels[row].w <= 0 || labels[row].h <= 0)
			return 0;
		width = BGI_MAX(width, labels[row].w);
		height = BGI_MAX(height, labels[row].h);
	}
	MobileViewport_t available = {0, 0, WIDTH - 2 * INSET, ROW_HEIGHT - 4 * MARGIN};
	MobileViewport_t fitted = MobileViewport_Fit(width, height, available);
	Bmp_Clear(&gPlate, NULL);
	for(int row = 0; row < gCount; ++row)
	{
		int y = row * ROW_HEIGHT;
		/* Graphic choices already include their translucent authored plates.
		 * Text choices carry only the authored outlined lettering. */
		int w = BGI_MAX(1, fitted.width * labels[row].w / width);
		int h = BGI_MAX(1, fitted.height * labels[row].h / height);
		if(!PortraitPanel_Stamp(&gPlate, &labels[row], (WIDTH - w) / 2, y + (ROW_HEIGHT - h) / 2, w, h))
			return 0;
	}
	return 1;
}

static const Bmp_t* FadingPlate(uint32_t* serial, DispObj_t** window, uint32_t* menuSerial)
{
	if(!gPreparing && !gLeaving && !(gChoice && gCommitted))
		return NULL;
	if(!gGfx || !gChoiceWindow || Gfx_FindObject(gGfx, gChoiceHandle) != gChoiceWindow ||
		!gChoiceWindow->visible || (!gPreparing && DispObj_EffectiveLevel(gChoiceWindow) >= 256))
	{
		gPreparing = gLeaving = 0;
		gChoiceWindow = NULL;
		Bmp_Free(&gFadePlate);
		return NULL;
	}
	const Bmp_t* displayed = &gFadePlate;
	if(!gPreparing)
	{
		int level = DispObj_EffectiveLevel(gChoiceWindow);
		if(level == 0)
			displayed = &gPlate;
		else if(level != gFadeLevel)
		{
			if(gFadePlate.h != gPlate.h)
			{
				Bmp_Free(&gFadePlate);
				if(!Bmp_Alloc(&gFadePlate, gPlate.w, gPlate.h, PM_ARGB32))
					return NULL;
			}
			for(int y = 0; y < gPlate.h; ++y)
			{
				const uint8_t* src = gPlate.pixels + (size_t)y * gPlate.pitch;
				uint8_t* dst = gFadePlate.pixels + (size_t)y * gFadePlate.pitch;
				memcpy(dst, src, (size_t)gPlate.w * 4);
				for(int x = 0; x < gPlate.w; ++x)
					dst[x * 4 + 3] = (uint8_t)((256 - level) * src[x * 4 + 3] / 256);
			}
			gFadeLevel = level;
			gPaintSerial = ROUTE_CHOICE_SERIAL | ((gPaintSerial + 1) & 0x0fffffffu);
		}
	}
	*serial = gPaintSerial;
	*menuSerial = gChoiceSerial;
	*window = gChoiceWindow;
	return displayed;
}

static int ChoiceEnabled(ButtonPanel_t* panel, int index)
{
	if(index < 0 || index >= panel->total)
		return 0;
	const PanelInfo_t* info = &panel->buttons[index];
	return info->hasBitmap && info->button->enabled && info->button->hitMaskBmp != -2 &&
		PANEL_VT(panel)->canDecide(panel, info->group, info->index);
}

static int FirstChoice(ButtonPanel_t* panel)
{
	for(int i = 0; i < gCount; ++i)
		if(ChoiceEnabled(panel, gRows[i].index))
			return gRows[i].index;
	return -1;
}

const Bmp_t* RouteChoice_Bitmap(uint32_t* serial, DispObj_t** window, uint32_t* menuSerial)
{
	ButtonPanel_t* p = gChoice;
	if(!PortraitPanel_Active(p))
	{
		if(p && !gCommitted && p->win->obj.visible && gFadePlate.pixels)
		{
			*serial = ++gPaintSerial;
			*menuSerial = gChoiceSerial;
			*window = &p->win->obj;
			return &gFadePlate;
		}
		return FadingPlate(serial, window, menuSerial);
	}
	int32_t bitmaps[MAX_ROWS];
	int controller = MobilePad_IsActive() && Reading_PadDockFocus() < 0;
	if(controller && !ChoiceEnabled(p, gPadChoice))
		gPadChoice = FirstChoice(p);
	int focus = controller ? gPadChoice : gPointerChoice;
	int press = gClickChoice >= 0 ? gClickChoice : controller && MobilePad_ConfirmHeld() ? focus : -1;
	for(int row = 0; row < gCount; ++row)
	{
		int index = gRows[row].index;
		const PanelInfo_t* info = &p->buttons[index];
		const PanelButton_t* button = info->button;
		if(index == press && button->bmpSelected >= 0)
			bitmaps[row] = button->bmpSelected;
		else if(!PANEL_VT(p)->getBitmap(p, &bitmaps[row], info->group, info->index, focus == index, 0))
			return NULL;
	}
	size_t size = (size_t)gCount * sizeof *bitmaps;
	if(!gPainted || memcmp(gBitmaps, bitmaps, size) != 0)
	{
		gPainted = PaintOptions(bitmaps);
		if(!gPainted)
			return NULL;
		memcpy(gBitmaps, bitmaps, size);
		HudLayout_SampleChoices(&gPlate, gEdition == STORY_CHOICE_STEAM);
		gPaintSerial = ROUTE_CHOICE_SERIAL | ((gPaintSerial + 1) & 0x0fffffffu);
	}
	*serial = gPaintSerial;
	*menuSerial = gChoiceSerial;
	*window = &p->win->obj;
	return &gPlate;
}

void RouteChoice_Viewport(MobileViewport_t source, MobileViewport_t box, int hasDock, uint32_t* menuSerial)
{
	if(memcmp(&gChoiceSource, &source, sizeof source) || memcmp(&gChoiceBox, &box, sizeof box) || gChoiceDock != hasDock)
	{
		gChoiceSource = source;
		gChoiceBox = box;
		gChoiceDock = hasDock;
		gPointerChoice = gDownChoice = gClickChoice = -1;
		gChoiceSerial = ROUTE_CHOICE_SERIAL | ((gChoiceSerial + 1) & 0x0fffffffu);
	}
	*menuSerial = gChoiceSerial;
}

MobileViewport_t RouteChoice_HitArea(MobileViewport_t panel)
{
	if(!gChoiceSource.width || !gChoiceSource.height)
		return panel;
	return (MobileViewport_t){
		panel.x + gChoiceBox.x * panel.width / gChoiceSource.width,
		panel.y + gChoiceBox.y * panel.height / gChoiceSource.height,
		gChoiceBox.width * panel.width / gChoiceSource.width,
		gChoiceBox.height * panel.height / gChoiceSource.height
	};
}

int RouteChoice_Button(uint32_t serial, int x, int y)
{
	ButtonPanel_t* p = gChoice;
	if(serial != gChoiceSerial || !gPainted || gCommitted || !PortraitPanel_Active(p) ||
		(unsigned)x >= 65536 || (unsigned)y >= 65536)
		return -1;
	if(HudLayout_Source(gChoiceSource))
	{
		x = x * gChoiceSource.width / 65536;
		y = y * gChoiceSource.height / 65536;
		if(!MobileViewport_PicturePoint(gChoiceBox, WIDTH, gPlate.h, &x, &y))
		{
			int dock = gChoiceDock ? Reading_ChoiceDockHit(gChoiceSource, x, y, 0) : -1;
			return dock < 0 ? -1 : DOCK_HIT + dock;
		}
	}
	else
	{
		x = x * WIDTH / 65536;
		y = y * gPlate.h / 65536;
	}
	if(x < MARGIN || x >= WIDTH - MARGIN || y % ROW_HEIGHT < MARGIN || y % ROW_HEIGHT >= ROW_HEIGHT - MARGIN)
		return -1;
	int index = gRows[y / ROW_HEIGHT].index;
	return ChoiceEnabled(p, index) ? index : -1;
}

static void BeginChoice(int index)
{
	if(index < 0 || index >= DOCK_HIT || gCommitted || gClickChoice >= 0)
		return;
	gClickChoice = index;
	gPointerChoice = gDownChoice = -1;
	gClickAt = GetTicks();
	Present_RequestFull();
}

void RouteChoice_Tap(uint32_t serial, int x, int y)
{
	int index = RouteChoice_Button(serial, x, y);
	if(index < 0)
		return;
	if(index >= DOCK_HIT)
	{
		if(Panel_Allowed())
			Reading_ChoiceDockHit(gChoiceSource, x * gChoiceSource.width / 65536,
				y * gChoiceSource.height / 65536, 1);
		return;
	}
	BeginChoice(index);
}

int RouteChoice_Pointer(uint32_t serial, int phase, int x, int y)
{
	if(serial != gChoiceSerial || !PortraitPanel_Active(gChoice))
		return 0;
	int target = RouteChoice_Button(serial, x, y);
	if(phase == CONFIG_POINTER_DOWN || phase == CONFIG_POINTER_MOVE ||
		phase == CONFIG_POINTER_UP || phase == CONFIG_POINTER_CANCEL)
		Reading_DockTouch(phase, target >= DOCK_HIT ? HudLayout_DockSlotAt(gChoiceSource,
			x * gChoiceSource.width / 65536, y * gChoiceSource.height / 65536) : -1);
	if(phase == CONFIG_POINTER_CLICK)
		RouteChoice_Tap(serial, x, y);
	else if(phase == CONFIG_POINTER_HOVER)
		gPointerChoice = target < DOCK_HIT ? target : -1;
	else if(phase == CONFIG_POINTER_DOWN)
	{
		gDownChoice = target;
		gPointerChoice = -1;
		gDownAt = GetTicks();
	}
	else if(phase == CONFIG_POINTER_UP)
	{
		if(target >= 0 && target == gDownChoice)
			RouteChoice_Tap(serial, x, y);
		gDownChoice = gPointerChoice = -1;
	}
	else if(phase == CONFIG_POINTER_CANCEL || target != gDownChoice)
		gDownChoice = gPointerChoice = -1;
	Present_RequestFull();
	return 1;
}

void RouteChoice_Update(uint32_t now)
{
	ButtonPanel_t* panel = gChoice;
	if(!PortraitPanel_Active(panel))
		return;
	if(gDownChoice >= 0 && gDownChoice < DOCK_HIT && gPointerChoice != gDownChoice &&
		now - gDownAt >= PANEL_TOUCH_HOVER_MS)
	{
		gPointerChoice = gDownChoice;
		TouchFeedback_Haptic(TOUCH_HAPTIC_HOLD);
		if(getenv("BGI_PREVIEW_PRESENTATION"))
			fprintf(stderr, "mobile: route choice held index=%d\n", gDownChoice);
		Present_RequestFull();
	}
	if(gClickChoice < 0 || now - gClickAt < PANEL_TOUCH_CLICK_MS)
		return;
	int index = gClickChoice;
	if(ChoiceEnabled(panel, index) && Panel_Allowed())
	{
		const PanelInfo_t* info = &panel->buttons[index];
		Bmp_t bitmap;
		if(BmpMgr_GetInfo(gPanelBmpMgr, &bitmap, info->button->bmpNormal))
		{
			panel->clickX = bitmap.w / 2;
			panel->clickY = bitmap.h / 2;
		}
		gCommitted = PortraitPanel_Decide(panel, index);
		if(gCommitted)
		{
			Reading_RouteChoiceCommitted();
			if(getenv("BGI_PREVIEW_PRESENTATION"))
				fprintf(stderr, "mobile: route choice selected index=%d\n", index);
		}
	}
	if(gCommitted || now - gClickAt >= 2 * PANEL_TOUCH_HOVER_MS)
	{
		gClickChoice = -1;
		Present_RequestFull();
	}
}

void RouteChoice_Pad(MobilePadAction_t action)
{
	if(action != PAD_CONFIRM && action != PAD_MOVE_UP && action != PAD_MOVE_DOWN)
		return;
	gPointerChoice = -1;
	ButtonPanel_t* panel = gChoice;
	if(!PortraitPanel_Active(panel) || !Panel_Allowed() || gCommitted || gClickChoice >= 0)
		return;
	if(!ChoiceEnabled(panel, gPadChoice))
		gPadChoice = FirstChoice(panel);
	else if(action == PAD_MOVE_UP || action == PAD_MOVE_DOWN)
	{
		int step = action == PAD_MOVE_UP ? -1 : 1;
		int row = 0;
		while(row < gCount && gRows[row].index != gPadChoice)
			++row;
		for(row += step; row >= 0 && row < gCount; row += step)
			if(ChoiceEnabled(panel, gRows[row].index))
			{
				gPadChoice = gRows[row].index;
				break;
			}
	}
	if(action == PAD_CONFIRM)
		BeginChoice(gPadChoice);
	if(getenv("BGI_PREVIEW_PRESENTATION"))
		fprintf(stderr, "mobile: route choice focus index=%d\n", gPadChoice);
	Present_RequestFull();
}
