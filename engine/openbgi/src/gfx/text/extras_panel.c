/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/display.h"
#include "bgi/engine.h"
#include "bgi/file.h"
#include "bgi/gfx.h"
#include "bgi/gfx/bmpmgr.h"
#include "bgi/gfx/bmpops.h"
#include "bgi/gfx/gfxmgr.h"
#include "bgi/gfx/portrait_panel.h"
#include "bgi/gfx/reading.h"
#include "bgi/gfx/touch_feedback.h"
#include "bgi/gfx/window.h"
#include "bgi/panel.h"
#include "bgi/mobile_scroll.h"
#include "bgi/sys.h"
#include "bgi/vm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { NATIVE_W = 1280, NATIVE_H = 960, VERTICAL_W = 720, LIMIT_H = 2340, MAX_ITEMS = 40 };
enum { GALLERY_PAGES = 12, GALLERY_SLOTS = 20, GALLERY_ITEMS = GALLERY_PAGES * GALLERY_SLOTS,
	GALLERY_FIRST_ITEM = MAX_ITEMS, THUMB_CACHE = 48 };
enum { TRACK = 0, GALLERY_PAGE = 0, GALLERY_CONTENT = 1, FAINT = 48, REST = 110, BRIGHT = 240 };
enum { RISE_MS = 95, DIM_MS = 180, IDLE_MS = 1000, HIDE_MS = 170 };
enum { POINTER_NONE, POINTER_PRESS, POINTER_SCROLL, POINTER_THUMB, POINTER_SWIPE };
enum { VIEWER_IDLE, VIEWER_LEAVING_GRID, VIEWER_SHOWING_ART, VIEWER_RETURNING };

static ButtonPanel_t* gExtras;
static MobileViewport_t gOutput, gSafe, gContent, gCells[MAX_ITEMS], gTrack;
static Bmp_t gChrome, gSheet, gPageLabel, gEmptySlot;
static uint32_t gIdentity = EXTRAS_PANEL_SERIAL, gPixels = EXTRAS_PANEL_SERIAL;
static int gSteam, gMusic, gScene, gColumns, gScroll, gScrollMax, gNowPlaying, gRowHeight, gMusicColumns;
static ExtrasPanelMode_t gExtrasMode;
static int gRememberedScroll[EXTRAS_MUSIC + 1][2], gRestoreScroll, gWideScroll;
static int gDirty, gLogged, gReported, gPaintedPress, gHover = -1, gPadFocus = -1;
static Bmp_t gViewerGrid, gViewerFade;
static uint32_t gViewerWindow, gViewerSerial, gViewerArmedAt;
static int gViewerPhase, gViewerLevel, gViewerSlot;
static struct GalleryEntry { char asset[32]; int present, unlocked; } gGallery[GALLERY_ITEMS];
static struct GalleryThumbnail { Bmp_t atlas; uint32_t seen; int slot; } gThumbnails[THUMB_CACHE];
static int gGalleryReady, gGalleryPages, gGalleryCols, gGalleryPage, gGalleryFocus = -1;
static int gGalleryFirstRow[GALLERY_PAGES + 1], gGalleryCount[GALLERY_PAGES];
static int gGalleryPending = -1;
static uint32_t gGallerySwitchAt, gGalleryGeneration, gGalleryFromGeneration, gThumbnailClock;
static int gGalleryDrawBudget, gGalleryDeferred;
enum { TRACK_INK_BANDS = 4 };
static struct TrackInk { Rect_t lines[TRACK_INK_BANDS]; int count; } gPortraitTrackInk[MAX_ITEMS];
static uint32_t gGalleryRefresh;
static char gGalleryChosenAsset[32];
static Bmp_t gGalleryOutgoing;
static uint32_t gGalleryOutgoingSerial;
static struct
{
	int mode, x, y, lastY, hit, over;
	uint32_t downAt;
} gPointer;
static MobileScroll_t gExtrasMomentum;
static uint32_t gExtrasMomentumScope;
static struct
{
	int hit, x, y;
	uint32_t at;
} gClick = {.hit = -1};
static struct
{
	uint32_t changedAt, nextFrame, wheelUntil;
	int active, opacity, from;
} gScrollbar;

static uint32_t NextSerial(uint32_t serial)
{
	return EXTRAS_PANEL_SERIAL | ((serial + 1) & 0x03ffffffu);
}

static void ClearViewerImages(void)
{
	Bmp_Free(&gViewerGrid);
	Bmp_Free(&gViewerFade);
	gViewerLevel = -1;
}

int ExtrasPanel_CgViewerActive(void)
{
	return !gScene && gViewerPhase == VIEWER_SHOWING_ART;
}

static DispObj_t* ViewerWindow(void)
{
	DispObj_t* owner = gViewerWindow && gGfx ? Gfx_FindWindow(gGfx, gViewerWindow) : NULL;
	return owner && owner->slotId == gViewerSlot ? owner : NULL;
}

/* These are the two window fades in the original gallery loop. The CG
 * and replay themselves are still presented by the game scene. */
void ExtrasPanel_TrackViewerFade(const Thread_t* t, uint32_t handle, int level)
{
	if(gViewerPhase != VIEWER_LEAVING_GRID && gViewerPhase != VIEWER_SHOWING_ART)
		return;
	const ModuleNode_t* module = Thread_OpcodeModule(t);
	if(!module || strcmp(module->name, "omakecg._bp") != 0)
		return;
	uint32_t offset = t->opIP - module->base;
	int steam = module->size == 6784 && Thread_ModuleFingerprint(t, module) == 0xff8010c7u;
	if(!steam && (module->size != 6848 || Thread_ModuleFingerprint(t, module) != 0x96a335e5u))
		return;
	DispObj_t* owner = gGfx ? Gfx_FindWindow(gGfx, handle) : NULL;
	if(!owner)
		return;
	if(gViewerPhase == VIEWER_LEAVING_GRID && level == 256 && offset == (steam ? 0x45fu : 0x57fu))
	{
		gViewerWindow = handle;
		gViewerSlot = owner->slotId;
	}
	else if(level == 0 && offset == (steam ? 0x204u : 0x31au) &&
		(gViewerPhase == VIEWER_SHOWING_ART || (gViewerWindow && !ViewerWindow())))
	{
		gViewerWindow = handle;
		gViewerSlot = owner->slotId;
		gViewerPhase = VIEWER_RETURNING;
		gViewerLevel = -1;
		if(gScene)
			Reading_StoryReplay(0);
	}
}

static int Contains(MobileViewport_t area, int x, int y)
{
	return area.width > 0 && area.height > 0 && x >= area.x && x < area.x + area.width &&
		y >= area.y && y < area.y + area.height;
}

static void PressReset(void)
{
	memset(&gPointer, 0, sizeof gPointer);
	gPointer.hit = gHover = -1;
}

static void ClearChrome(void)
{
	Bmp_Free(&gChrome);
	Bmp_Free(&gSheet);
	gDirty = 1;
}

void ExtrasPanel_Viewport(MobileViewport_t output, MobileViewport_t safe)
{
	if(!memcmp(&output, &gOutput, sizeof output) && !memcmp(&safe, &gSafe, sizeof safe))
		return;
	gOutput = output;
	gExtrasMomentum.active = 0;
	gSafe = safe;
	gIdentity = NextSerial(gIdentity);
	gReported = 0;
	Bmp_Free(&gGalleryOutgoing);
	ClearViewerImages();
	if(!output.width || !output.height)
	{
		gViewerPhase = VIEWER_IDLE;
		gViewerWindow = 0;
	}
	PressReset();
	gClick.hit = -1;
	ClearChrome();
}

static void ClearGallery(void)
{
	for(int i = 0; i < THUMB_CACHE; ++i)
		Bmp_Free(&gThumbnails[i].atlas);
	memset(gThumbnails, 0, sizeof gThumbnails);
	memset(gGallery, 0, sizeof gGallery);
	gGalleryFocus = gGalleryPending = -1;
	gGalleryReady = gGalleryPages = gGalleryPage = gGalleryCols = 0;
	gThumbnailClock = 0;
	gGalleryDeferred = 0;
	Bmp_Free(&gGalleryOutgoing);
}

void ExtrasPanel_ReadGalleryCatalog(void)
{
	if(!gExtras || gMusic)
		return;
	/* Both verified omakecg._bp variants populate this registry before
	 * creating the panel. The first 64 bytes are its page bitfields. */
	uint32_t address = gSteam ? 0x40084u : 0x4008cu, tagged;
	int pages = gExtras->groups[GALLERY_PAGE].count;
	if(!gGlobalMem || address + sizeof tagged > gGlobalMemSize || pages != (gSteam ? 8 : 12))
		return;
	memcpy(&tagged, gGlobalMem + address, sizeof tagged);
	const uint8_t* entries = DynMem_ReadRange(tagged, 64 + pages * GALLERY_SLOTS * 4140);
	if(!entries)
		return;
	int content = gScene ? 8 : GALLERY_SLOTS;
	int any = 0, unlockedCount = 0;
	for(int page = 0; page < pages; ++page)
	{
		int count = 0;
		for(int slot = 0; slot < content; ++slot)
		{
			int id = page * GALLERY_SLOTS + slot;
			const uint8_t* record = entries + 64 + (size_t)id * 4140;
			uint32_t type, unlocked;
			memcpy(&type, record, sizeof type);
			memcpy(&unlocked, record + 4, sizeof unlocked);
			const char* name = (const char*)record + 8;
			const char* end = memchr(name, 0, sizeof gGallery[id].asset);
			struct GalleryEntry* entry = &gGallery[id];
			entry->present = type <= 1 && end && end > name;
			entry->unlocked = entry->present && unlocked != 0;
			unlockedCount += entry->unlocked;
			if(entry->present)
			{
				memcpy(entry->asset, name, (size_t)(end - name) + 1);
				count = slot + 1;
			}
		}
		gGalleryCount[page] = count;
		if(count)
			any = page + 1;
	}
	gGalleryPages = any;
	gGalleryReady = any > 0;
	if(gGalleryReady && !gGalleryPage)
		gGalleryPage = gExtras->mobilePage;
	if(getenv("BGI_READING_TRACE"))
		fprintf(stderr, "mobile: gallery catalog pages=%d unlocked=%d scene=%d\n", any, unlockedCount, gScene);
}

void ExtrasPanel_ResetScroll(void)
{
	memset(gRememberedScroll, 0, sizeof gRememberedScroll);
	gScroll = gRestoreScroll = 0;
}

void ExtrasPanel_Start(ButtonPanel_t* panel, ExtrasPanelMode_t mode, int steam)
{
	if(panel->total > MAX_ITEMS || !panel->win->frame.pixels ||
		panel->win->frame.w != NATIVE_W || panel->win->frame.h != NATIVE_H)
		return;
	int retain = mode != EXTRAS_MUSIC && steam == gSteam && (mode == EXTRAS_SCENE) == gScene &&
		(gGalleryPending >= 0 || gViewerPhase != VIEWER_IDLE);
	ExtrasPanel_Hide(gExtras);
	if(!retain)
		ClearGallery();
	gExtras = panel;
	gExtrasMode = mode;
	gRestoreScroll = !retain;
	++gGalleryGeneration;
	gMusic = mode == EXTRAS_MUSIC;
	gScene = mode == EXTRAS_SCENE;
	gSteam = steam;
	gColumns = gScene ? 4 : 5;
	if(!retain)
		gScroll = gScrollMax = 0;
	gLogged = gReported = 0;
	memset(gPortraitTrackInk, 0, sizeof gPortraitTrackInk);
	gHover = gPadFocus = gNowPlaying = -1;
	if(gViewerPhase != VIEWER_IDLE)
		gGalleryFocus = -1;
	gScrollbar.changedAt = gScrollbar.nextFrame = GetTicks();
	gScrollbar.from = gScrollbar.opacity = REST;
	gPointer.hit = -1;
	if(!retain)
		gIdentity = NextSerial(gIdentity);
	gDirty = 1;
}

void ExtrasPanel_Hide(const ButtonPanel_t* panel)
{
	if(!gExtras || gExtras != panel)
		return;
	if(gViewerPhase == VIEWER_LEAVING_GRID)
	{
		ClearViewerImages();
		gViewerGrid = gSheet;
		gSheet = (Bmp_t){0};
	}
	else if(gGalleryPending >= 0 && gSheet.pixels)
	{
		Bmp_Free(&gGalleryOutgoing);
		gGalleryOutgoing = gSheet;
		gGalleryOutgoingSerial = gPixels;
		gSheet = (Bmp_t){0};
	}
	if(!gRestoreScroll)
		gRememberedScroll[gExtrasMode][gWideScroll] = gScroll;
	MobileScroll_Stop(&gExtrasMomentum);
	gExtras = NULL;
	PressReset();
	gClick.hit = -1;
	ClearChrome();
	Bmp_Free(&gPageLabel);
	Bmp_Free(&gEmptySlot);
	memset(&gScrollbar, 0, sizeof gScrollbar);
	if(gGalleryPending < 0 && gViewerPhase == VIEWER_IDLE)
		ClearGallery();
}

void ExtrasPanel_SetTrack(const ButtonPanel_t* panel, int track)
{
	if(gExtras == panel && gMusic)
	{
		gNowPlaying = track;
		gDirty = 1;
		Present_RequestFull();
	}
}

static int Stamp(Bmp_t* target, const Bmp_t* art, MobileViewport_t area)
{
	MobileViewport_t fit = MobileViewport_Fit(art->w, art->h, area);
	return fit.width > 0 && fit.height > 0 && PortraitPanel_StampEdges(target, art, fit);
}

static int LandscapeHeaderWidth(MobileViewport_t safe)
{
	return BGI_MIN(575, safe.width * 38 / 100);
}

static int LandscapeHeaderBottom(MobileViewport_t safe)
{
	return safe.y + 21 + LandscapeHeaderWidth(safe) * 73 / 396;
}

static void PaintHeader(Bmp_t* target, const Bmp_t* frame, MobileViewport_t area)
{
	enum { TOP = 42, WIDTH = 396, HEIGHT = 73 };
	Bmp_t ribbon;
	if(!Bmp_Alloc(&ribbon, WIDTH, HEIGHT, PM_ARGB32))
		return;
	for(int y = 0; y < HEIGHT; ++y)
	{
		const uint8_t* row = frame->pixels + (TOP + y) * frame->pitch;
		const uint8_t* sky = row + (WIDTH + 4) * 4;
		uint32_t* dst = (uint32_t*)(ribbon.pixels + y * ribbon.pitch);
		for(int x = 0; x < WIDTH; ++x)
		{
			const uint8_t* px = row + x * 4;
			/* Steam's baked MUSICmode caption has room to move MUSIC
			 * left. Each scanline of the ribbon has a uniform fill here. */
			if(gMusic && gSteam && TOP + y >= 63 && TOP + y <= 95 && x >= 44 && x < 185)
				px = row + (x + 8 < 185 ? x + 8 : 30) * 4;
			int alpha = 255;
			if(x >= 312 || TOP + y < 55 || TOP + y > 104)
			{
				int contrast = BGI_MIN(px[2] - sky[2], BGI_MIN(px[1] - sky[1], px[0] - sky[0]));
				alpha = BGI_MIN(255, BGI_MAX(0, (contrast - 5) * 3));
			}
			dst[x] = (uint32_t)alpha << 24 | (uint32_t)px[2] << 16 | (uint32_t)px[1] << 8 | px[0];
		}
	}
	Bmp_t localized = {0};
	Bmp_t title = ribbon;
	Bmp_Crop(&title, &(Rect_t){0, 0, 296, ribbon.h - 1});
	const char* heading = gMusic ? "音楽鑑賞" : gScene ? "シーン回想" : "ＣＧ鑑賞";
	if(PortraitPanel_LocalizedButtonArt(&localized, &title,
		(Rect_t){27, 19, 291, 55}, heading, PAD_UNBOUND, 0, FVHD_BUTTON_INK))
		Bmp_Blit(&ribbon, 0, 0, &localized, 0x80, 0);
	Bmp_Free(&localized);
	Stamp(target, &ribbon, area);
	Bmp_Free(&ribbon);
}

static int LoadOriginalArt(Bmp_t* bmp, const char* name, int expectedWidth, int expectedHeight, int alpha)
{
	uint8_t header[16];
	if(LoadFileRangeDecoded(header, "sysgrp.arc", name, 0, sizeof header) != 0)
		return 0;
	int width = header[0] | header[1] << 8, height = header[2] | header[3] << 8;
	int channels = header[4] / 8;
	if(width != expectedWidth || height != expectedHeight || header[5] || header[6] || header[7] ||
		(header[4] != 32 && (header[4] != 24 || alpha)) ||
		!Bmp_Alloc(bmp, width, height, alpha ? PM_ARGB32 : PM_RGB32))
		return 0;
	if(LoadFileRangeDecoded(bmp->pixels, "sysgrp.arc", name, sizeof header, width * height * channels) != 0)
	{
		Bmp_Free(bmp);
		return 0;
	}
	/* Expand the original 24-bit plates in place. */
	if(channels == 3)
		for(int i = width * height - 1; i >= 0; --i)
		{
			uint8_t* dst = bmp->pixels + i * 4;
			const uint8_t* src = bmp->pixels + i * 3;
			dst[3] = 255;
			dst[2] = src[2];
			dst[1] = src[1];
			dst[0] = src[0];
		}
	return 1;
}

static int LoadPageLabel(void)
{
	if(gPageLabel.pixels)
		return 1;
	if(gMobileJapanese)
	{
		char encoded[40];
		const char* caption = MobileLabel_Text((MobileLabel_t){"PAGE:", "ページ"}, encoded, sizeof encoded);
		return PortraitPanel_RenderCaption(&gPageLabel, "sans", 1, caption, 34,
			0x00ffffffu, 0x00324555u);
	}
	const char* name = gSteam ? "SGCG210000" : "SGCG200100";
	uint8_t header[16];
	if(LoadFileRangeDecoded(header, "sysgrp.arc", name, 0, sizeof header) != 0 ||
		header[1] || header[3] || header[4] != 32 || header[5] || header[6] || header[7] ||
		header[0] < 90 || header[0] > 140 || header[2] < 20 || header[2] > 45)
		return PortraitPanel_RenderCaption(&gPageLabel, "Times New Roman", 1, "PAGE:", 34,
			0x00ffffffu, 0x00324555u);
	if(!Bmp_Alloc(&gPageLabel, header[0], header[2], PM_ARGB32))
		return 0;
	if(LoadFileRangeDecoded(gPageLabel.pixels, "sysgrp.arc", name, sizeof header,
		gPageLabel.pitch * gPageLabel.h) != 0)
	{
		Bmp_Free(&gPageLabel);
		return 0;
	}
	return 1;
}

static int PrepareChrome(MobileViewport_t* safe, int* wide)
{
	int width = MobileViewport_LandscapeCanvas(gOutput, gSafe, safe);
	int height = NATIVE_H;
	*wide = width > 0;
	if(!*wide)
	{
		width = VERTICAL_W;
		height = BGI_MIN(LIMIT_H, (int)((int64_t)width * gOutput.height / gOutput.width));
		*safe = (MobileViewport_t){gSafe.x * width / gOutput.width, gSafe.y * height / gOutput.height,
			gSafe.width * width / gOutput.width, gSafe.height * height / gOutput.height};
	}
	if(safe->width < 320 || safe->height < 420)
		return 0;
	if(gChrome.pixels)
		return 1;
	/* The live desktop frame already includes the slot outlines at their
	 * 4:3 positions. Use the original uncomposed plate so they can reflow. */
	Bmp_t original = {0};
	const char* name = gMusic ? "SGMusic990000" : gScene ? "SGScene990000" : "SGCG990000";
	if(!LoadOriginalArt(&original, name, NATIVE_W, NATIVE_H, 0))
		return 0;
	if(!Bmp_Alloc(&gChrome, width, height, PM_RGB32) || !Bmp_Alloc(&gSheet, width, height, PM_RGB32))
	{
		Bmp_Free(&original);
		ClearChrome();
		return 0;
	}
	/* The authored backdrop includes the feather/halftone or crown
	 * decoration. Anchor the crop toward that part of the image, while
	 * lifting only the header so it stays in the safe area. */
	int artTop = *wide || height < width * 2 ? 116 : 0;
	Bmp_t art = original;
	MobileViewport_t crop = MobileViewport_AspectCrop(art.w, art.h - artTop,
		(MobileViewport_t){0, 0, width, height});
	if(*wide)
		crop.y = art.h - artTop - crop.height;
	else
		crop.x = !gSteam && !gMusic ? art.w - crop.width :
			BGI_MIN(art.w - crop.width, (art.w * (gMusic ? 6 : 5) / 10) - crop.width / 2);
	int y = artTop + crop.y;
	Bmp_Crop(&art, &(Rect_t){crop.x, y, crop.x + crop.width - 1, y + crop.height - 1});
	art.mode = PM_RGB32;
	Blit_Scale(&gChrome, &art, (width << 16) / art.w, (height << 16) / art.h);
	int left = safe->x + (*wide ? 30 : 16);
	int headerWidth = *wide ? LandscapeHeaderWidth(*safe) : BGI_MIN(420, safe->width * 75 / 100);
	int headerY = safe->y + (*wide ? 21 : 14);
	PaintHeader(&gChrome, &original, (MobileViewport_t){left, headerY, headerWidth,
		*wide ? LandscapeHeaderBottom(*safe) - headerY : 71});
	Bmp_Free(&original);
	return 1;
}

static int GetButtonVisual(int flat, Bmp_t* bitmap, int focus, int selected, int pressed)
{
	ButtonPanel_t* p = gExtras;
	const PanelInfo_t* info = &p->buttons[flat];
	int32_t art;
	if(info->hasBitmap && info->button->enabled && info->button->bmpSelected >= 0 &&
		(pressed || (!focus && selected && gMusic && flat == gNowPlaying)) &&
		BmpMgr_GetInfo(gPanelBmpMgr, bitmap, info->button->bmpSelected) && bitmap->pixels)
		return 1;
	return info->hasBitmap && PANEL_VT(p)->getBitmap(p, &art, info->group, info->index, focus, selected) &&
		art >= 0 && BmpMgr_GetInfo(gPanelBmpMgr, bitmap, art) && bitmap->pixels;
}

static int GetButton(int flat, Bmp_t* bitmap)
{
	int pressed = flat == gClick.hit || (flat == gPadFocus && MobilePad_ConfirmHeld());
	return GetButtonVisual(flat, bitmap, flat == gHover || flat == gPadFocus, 1, pressed);
}

static void PaintButton(int flat, MobileViewport_t area)
{
	Bmp_t art;
	if(GetButton(flat, &art))
	{
		gCells[flat] = area;
		Stamp(&gSheet, &art, area);
	}
}

static void PaintBackButton(int flat, MobileViewport_t area, int right)
{
	if(!Reading_LeftHandControls())
		area.x = right - area.width;
	Bmp_t art, hint = {0};
	int pressed = flat == gClick.hit || MobilePad_ActionHeld(PAD_BACK) ||
		(flat == gPadFocus && MobilePad_ConfirmHeld());
	if(!GetButtonVisual(flat, &art, flat == gHover || flat == gPadFocus, 1, pressed))
		return;
	gCells[flat] = area;
	uint32_t ink = gSteam ? 0x000d2d2du : gMusic ? 0x00ffffffu : 0x00231815u;
	Stamp(&gSheet, PortraitPanel_BackButtonArt(&hint, &art, gSteam, ink) ? &hint : &art, area);
	Bmp_Free(&hint);
}

static void PaintScrollbar(void);
static int SetScroll(int scroll);
static int Enabled(int index);
static void Invalidate(void);

static MobileViewport_t GalleryCell(int id)
{
	int page = id / GALLERY_SLOTS, slot = id % GALLERY_SLOTS;
	int col = slot % gGalleryCols, row = gGalleryFirstRow[page] + slot / gGalleryCols;
	int left = gContent.x + col * gContent.width / gGalleryCols;
	int right = gContent.x + (col + 1) * gContent.width / gGalleryCols;
	return (MobileViewport_t){left + 6, gContent.y + row * gRowHeight + 6, right - left - 12, gRowHeight - 12};
}

static int GalleryVisible(MobileViewport_t cell)
{
	return cell.y + cell.height > gContent.y && cell.y < gContent.y + gContent.height;
}

static void GalleryStamp(const Bmp_t* source, MobileViewport_t cell)
{
	MobileViewport_t fit = MobileViewport_Fit(source->w, source->h, cell);
	if(fit.y >= gContent.y && fit.y + fit.height <= gContent.y + gContent.height)
	{
		if(fit.width > 0 && fit.height > 0)
			PortraitPanel_StampEdges(&gSheet, source, fit);
		return;
	}
	int y = BGI_MAX(gContent.y, fit.y), end = BGI_MIN(gContent.y + gContent.height, fit.y + fit.height);
	Bmp_t art;
	if(fit.width <= 0 || y >= end || !Bmp_Alloc(&art, fit.width, fit.height, source->mode))
		return;
	Blit_Scale(&art, source, (fit.width << 16) / source->w, (fit.height << 16) / source->h);
	Bmp_t crop = art;
	Bmp_Crop(&crop, &(Rect_t){0, y - fit.y, art.w - 1, end - fit.y - 1});
	Bmp_Blit(&gSheet, fit.x, y, &crop, crop.mode == PM_ARGB32 ? 1 : 0, 0);
	Bmp_Free(&art);
}

static int GalleryAtlas(int id, Bmp_t* frame, int state)
{
	struct GalleryThumbnail* oldest = &gThumbnails[0], *item = NULL;
	for(int i = 0; i < THUMB_CACHE; ++i)
	{
		struct GalleryThumbnail* test = &gThumbnails[i];
		if(test->seen && test->slot == id)
		{
			item = test;
			break;
		}
		if(test->seen < oldest->seen)
			oldest = test;
	}
	int width = gScene ? 261 : 188, height = gScene ? 195 : 140;
	if(!item)
	{
		if(gGalleryDrawBudget <= 0)
		{
			gGalleryDeferred = 1;
			return 0;
		}
		--gGalleryDrawBudget;
		item = oldest;
		Bmp_Free(&item->atlas);
		item->slot = id;
		Bmp_t atlas = {0};
		if(Reading_LoadHudSampleArt(&atlas, "data02xxx.arc", gGallery[id].asset, 1) ||
			Reading_LoadHudSampleArt(&atlas, "data02xxx.arc", gGallery[id].asset, 0))
		{
			if(atlas.w == width * 3 && atlas.h == height)
				item->atlas = atlas;
			else
				Bmp_Free(&atlas);
		}
	}
	item->seen = ++gThumbnailClock;
	if(!item->atlas.pixels)
		return 0;
	*frame = item->atlas;
	int x = state * width;
	Bmp_Crop(frame, &(Rect_t){x, 0, x + width - 1, height - 1});
	return frame->pixels != NULL;
}

static void PaintGalleryRows(int left, int right, int top, int gridBottom, int columns)
{
	int anchorPage = BGI_MAX(0, gGalleryPage - 1), anchorSlot = 0, anchorOffset = 0, oldPitch = gRowHeight;
	gGalleryDrawBudget = 3;
	gGalleryDeferred = 0;
	if(gGalleryCols > 0 && oldPitch > 0)
	{
		int row = gScroll / oldPitch;
		anchorPage = 0;
		while(anchorPage + 1 < gGalleryPages && row >= gGalleryFirstRow[anchorPage + 1])
			++anchorPage;
		anchorSlot = (row - gGalleryFirstRow[anchorPage]) * gGalleryCols;
		anchorOffset = gScroll % oldPitch;
	}
	int width = right - left;
	enum { SCROLLBAR_WIDTH = 8, SCROLLBAR_GAP = 24 };
	gContent = (MobileViewport_t){left, top, width - SCROLLBAR_WIDTH - SCROLLBAR_GAP, gridBottom - top};
	gTrack = (MobileViewport_t){right - SCROLLBAR_WIDTH, top, SCROLLBAR_WIDTH, gContent.height};
	int pitch = (gContent.width / columns - 12) * 3 / 4 + 12;
	int changed = gGalleryCols != columns || gRowHeight != pitch;
	gGalleryCols = columns;
	gRowHeight = pitch;
	gGalleryFirstRow[0] = 0;
	for(int page = 0; page < gGalleryPages; ++page)
		gGalleryFirstRow[page + 1] = gGalleryFirstRow[page] + (gGalleryCount[page] + columns - 1) / columns;
	gScrollMax = BGI_MAX(0, gGalleryFirstRow[gGalleryPages] * gRowHeight - gContent.height);
	int restored = gRestoreScroll;
	if(restored)
	{
		gScroll = gRememberedScroll[gExtrasMode][gWideScroll];
		gRestoreScroll = 0;
	}
	else if(changed)
	{
		gScroll = (gGalleryFirstRow[anchorPage] + anchorSlot / columns) * gRowHeight;
		if(oldPitch > 0)
			gScroll += anchorOffset * gRowHeight / oldPitch;
		if(gGalleryFocus >= 0)
		{
			MobileViewport_t focus = GalleryCell(gGalleryFocus);
			int top = focus.y - gContent.y, bottom = top + focus.height;
			gScroll = top < gScroll ? top : BGI_MAX(gScroll, bottom - gContent.height);
		}
	}
	gScroll = BGI_MAX(0, BGI_MIN(gScrollMax, gScroll));
	if(restored)
	{
		int row = gScroll / gRowHeight, page = 0;
		while(page + 1 < gGalleryPages && (row >= gGalleryFirstRow[page + 1] ||
			(gScrollMax > 0 && gScroll == gScrollMax)))
			++page;
		gGalleryPage = page + 1;
	}

	if(!gEmptySlot.pixels)
		LoadOriginalArt(&gEmptySlot, gScene ? "SGScene990100" : "SGCG990100",
			gScene ? 269 : 196, gScene ? 203 : 148, 1);
	for(int page = 0; page < gGalleryPages; ++page)
		for(int slot = 0; slot < gGalleryCount[page]; ++slot)
		{
			int id = page * GALLERY_SLOTS + slot;
			MobileViewport_t cell = GalleryCell(id);
			cell.y -= gScroll + MobileScroll_EdgeOffset(&gExtrasMomentum);
			if(!GalleryVisible(cell))
				continue;
			if(gEmptySlot.pixels)
				GalleryStamp(&gEmptySlot, cell);
			if(!gGallery[id].unlocked)
				continue;
			int hit = GALLERY_FIRST_ITEM + id;
			int focus = gHover == hit || gGalleryFocus == id;
			int pressed = gClick.hit == hit || id == gGalleryPending ||
				(gGalleryFocus == id && MobilePad_ConfirmHeld());
			Bmp_t entry;
			if((page + 1 == gExtras->mobilePage &&
					GetButtonVisual(gExtras->groups[GALLERY_PAGE].count + slot, &entry, focus, 0, pressed)) ||
				GalleryAtlas(id, &entry, pressed ? 2 : focus))
			{
				MobileViewport_t interior = cell;
				if(gEmptySlot.pixels)
				{
					interior = MobileViewport_Fit(gEmptySlot.w, gEmptySlot.h, cell);
					int horizontal = 4 * interior.width / gEmptySlot.w;
					int vertical = 4 * interior.height / gEmptySlot.h;
					interior.x += horizontal;
					interior.y += vertical;
					interior.width -= horizontal * 2;
					interior.height -= vertical * 2;
				}
				GalleryStamp(&entry, interior);
			}
		}
	PaintScrollbar();
}

static void PaintGrid(MobileViewport_t safe, int wide)
{
	int pages = gExtras->groups[GALLERY_PAGE].count;
	int count = gExtras->groups[GALLERY_CONTENT].count;
	int slots = gScene ? 12 : count;
	int left = safe.x + BGI_MAX(18, safe.width / 28);
	int right = safe.x + safe.width - (left - safe.x);
	int bottom = safe.y + safe.height;
	int foot = wide ? 135 : 104;
	int columns = wide ? gColumns : (gColumns >= 5 ? 3 : 2);
	int visiblePages = 0;
	for(int i = 0; i < pages; ++i)
		visiblePages += gExtras->buttons[i].hasBitmap != 0;
	int pageWidth = BGI_MIN(610, (right - left) * (wide ? 56 : 100) / 100);
	int pageX = right - pageWidth, pageY = safe.y + (wide ? 24 : 91);
	int pageLabel = BGI_MIN(142, pageWidth * 24 / 100), tabWidth = pageWidth - pageLabel;
	int tabHeight = wide ? 47 : 57;
	int tabRows = !wide && visiblePages > 8 ? 2 : 1;
	int tabsPerRow = (visiblePages + tabRows - 1) / tabRows;
	int pagerHeight = tabRows * tabHeight;
	if(visiblePages)
	{
		int tabX = pageX + pageLabel, shown = 0;
		Bmp_t plate = gSheet;
		Bmp_Crop(&plate, &(Rect_t){pageX, pageY, right - 1, pageY + pagerHeight - 1});
		Blit_Dim(&plate, &plate, 116);
		if(LoadPageLabel())
			Stamp(&gSheet, &gPageLabel, (MobileViewport_t){pageX + 5, pageY + 6, pageLabel - 9, tabHeight - 12});
		for(int i = 0; i < pages; ++i)
			if(gExtras->buttons[i].hasBitmap)
			{
				int col = shown % tabsPerRow, row = shown / tabsPerRow;
				int x = tabX + col * tabWidth / tabsPerRow;
				int end = tabX + (col + 1) * tabWidth / tabsPerRow;
					++shown;
				MobileViewport_t tab = {x + 2, pageY + row * tabHeight + 3, end - x - 4, tabHeight - 6};
				if(!gGalleryReady)
					PaintButton(i, tab);
				else
				{
					Bmp_t art;
					int selected = i + 1 == gGalleryPage;
					int focus = i == gHover || i == gPadFocus;
					int press = i == gClick.hit || (i == gPadFocus && MobilePad_ConfirmHeld());
					int asset = selected && !focus && !press ? gExtras->buttons[i].button->bmpSelected : -1;
					if((asset >= 0 && BmpMgr_GetInfo(gPanelBmpMgr, &art, asset) && art.pixels) ||
						GetButtonVisual(i, &art, selected || focus, 0, press))
					{
						Stamp(&gSheet, &art, tab);
						gCells[i] = tab;
					}
				}
			}
	}
	int top = pageY + pagerHeight + (wide ? 42 : 27);
	if(wide)
		top = BGI_MAX(top, LandscapeHeaderBottom(safe) + 20);
	int rows = BGI_MAX(1, (slots + columns - 1) / columns);
	int pitch = BGI_MIN((bottom - foot - top) / rows, (right - left) * 3 / (columns * 4) + 14);
	int gridBottom = bottom - foot;
	if(gGalleryReady && gridBottom > top)
	{
		PaintGalleryRows(left, right, top, gridBottom, columns);
		MobileViewport_t back = {left, bottom - foot + 11, BGI_MIN(wide ? 326 : 220, (right - left) / 2), foot - 22};
		PaintBackButton(pages + count, back, right);
		if(!gLogged && gExtras->mobilePage == 1 && getenv("BGI_READING_TRACE"))
		{
			MobileViewport_t cell = GalleryCell(0);
			cell.y -= gScroll;
			if(gGallery[0].unlocked && GalleryVisible(cell))
				fprintf(stderr, "mobile: %sgallery first cell %d %d %d %d\n", gSteam ? "steam " : "",
					cell.x + cell.width / 2, cell.y + cell.height / 2, gSheet.w, gSheet.h);
			else
				fprintf(stderr, "mobile: %sgallery first cell locked\n", gSteam ? "steam " : "");
			gLogged = 1;
		}
		return;
	}
	top += BGI_MAX(0, (gridBottom - top - rows * pitch) / 2);
	/* Keep the space occupied by disabled preview cells and retain their
	 * artwork; only the original live slots are accepted by input. */
	int gap = wide ? 12 : 8;
	if(!gEmptySlot.pixels)
		LoadOriginalArt(&gEmptySlot, gScene ? "SGScene990100" : "SGCG990100",
			gScene ? 269 : 196, gScene ? 203 : 148, 1);
	for(int i = 0; i < slots; ++i)
	{
		int col = i % columns, row = i / columns;
		int x = left + col * (right - left) / columns;
		int end = left + (col + 1) * (right - left) / columns;
		MobileViewport_t area = {x + gap, top + row * pitch + gap, end - x - gap * 2, pitch - gap * 2};
		if(gEmptySlot.pixels)
			Stamp(&gSheet, &gEmptySlot, area);
		PaintButton(pages + i, area);
	}
	PaintBackButton(pages + count, (MobileViewport_t){left, bottom - foot + 11,
		BGI_MIN(wide ? 326 : 220, (right - left) / 2), foot - 22}, right);
	if(!gLogged && gSteam && gExtras->mobilePage == 1 && getenv("BGI_READING_TRACE"))
	{
		const PanelInfo_t* first = &gExtras->buttons[pages];
		if(first->hasBitmap && first->button->enabled && first->button->hitMaskBmp != -2 && gCells[pages].width)
		{
			MobileViewport_t cell = gCells[pages];
			fprintf(stderr, "mobile: steam gallery first cell %d %d %d %d\n",
				cell.x + cell.width / 2, cell.y + cell.height / 2, gSheet.w, gSheet.h);
		}
		else
			fprintf(stderr, "mobile: steam gallery first cell locked\n");
		gLogged = 1;
	}
}

/* The native labels can contain two right-aligned lines in one sprite.
 * Measure each line from the resting art so interaction cannot move it. */
static const struct TrackInk* PortraitTrackInk(int flat, const Bmp_t* label)
{
	struct TrackInk* ink = &gPortraitTrackInk[flat];
	if(ink->count)
		return ink;
	Bmp_t rest;
	int id = gExtras->buttons[flat].button->bmpNormal;
	if(BmpMgr_GetInfo(gPanelBmpMgr, &rest, id) && rest.pixels && rest.mode == PM_ARGB32 &&
		rest.w == label->w && rest.h == label->h)
	{
		for(int y = 0; y < rest.h; ++y)
		{
			const uint8_t* row = rest.pixels + y * rest.pitch;
			int first = rest.w, last = -1;
			for(int x = 0; x < rest.w; ++x)
				if(row[x * 4 + 3] > 12)
				{
					first = BGI_MIN(first, x);
					last = x;
				}
			if(last < 0)
				continue;
			Rect_t* line = ink->count ? &ink->lines[ink->count - 1] : NULL;
			if(!line || (y - line->b > 2 && ink->count < TRACK_INK_BANDS))
				ink->lines[ink->count++] = (Rect_t){first, y, last, y};
			else
			{
				line->l = BGI_MIN(line->l, first);
				line->r = BGI_MAX(line->r, last);
				line->b = y;
			}
		}
	}
	if(!ink->count)
		ink->lines[ink->count++] = (Rect_t){0, 0, label->w - 1, label->h - 1};
	return ink;
}

static void PaintTrack(int flat, MobileViewport_t cell)
{
	Bmp_t label;
	if(!GetButton(flat, &label))
		return;
	MobileViewport_t visible = cell;
	int end = BGI_MIN(cell.y + cell.height, gContent.y + gContent.height);
	visible.y = BGI_MAX(cell.y, gContent.y);
	visible.height = end - visible.y;
	if(visible.height <= 0)
		return;
	gCells[flat] = visible;
	MobileViewport_t fit = MobileViewport_Fit(label.w, label.h, (MobileViewport_t){
		cell.x + 14, cell.y + 4, cell.width - 28, cell.height - 8});
	/* Clip on the authored list viewport without squashing a partial row. */
	Bmp_t art;
	if(fit.width <= 0 || fit.height <= 0 || !Bmp_Alloc(&art, fit.width, fit.height, label.mode))
		return;
	Blit_Scale(&art, &label, (fit.width << 16) / label.w, (fit.height << 16) / label.h);
	const struct TrackInk whole = {{{0, 0, label.w - 1, label.h - 1}}, 1};
	const struct TrackInk* ink = gMusicColumns == 1 ? PortraitTrackInk(flat, &label) : &whole;
	for(int i = 0; i < ink->count; ++i)
	{
		Rect_t line = ink->lines[i];
		int top = i ? (ink->lines[i - 1].b + line.t + 1) / 2 : 0;
		int bottom = i + 1 < ink->count ? (line.b + ink->lines[i + 1].t + 1) / 2 : label.h;
		top = BGI_MAX(gContent.y, fit.y + top * art.h / label.h);
		bottom = BGI_MIN(gContent.y + gContent.height, fit.y + bottom * art.h / label.h);
		if(bottom > top)
		{
			Bmp_t crop = art;
			int left = BGI_MAX(0, line.l - 2) * art.w / label.w;
			Bmp_Crop(&crop, &(Rect_t){left, top - fit.y, art.w - 1, bottom - fit.y - 1});
			Bmp_Blit(&gSheet, gMusicColumns == 1 ? cell.x + 14 : fit.x, top, &crop,
				crop.mode == PM_ARGB32 ? 1 : 0, 0);
		}
	}
	Bmp_Free(&art);
}

static void PaintScrollbar(void)
{
	MobileScroll_DrawShadows(&gSheet, (Rect_t){gContent.x, gContent.y,
		gContent.x + gContent.width - 1, gContent.y + gContent.height - 1}, gScroll > 0, gScroll < gScrollMax);
	if(gScrollMax <= 0 || !gScrollbar.opacity)
		return;
	int content = gContent.height + gScrollMax;
	int height = BGI_MAX(27, gTrack.height * gContent.height / content);
	int top = gTrack.y + (gTrack.height - height) * gScroll / gScrollMax;
	Bmp_t track = gSheet, thumb = gSheet;
	Bmp_Crop(&track, &(Rect_t){gTrack.x + 1, gTrack.y, gTrack.x + gTrack.width - 2, gTrack.y + gTrack.height - 1});
	Bmp_Crop(&thumb, &(Rect_t){gTrack.x, top, gTrack.x + gTrack.width - 1, top + height - 1});
	Blit_Tint(&track, &track, 0x006c7484, gScrollbar.opacity / 2);
	Blit_Tint(&thumb, &thumb, 0x00ecf0f8, gScrollbar.opacity);
}

static MobileViewport_t TrackArea(int index)
{
	int tracks = gExtras->groups[TRACK].count;
	int rows = (tracks + gMusicColumns - 1) / gMusicColumns;
	int width = (gContent.width - 22) / gMusicColumns;
	/* The original list fills the first column before the second. */
	return (MobileViewport_t){gContent.x + index / rows * width,
		gContent.y + index % rows * gRowHeight, width, gRowHeight};
}

static void PaintMusic(MobileViewport_t safe, int wide)
{
	int bottom = safe.y + safe.height, margin = BGI_MAX(18, safe.width / 30);
	int tracks = gExtras->groups[TRACK].count;
	int oldColumns = gMusicColumns, oldHeight = gContent.height;
	gMusicColumns = wide ? 2 : 1;
	int rows = (tracks + gMusicColumns - 1) / gMusicColumns;
	int top = wide ? LandscapeHeaderBottom(safe) + 22 : safe.y + 108;
	int footer = wide ? 142 : 109;
	gRowHeight = wide ? 80 : 92;
	gContent = (MobileViewport_t){safe.x + margin, top, safe.width - margin * 2, bottom - top - footer};
	gTrack = (MobileViewport_t){gContent.x + gContent.width - 8, top, 5, gContent.height};
	gScrollMax = BGI_MAX(0, rows * gRowHeight - gContent.height);
	if((gMusicColumns != oldColumns || gContent.height != oldHeight) && (unsigned)gPadFocus < (unsigned)tracks)
	{
		int focusTop = TrackArea(gPadFocus).y - gContent.y;
		gScroll = focusTop < gScroll ? focusTop : BGI_MAX(gScroll, focusTop + gRowHeight - gContent.height);
	}
	if(gRestoreScroll)
	{
		gScroll = gRememberedScroll[gExtrasMode][gWideScroll];
		gRestoreScroll = 0;
	}
	gScroll = BGI_MIN(gScroll, gScrollMax);
	for(int i = 0; i < tracks; ++i)
	{
		MobileViewport_t cell = TrackArea(i);
		cell.y -= gScroll + MobileScroll_EdgeOffset(&gExtrasMomentum);
		PaintTrack(i, cell);
	}
	PaintScrollbar();
	MobileViewport_t back = {gContent.x, bottom - footer + 16, BGI_MIN(wide ? 332 : 236, gContent.width / 2), footer - 26};
	PaintBackButton(tracks, back, gContent.x + gContent.width);
}

static const Bmp_t* ViewerTransition(uint32_t* serial, DispObj_t** window, uint32_t* identity)
{
	if(gViewerPhase != VIEWER_LEAVING_GRID && gViewerPhase != VIEWER_RETURNING)
		return NULL;
	if(!gViewerWindow && GetTicks() - gViewerArmedAt > 2000)
	{
		gViewerPhase = VIEWER_IDLE;
		ClearViewerImages();
		return NULL;
	}
	DispObj_t* owner = ViewerWindow();
	if(gViewerWindow && !owner)
	{
		gViewerPhase = gViewerPhase == VIEWER_LEAVING_GRID ? VIEWER_SHOWING_ART : VIEWER_IDLE;
		gViewerWindow = 0;
		if(gViewerPhase == VIEWER_SHOWING_ART)
			Bmp_Free(&gViewerFade);
		else
			ClearViewerImages();
		return NULL;
	}
	int level = owner ? DispObj_EffectiveLevel(owner) : 0;
	static uint32_t black;
	static Bmp_t blank = {.pixels = (uint8_t*)&black, .w = 1, .h = 1, .pitch = 4, .mode = PM_RGB32, .bpp = 4};
	const Bmp_t* result = gViewerGrid.pixels ? &gViewerGrid : &blank;
	if(level != gViewerLevel)
	{
		if(level && gViewerGrid.pixels && (gViewerFade.pixels ||
			Bmp_Alloc(&gViewerFade, gViewerGrid.w, gViewerGrid.h, PM_RGB32)))
			Blit_Dim(&gViewerFade, &gViewerGrid, level);
		gViewerLevel = level;
		gPixels = gViewerSerial = NextSerial(gPixels);
	}
	if(level && gViewerFade.pixels)
		result = &gViewerFade;
	*serial = gViewerSerial;
	*identity = EXTRAS_PANEL_SERIAL;
	*window = NULL;
	return result;
}

const Bmp_t* ExtrasPanel_Bitmap(uint32_t* serial, DispObj_t** window, uint32_t* identity)
{
	if(!gOutput.width || !gOutput.height)
		return NULL;
	if(!PortraitPanel_Active(gExtras) || !gExtras->win->frameVisible)
	{
		if(gGalleryPending >= 0 && (gGalleryOutgoing.pixels || gSheet.pixels))
		{
			*serial = gGalleryOutgoing.pixels ? gGalleryOutgoingSerial : gPixels;
			*window = NULL;
			*identity = gIdentity;
			return gGalleryOutgoing.pixels ? &gGalleryOutgoing : &gSheet;
		}
		return ViewerTransition(serial, window, identity);
	}
	MobileViewport_t safe;
	int wide;
	if(!PrepareChrome(&safe, &wide))
		return NULL;
	if(gViewerPhase == VIEWER_RETURNING || gViewerPhase == VIEWER_SHOWING_ART)
	{
		ClearViewerImages();
		gViewerPhase = VIEWER_IDLE;
		gViewerWindow = 0;
	}
	int press = MobilePad_ConfirmHeld();
	static int paintedBack;
	int backStyle = MobilePad_IsActive() ?
		(MobilePad_EffectiveFamily() << 8) | (MobilePad_GetBinding(PAD_BACK) + 1) |
		(MobilePad_ActionHeld(PAD_BACK) << 16) : 0;
	backStyle |= Reading_LeftHandControls() << 17;
	if(gDirty || gPaintedPress != press || paintedBack != backStyle)
	{
		gPaintedPress = press;
		paintedBack = backStyle;
		Bmp_CopyRect(&gSheet, &gChrome);
		memset(gCells, 0, sizeof gCells);
		gWideScroll = wide != 0;
		if(gMusic)
			PaintMusic(safe, wide);
		else
			PaintGrid(safe, wide);
		if(!gReported && getenv("BGI_READING_TRACE"))
		{
			fprintf(stderr, "mobile: extras full-bleed %s canvas=%dx%d columns=%d\n",
				gMusic ? "music" : gScene ? "scene" : "gallery", gSheet.w, gSheet.h,
				gMusic ? gMusicColumns : (wide ? gColumns : (gColumns >= 5 ? 3 : 2)));
			gReported = 1;
		}
		gPixels = NextSerial(gPixels);
		gDirty = 0;
	}
	*serial = gPixels;
	*identity = gIdentity;
	*window = &gExtras->win->obj;
	return &gSheet;
}

const Bmp_t* ExtrasPanel_Frame(const DispObj_t* window)
{
	return gExtras && window == &gExtras->win->obj ? &gExtras->win->frame : NULL;
}

static void Invalidate(void)
{
	gDirty = 1;
	Present_RequestFull();
}

static int SetScroll(int scroll)
{
	scroll = BGI_MAX(0, BGI_MIN(gScrollMax, scroll));
	if(scroll == gScroll)
		return 0;
	gScroll = scroll;
	if(gGalleryReady && gScrollMax > 0 && gRowHeight > 0)
	{
		int row = scroll / gRowHeight;
		int page = 0;
		while(page + 1 < gGalleryPages && (row >= gGalleryFirstRow[page + 1] || scroll == gScrollMax))
			++page;
		if(gGalleryPage != page + 1 && getenv("BGI_READING_TRACE"))
			fprintf(stderr, "mobile: gallery scroll page %d\n", page + 1);
		gGalleryPage = page + 1;
	}
	Invalidate();
	return 1;
}

static int Enabled(int index)
{
	if((unsigned)index >= (unsigned)gExtras->total)
		return 0;
	const PanelInfo_t* info = &gExtras->buttons[index];
	return info->hasBitmap && info->button->enabled && info->button->hitMaskBmp != -2;
}

static int GallerySlotEnabled(int id)
{
	if((unsigned)id >= (unsigned)(gGalleryPages * GALLERY_SLOTS) || !gGallery[id].unlocked)
		return 0;
	int page = id / GALLERY_SLOTS;
	int native = gExtras->groups[GALLERY_PAGE].count + id % GALLERY_SLOTS;
	return page + 1 == gExtras->mobilePage ? Enabled(native) : Enabled(page);
}

static int Hit(int x, int y)
{
	for(int i = 0; i < gExtras->total; ++i)
		if(Contains(gCells[i], x, y) && Enabled(i))
			return i;
	int nearest = -1, distance = 13;
	if(gGalleryReady && gGalleryCols > 0 && Contains(gContent, x, y))
	{
		for(int id = 0; id < gGalleryPages * GALLERY_SLOTS; ++id)
		{
			MobileViewport_t cell = GalleryCell(id);
			cell.y -= gScroll;
			int hit = MobileScroll_HitDistance(cell, x, y, 6, 6);
			if(hit >= 0 && hit < distance && GallerySlotEnabled(id))
				nearest = GALLERY_FIRST_ITEM + id, distance = hit;
		}
	}
	return nearest;
}

static void Activate(int flat, int x, int y)
{
	if(!Enabled(flat))
		return;
	MobileViewport_t cell = gCells[flat];
	Bmp_t art;
	if(GetButton(flat, &art) && cell.width && cell.height)
	{
		MobileViewport_t fit = MobileViewport_Fit(art.w, art.h, cell);
		if(fit.width && fit.height)
		{
			gExtras->clickX = BGI_MAX(0, BGI_MIN(art.w - 1, (x - fit.x) * art.w / fit.width));
			gExtras->clickY = BGI_MAX(0, BGI_MIN(art.h - 1, (y - fit.y) * art.h / fit.height));
		}
	}
	int decided = flat == gExtras->total - 1 ?
		Reading_TitleTransition(gExtras, flat, EXTRAS_PANEL_SERIAL, PORTRAIT_COVER_TITLE_SERIAL, &gSheet) :
		PortraitPanel_Decide(gExtras, flat);
	if(getenv("BGI_READING_TRACE"))
		fprintf(stderr, "mobile: extras item %d decision=%d\n", flat, decided);
	if(decided)
	{
		if(!gMusic && gExtras->buttons[flat].group == GALLERY_CONTENT && gSheet.pixels)
		{
			gViewerPhase = VIEWER_LEAVING_GRID;
			gViewerWindow = 0;
			gViewerArmedAt = GetTicks();
			if(gScene)
				Reading_StoryReplay(1);
		}
		Invalidate();
	}
}

static int SelectGalleryPage(int page)
{
	if(page < 0 || page >= gGalleryPages || !gGalleryCount[page])
		return 0;
	SetScroll(gGalleryFirstRow[page] * gRowHeight);
	gGalleryPage = page + 1;
	gScrollbar.wheelUntil = GetTicks() + 240;
	Invalidate();
	return 1;
}

static void ShowGallerySlot(int slot)
{
	MobileViewport_t cell = GalleryCell(slot);
	int top = cell.y - gContent.y, bottom = top + cell.height;
	if(SetScroll(top < gScroll ? top : BGI_MAX(gScroll, bottom - gContent.height)))
		gScrollbar.wheelUntil = GetTicks() + 240;
}

static void ActivateGallerySlot(int id, int x, int y)
{
	if(!GallerySlotEnabled(id) || gGalleryPending >= 0)
		return;
	int page = id / GALLERY_SLOTS, slot = id % GALLERY_SLOTS;
	if(page + 1 != gExtras->mobilePage)
	{
		gGalleryPending = id;
		gGallerySwitchAt = GetTicks();
		gGalleryFromGeneration = gGalleryGeneration;
		memcpy(gGalleryChosenAsset, gGallery[id].asset, sizeof gGalleryChosenAsset);
		Invalidate();
		if(!PortraitPanel_Decide(gExtras, page))
			gGalleryPending = -1;
		else if(getenv("BGI_READING_TRACE"))
			fprintf(stderr, "mobile: gallery native page %d for slot %d\n", page + 1, slot + 1);
		return;
	}
	int native = gExtras->groups[GALLERY_PAGE].count + slot;
	MobileViewport_t cell = GalleryCell(id);
	cell.y -= gScroll;
	gCells[native] = cell;
	Activate(native, x, y);
	gCells[native] = (MobileViewport_t){0};
}

static void ActivateExtraHit(int hit, int x, int y)
{
	if(gGalleryReady && hit >= GALLERY_FIRST_ITEM)
		ActivateGallerySlot(hit - GALLERY_FIRST_ITEM, x, y);
	else if(gGalleryReady && hit >= 0 && hit < gGalleryPages)
		SelectGalleryPage(hit);
	else
		Activate(hit, x, y);
}

static void ClickExtraHit(int hit, int x, int y)
{
	if(hit < 0 || gClick.hit >= 0)
		return;
	gClick.hit = hit;
	gClick.x = x;
	gClick.y = y;
	gClick.at = GetTicks();
	Invalidate();
}

static int ChangePage(int delta)
{
	if(gGalleryReady)
	{
		for(int page = gGalleryPage - 1 + delta; page >= 0 && page < gGalleryPages; page += delta)
			/* The VM disables its current page number. The continuous
			 * gallery can scroll away from that page without changing it. */
			if(SelectGalleryPage(page))
				return 1;
		return 0;
	}
	int page = gExtras->mobilePage - 1 + delta;
	if(page < 0 || page >= (int)gExtras->groups[GALLERY_PAGE].count ||
		!gExtras->buttons[page].hasBitmap || !gExtras->buttons[page].button->enabled ||
		!PortraitPanel_Decide(gExtras, page))
		return 0;
	if(getenv("BGI_READING_TRACE"))
		fprintf(stderr, "mobile: gallery page %d to %d\n", gExtras->mobilePage, page + 1);
	gExtras->mobilePage = 0;
	return 1;
}

int ExtrasPanel_Wheel(uint32_t serial, int delta)
{
	if(!delta || !gExtras)
		return 0;
	/* A wheel event during the panel's entrance belongs to this menu even
	 * before its first composed frame publishes the new input identity. */
	if(serial && !PortraitPanel_IsExtras(serial))
		return 0;
	if(serial != gIdentity || !gSheet.pixels || !PortraitPanel_Active(gExtras) || gGalleryPending >= 0 || gClick.hit >= 0)
		return 1;
	gExtrasMomentum.active = 0;
	if(gMusic || gGalleryReady)
	{
		if(SetScroll(gScroll - (delta > 0 ? gRowHeight : -gRowHeight)))
			gScrollbar.wheelUntil = GetTicks() + 240;
	}
	else
		ChangePage(delta > 0 ? -1 : 1);
	return 1;
}

void ExtrasPanel_ClearPadFocus(void)
{
	if(gPadFocus < 0 && gGalleryFocus < 0)
		return;
	gPadFocus = gGalleryFocus = -1;
	if(PortraitPanel_Active(gExtras))
		Invalidate();
}

static void FocusItem(int item)
{
	gHover = -1;
	gPadFocus = item;
	if(gMusic && item >= 0 && item < (int)gExtras->groups[TRACK].count)
	{
		int top = TrackArea(item).y - gContent.y;
		int scroll = top < gScroll ? top : BGI_MAX(gScroll, top + gRowHeight - gContent.height);
		if(SetScroll(scroll))
			gScrollbar.wheelUntil = GetTicks() + 240;
	}
	Invalidate();
}

static int GalleryPad(MobilePadAction_t action)
{
	const int back = gExtras->total - 1;
	if(gGalleryPending >= 0 || !gGalleryCols)
		return 1;
	if(action == PAD_BACK)
	{
		MobileViewport_t cell = gCells[back];
		if(Enabled(back))
			ClickExtraHit(back, cell.x + cell.width / 2, cell.y + cell.height / 2);
		return 1;
	}
	int pageMove = action == PAD_PREVIOUS_PAGE || action == PAD_NEXT_PAGE;
	if(pageMove)
	{
		if(!ChangePage(action == PAD_PREVIOUS_PAGE ? -1 : 1))
			return 1;
		gPadFocus = gGalleryFocus = -1;
		action = PAD_MOVE_DOWN;
	}
	if(action != PAD_CONFIRM && (action < PAD_MOVE_UP || action > PAD_MOVE_RIGHT))
		return 0;
	MobileViewport_t cells[GALLERY_ITEMS] = {{0}};
	int id = gGalleryFocus;
	for(int i = 0; i < gGalleryPages * GALLERY_SLOTS; ++i)
		if(GallerySlotEnabled(i))
			cells[i] = GalleryCell(i);
	int confirmed = action == PAD_CONFIRM && id >= 0 && cells[id].width > 0;
	if(id < 0 || !cells[id].width)
	{
		int first = pageMove ? (gGalleryPage - 1) * GALLERY_SLOTS : 0;
		int last = pageMove ? first + GALLERY_SLOTS : gGalleryPages * GALLERY_SLOTS;
		int viewTop = gContent.y + gScroll;
		id = -1;
		for(int i = first; i < last && id < 0; ++i)
			if(cells[i].width && cells[i].y + cells[i].height > viewTop &&
				cells[i].y < viewTop + gContent.height)
				id = i;
	}
	else if(action != PAD_CONFIRM)
		id = MobilePad_NextRect(cells, GALLERY_ITEMS, id, action);
	if(id < 0)
		return 1;
	gHover = -1;
	gGalleryFocus = id;
	ShowGallerySlot(id);
	if(confirmed)
	{
		MobileViewport_t cell = GalleryCell(id);
		ClickExtraHit(GALLERY_FIRST_ITEM + id, cell.x + cell.width / 2, cell.y - gScroll + cell.height / 2);
	}
	Invalidate();
	return 1;
}

int ExtrasPanel_Pad(MobilePadAction_t action, uint32_t scope)
{
	gExtrasMomentum.active = 0;
	if(scope != gIdentity || !gSheet.pixels || !PortraitPanel_Active(gExtras))
		return 0;
	if(gClick.hit >= 0)
		return 1;
	if(gScrollMax > 0 && (action == PAD_MOVE_UP || action == PAD_MOVE_DOWN))
		gScrollbar.wheelUntil = GetTicks() + 240;
	if(gGalleryReady)
		return GalleryPad(action);
	int back = gExtras->total - 1;
	int trackCount = gMusic ? gExtras->groups[TRACK].count : 0;
	if(action == PAD_PREVIOUS_PAGE || action == PAD_NEXT_PAGE)
	{
		int direction = action == PAD_PREVIOUS_PAGE ? -1 : 1;
		if(!gMusic)
			ChangePage(direction);
		else if(SetScroll(gScroll + direction * (gContent.height - gRowHeight)))
		{
			int rows = (trackCount + gMusicColumns - 1) / gMusicColumns;
			int column = gPadFocus >= 0 && gPadFocus < trackCount ? gPadFocus / rows : 0;
			int firstVisibleRow = (gScroll + gRowHeight - 1) / gRowHeight;
			int first = column * rows + firstVisibleRow;
			int last = BGI_MIN(trackCount, (column + 1) * rows);
			while(first < last && !Enabled(first))
				++first;
			FocusItem(first < last ? first : -1);
			gScrollbar.wheelUntil = GetTicks() + 240;
		}
		return 1;
	}
	if(action == PAD_BACK)
	{
		MobileViewport_t cell = gCells[back];
		if(Enabled(back))
			ClickExtraHit(back, cell.x + cell.width / 2, cell.y + cell.height / 2);
		return 1;
	}
	if(action != PAD_CONFIRM && (action < PAD_MOVE_UP || action > PAD_MOVE_RIGHT))
		return 0;
	MobileViewport_t cells[MAX_ITEMS] = {{0}};
	int selectable = gMusic ? trackCount : back;
	for(int i = 0; i < selectable; ++i)
		if(Enabled(i))
			cells[i] = i < trackCount ? TrackArea(i) : gCells[i];
	int item = gPadFocus;
	int confirmed = action == PAD_CONFIRM && item >= 0 && cells[item].width > 0;
	if(item < 0 || !cells[item].width)
	{
		/* Focus the first available content item. Back has its own shortcut. */
		int first = gMusic ? 0 : gExtras->groups[GALLERY_PAGE].count;
		item = -1;
		for(int i = first; i < selectable && item < 0; ++i)
			if(cells[i].width && (!gMusic || cells[i].y + gRowHeight > gContent.y + gScroll))
				item = i;
	}
	else if(action != PAD_CONFIRM)
		item = MobilePad_NextRect(cells, selectable, item, action);
	if(item < 0)
		return 1;
	FocusItem(item);
	if(confirmed)
	{
		MobileViewport_t cell = gCells[item];
		if(gMusic && item < trackCount)
		{
			cell = TrackArea(item);
			cell.y -= gScroll;
		}
		ClickExtraHit(item, cell.x + cell.width / 2, cell.y + cell.height / 2);
	}
	return 1;
}

int ExtrasPanel_Pointer(uint32_t serial, int phase, int x, int y)
{
	if(serial != gIdentity || !gSheet.pixels || !PortraitPanel_Active(gExtras))
		return 0;
	if(phase == CONFIG_POINTER_DOWN || phase == CONFIG_POINTER_CLICK)
	{
		int stopping = gExtrasMomentumScope == serial && MobileScroll_Stop(&gExtrasMomentum);
		MobileScroll_Begin(&gExtrasMomentum, GetTicks());
		if(stopping)
		{
			PressReset();
			Invalidate();
			return 1;
		}
	}
	else if(phase == CONFIG_POINTER_CANCEL && gExtrasMomentumScope == serial)
		MobileScroll_Stop(&gExtrasMomentum);
	if(gGalleryPending >= 0 || gClick.hit >= 0)
		return 1;
	int px = (int)((int64_t)x * gSheet.w / 65536);
	int py = (int)((int64_t)y * gSheet.h / 65536);
	int hit = (unsigned)x < 65536 && (unsigned)y < 65536 ? Hit(px, py) : -1;
	if(phase == CONFIG_POINTER_HOVER)
	{
		if(gHover != hit)
		{
			gHover = hit;
			Invalidate();
		}
	}
	else if(phase == CONFIG_POINTER_DOWN)
	{
		ExtrasPanel_ClearPadFocus();
		PressReset();
		gPointer.mode = POINTER_PRESS;
		gPointer.x = px;
		gPointer.y = gPointer.lastY = py;
		gPointer.hit = hit;
		gPointer.over = hit >= 0;
		gPointer.downAt = GetTicks();
		if((gMusic || gGalleryReady) && gScrollMax > 0 && py >= gTrack.y && py < gTrack.y + gTrack.height &&
			px >= gTrack.x - 17 && px <= gTrack.x + 15)
			gPointer.mode = POINTER_THUMB;

		Invalidate();
	}
	else if(phase == CONFIG_POINTER_MOVE && gPointer.mode != POINTER_NONE)
	{
		int dx = px - gPointer.x, dy = py - gPointer.y;
		if(gPointer.mode == POINTER_PRESS && (abs(dx) > 12 || abs(dy) > 12))
		{
			if((gMusic || gGalleryReady) && abs(dy) >= abs(dx) && Contains(gContent, gPointer.x, gPointer.y))
				gPointer.mode = POINTER_SCROLL;
			else
				gPointer.mode = POINTER_SWIPE;
			gHover = -1;
			Invalidate();
		}
		if(gPointer.mode == POINTER_SCROLL || gPointer.mode == POINTER_THUMB)
		{
			int delta = gPointer.lastY - py;
			if(gPointer.mode == POINTER_THUMB)
				delta = -delta * (gContent.height + gScrollMax) / gTrack.height;
			MobileScroll_Drag(&gExtrasMomentum, delta, GetTicks());
			SetScroll(gScroll + delta);
		}
		else if(gPointer.mode == POINTER_PRESS && gPointer.hit >= 0 && gPointer.over != (hit == gPointer.hit))
		{
			gPointer.over = hit == gPointer.hit;
			gPointer.downAt = GetTicks();
			gHover = -1;
			Invalidate();
		}
		gPointer.lastY = py;
	}
	else if(phase == CONFIG_POINTER_UP || phase == CONFIG_POINTER_CANCEL || phase == CONFIG_POINTER_CLICK)
	{
		if(phase == CONFIG_POINTER_UP && (gPointer.mode == POINTER_SCROLL || gPointer.mode == POINTER_THUMB))
		{
			MobileScroll_Release(&gExtrasMomentum, GetTicks(), gContent.height);
			gExtrasMomentumScope = serial;
		}
		if(phase == CONFIG_POINTER_CLICK ||
			(phase == CONFIG_POINTER_UP && gPointer.mode == POINTER_PRESS && hit == gPointer.hit &&
				abs(px - gPointer.x) <= 12 && abs(py - gPointer.y) <= 12))
			ClickExtraHit(hit, px, py);
		else if(phase == CONFIG_POINTER_UP && !gMusic && gPointer.mode == POINTER_SWIPE)
		{
			int dx = px - gPointer.x, dy = py - gPointer.y;
			if(abs(dx) >= gSheet.w / 16 && abs(dx) > 2 * abs(dy))
				ChangePage(dx < 0 ? 1 : -1);
			else if(!gGalleryReady && abs(dy) >= gSheet.w / 16 && abs(dy) > 2 * abs(dx))
				ChangePage(dy < 0 ? 1 : -1);
		}
		PressReset();
		Invalidate();
	}
	return 1;
}

void ExtrasPanel_Update(uint32_t now)
{
	if(gExtrasMomentum.active)
	{
		int edge = MobileScroll_EdgeOffset(&gExtrasMomentum);
		if(!PortraitPanel_Active(gExtras) || gExtrasMomentumScope != gIdentity || gGalleryPending >= 0)
			gExtrasMomentum.active = 0;
		int carried = MobileScroll_Step(&gExtrasMomentum, now);
		if(carried && SetScroll(gScroll + carried))
			gScrollbar.wheelUntil = now + 240;
		else if(carried)
			MobileScroll_HitEdge(&gExtrasMomentum, now, gContent.height, carried,
				gScrollMax > 0 && Reading_MenuAnimationsEnabled());
		if(edge != MobileScroll_EdgeOffset(&gExtrasMomentum))
			Invalidate();
	}
	if(gGalleryPending >= 0)
	{
		int id = gGalleryPending;
		if(PortraitPanel_Active(gExtras) && gGalleryGeneration != gGalleryFromGeneration &&
			gExtras->mobilePage == id / GALLERY_SLOTS + 1 && gSheet.pixels && !gDirty)
		{
			gGalleryPending = -1;
			Bmp_Free(&gGalleryOutgoing);
			if(gGalleryReady && gGallery[id].unlocked && !strcmp(gGalleryChosenAsset, gGallery[id].asset))
			{
				MobileViewport_t cell = GalleryCell(id);
				ActivateGallerySlot(id, cell.x + cell.width / 2, cell.y - gScroll + cell.height / 2);
			}
		}
		else if(now - gGallerySwitchAt > 5000)
		{
			gGalleryPending = -1;
			Bmp_Free(&gGalleryOutgoing);
			Invalidate();
		}
	}
	if(!PortraitPanel_Active(gExtras))
		return;
	if(gClick.hit >= 0 && now - gClick.at >= PANEL_TOUCH_CLICK_MS)
	{
		int hit = gClick.hit;
		gClick.hit = -1;
		ActivateExtraHit(hit, gClick.x, gClick.y);
		Invalidate();
	}
	if(gGalleryDeferred && (int32_t)(now - gGalleryRefresh) >= 0)
	{
		gGalleryRefresh = now + 18;
		Invalidate();
	}
	if(gPointer.mode == POINTER_PRESS && gPointer.over && gPointer.hit != gHover &&
		now - gPointer.downAt >= PANEL_TOUCH_HOVER_MS)
	{
		gHover = gPointer.hit;
		TouchFeedback_Haptic(TOUCH_HAPTIC_HOLD);
		Invalidate();
	}
	if((!gMusic && !gGalleryReady) || (int32_t)(now - gScrollbar.nextFrame) < 0)
		return;
	int active = gPointer.mode == POINTER_SCROLL || gPointer.mode == POINTER_THUMB ||
		(int32_t)(gScrollbar.wheelUntil - now) > 0;
	if(active != gScrollbar.active)
	{
		gScrollbar.active = active;
		gScrollbar.from = gScrollbar.opacity;
		gScrollbar.changedAt = now;
	}
	uint32_t elapsed = now - gScrollbar.changedAt;
	int duration = active ? RISE_MS : DIM_MS;
	int goal = active ? BRIGHT : REST;
	int opacity = gScrollbar.from + (goal - gScrollbar.from) * (int)BGI_MIN(elapsed, (uint32_t)duration) / duration;
	if(!active && elapsed >= IDLE_MS)
	{
		int idle = gGalleryReady ? FAINT : 0;
		opacity = REST - (REST - idle) * (int)BGI_MIN(elapsed - IDLE_MS, (uint32_t)HIDE_MS) / HIDE_MS;
	}
	if(opacity != gScrollbar.opacity)
	{
		gScrollbar.opacity = opacity;
		Invalidate();
	}
	gScrollbar.nextFrame = now + 16;
}
