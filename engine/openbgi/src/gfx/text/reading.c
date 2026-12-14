/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/engine.h"
#include "bgi/gfx/chapter.h"
#include "bgi/display.h"
#include "bgi/file.h"
#include "bgi/gfx/bmpmgr.h"
#include "bgi/gfx/bmpops.h"
#include "bgi/gfx/portrait_panel.h"
#include "bgi/gfx/save_transfer_page.h"
#include "bgi/gfx/gfxmgr.h"
#include "bgi/gfx/hud_layout.h"
#include "bgi/gfx/objects.h"
#include "bgi/gfx.h"
#include "bgi/gfx/reading.h"
#include "bgi/gfx/touch_feedback.h"
#include "bgi/gfx/full_reader.h"
#include "bgi/gfx/backlog_panel.h"
#include "bgi/gfx/reading_ink.h"
#include "bgi/gfx/scene_edges.h"
#include "bgi/gfx/text.h"
#include "bgi/gfx/window.h"
#include "bgi/input.h"
#include "bgi/panel.h"
#include "bgi/sys.h"
#if defined(__APPLE__)
#include "bgi/apple_host.h"
#endif
#include <limits.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static ScreenBmp_t gArtwork, gVisualFrame;
static Bmp_t gSeamlessArtwork;
static Bmp_t gDialogue;
static Bmp_t gDialogueBody, gDialogueInk, gDialogueInkScaled, gDialogueAdvance;
static Bmp_t gSpeakerInk;
static Bmp_t gFeatheredScene;
static Rect_t gSpeakerInkBounds;
static Bmp_t gToolbar, gToolbarScaled, gLandscapeBody, gLandscapeDock, gHudDock;
static int gSamplingHud;
enum { DOCK_REST, DOCK_HOVER, DOCK_ACTIVATE, DOCK_STATES };
static Bmp_t gDockArtwork[DOCK_STATES];
static int gDockArtEdition = -1, gDockArtReady;
static unsigned gDockAvailable;
static atomic_uchar gMorePressed;
static atomic_int gDockTouchStart, gDockTouchSlot, gDockTapSlot, gDockFeedbackOnlySlot;
static atomic_uint gDockTapUntil;
static int gDockHoldSlot = -1, gDockHoverSlot = -1, gDockPaintedTap = -1, gMenuDockState;
static uint32_t gDockHoldAt;
static ButtonPanel_t* DialogueToolbarPanel(DispObj_t* row);
static ButtonPanel_t* gPadDockPanel;
static int gPadDockItem = -1, gPadDockLast = -1, gPadDockButton = -1, gPadOpenedDrawer;
static int gPadDockReturn = -1, gPadDockMenuSeen, gPadDockMenuScope;
static uint32_t gPadDockMenuStart;
static int SpeakerPatch(const Window_t* window, Bmp_t* clean, int* left, int* top);
static uint32_t gDialogueSerial;
static ReadingPrefs_t gReadingPrefs;
static ReadingSpeaker_t gReaderSpeaker;
static atomic_uchar gBackdropPreference;
static atomic_uchar gOrientationPreference;
static atomic_uchar gTouchFeatherOff;
static atomic_uchar gLowPower;
static atomic_uchar gTapAnywhereOff;
static atomic_uchar gAllowOtherAudio, gAudioPrefsReady, gConfirmationsOff, gDockStyle, gLeftHandControls;
static atomic_uchar gNextSwipe, gBacklogSwipe;
enum { TITLE_FADE_MS = 95, TITLE_MENU_FADE_MS = 150, TITLE_GAMEPLAY_FADE_MS = 250,
	TITLE_FADE_TIMEOUT_MS = 2800, TITLE_MENU_WAIT_MS = 10000, TITLE_LEAVING = 1 };
static MobileViewport_t gTitleOutput, gTitleSafe;
static Bmp_t gTitleTransitionSource, gTitleTransitionFrame, gTitleTransitionTarget;
static uint32_t gTitleFrom, gTitleTo, gTitleScreen, gTitleFadeSerial;
static uint32_t gTitleFadeStart, gTitleFadeInStart, gTitleFadeNext;
static int gTitleFadeIn, gTitleFadeBlack, gTitleCrossfade, gTitleReturningFromGameplay;
static int gSaveTransferTransition;
static int gTitleWindowSlot, gStoryPresentation;
static MobileViewport_t gStoryCameraSource;
enum { CHOICE_DOCK_HANDOFF_MS = 400 };
static uint32_t gChoiceHandoffUntil;
static int gChoiceHandoff, gChoiceBridgeDrawn;

void Reading_RouteChoiceCommitted(void)
{
	gChoiceHandoff = 1;
	gChoiceBridgeDrawn = 0;
	gChoiceHandoffUntil = GetTicks() + CHOICE_DOCK_HANDOFF_MS;
}

static void EndTitleTransition(void)
{
	gTitleTo = gTitleCrossfade = gTitleReturningFromGameplay = gSaveTransferTransition = 0;
	Bmp_Free(&gTitleTransitionSource);
	Bmp_Free(&gTitleTransitionFrame);
	Bmp_Free(&gTitleTransitionTarget);
}
#if defined(__ANDROID__) || defined(__APPLE__)
/* The game-drive prefix routes this file to the mobile save profile. */
static const char kReadingPrefsPath[] = "C:\\UserData\\mobile-reading-v1.dat";
#endif

ReadingPrefs_t Reading_DefaultPrefs(void)
{
	return (ReadingPrefs_t){.textSize = READING_TEXT_ORIGINAL, .lineSpacing = 1,
		.backdrop = READING_BACKDROP_PLAIN, .fullPageTint = READING_TINT_DEFAULT};
}

static void ApplyReadingPrefs(ReadingPrefs_t prefs)
{
	int mixChanged = !Reading_AudioPreferenceReady() || prefs.allowOtherAudio != gReadingPrefs.allowOtherAudio;
	int sceneChanged = prefs.backdrop != gReadingPrefs.backdrop || prefs.sceneDim != gReadingPrefs.sceneDim ||
		prefs.characterSpritesOff != gReadingPrefs.characterSpritesOff;
	gReadingPrefs = prefs;
	if(sceneChanged)
		Present_RequestFull();
	atomic_store(&gBackdropPreference, prefs.backdrop);
	atomic_store(&gOrientationPreference, prefs.orientation);
	atomic_store(&gTouchFeatherOff, prefs.touchFeatherOff);
	atomic_store(&gLowPower, prefs.lowPower);
	atomic_store(&gTapAnywhereOff, prefs.tapAnywhereOff);
	atomic_store(&gAllowOtherAudio, prefs.allowOtherAudio);
	atomic_store(&gConfirmationsOff, prefs.confirmationsOff);
	if(Reading_DockStyle() != prefs.dockStyle || Reading_LeftHandControls() != prefs.leftHandControls)
	{
		Reading_ClearPadDock();
		HudLayout_CloseDrawer();
	}
	atomic_store(&gDockStyle, prefs.dockStyle);
	atomic_store(&gLeftHandControls, prefs.leftHandControls);
	atomic_store(&gNextSwipe, prefs.nextSwipe);
	atomic_store(&gBacklogSwipe, prefs.backlogSwipe);
	atomic_store(&gAudioPrefsReady, 1);
#if defined(__APPLE__)
	if(mixChanged)
		AppleHost_ApplyAudioMix(prefs.allowOtherAudio);
#else
	(void)mixChanged;
#endif
}

void Reading_LoadPrefs(void)
{
	HudLayout_Load();
	atomic_store(&gAudioPrefsReady, 0);
	ReadingPrefs_t prefs = Reading_DefaultPrefs();
#if defined(__ANDROID__) || defined(__APPLE__)
	if(gMobileReading || gMobileJapanese)
	{
		ReadingPrefs_t stored = Reading_DefaultPrefs();
		OsFile_t* file = OS_FileOpenRead(kReadingPrefsPath);
		size_t bytes = file ? OS_FileSize(file) : 0;
		int valid = bytes >= 3 && bytes <= sizeof stored && OS_FileRead(file, &stored, bytes) == bytes;
		if(valid && bytes == offsetof(ReadingPrefs_t, sceneDim) && stored.fullPageTint <= 2)
			stored.fullPageTint *= READING_TINT_DEFAULT;
		if(valid && stored.textSize <= 3 && stored.lineSpacing <= 2 && stored.backdrop <= READING_BACKDROP_PLAIN &&
			stored.orientation <= READING_ORIENTATION_PORTRAIT && stored.touchFeatherOff <= 1 &&
			stored.tapAnywhereOff <= 1 && stored.allowOtherAudio <= 1 && stored.confirmationsOff <= 1 &&
			stored.dockStyle <= READING_DOCK_IMMERSIVE && stored.holdAction <= READING_HOLD_SAVE &&
			stored.nextSwipe <= 2 && stored.backlogSwipe <= 2 && stored.resumeOnLaunch <= 1 &&
			stored.leftHandControls <= 1 && stored.readerMode <= 1 && stored.fullPageTint < READING_VISUAL_STEPS &&
			stored.sceneDim < READING_VISUAL_STEPS && stored.characterSpritesOff <= 1)
		{
			if(stored.backdrop != READING_BACKDROP_PLAIN)
				stored.backdrop = READING_BACKDROP_SOFT;
			if(stored.saveProgress > SAVE_PROGRESS_CHAPTER_COMPLETION)
				stored.saveProgress = SAVE_PROGRESS_OFF;
			stored.storyHapticsOff = stored.storyHapticsOff == 1;
			stored.controllerVibrationOff = stored.controllerVibrationOff == 1;
			stored.controlHapticsOff = stored.controlHapticsOff == 1;
			stored.lowPower = stored.lowPower == 1;
			stored.menuAnimationsOff = stored.menuAnimationsOff == 1;
			/* Keep the old Original and map Larger/Largest to Large. */
			stored.textSize = stored.textSize == 3 ? READING_TEXT_SMALL :
				stored.textSize == 0 ? READING_TEXT_ORIGINAL : READING_TEXT_LARGE;
			if(stored.nextSwipe == stored.backlogSwipe)
				stored.backlogSwipe = 0;
			prefs = stored;
		}
		OS_FileClose(file);
	}
#endif
	ApplyReadingPrefs(prefs);
}

ReadingPrefs_t Reading_GetPrefs(void)
{
	return gReadingPrefs;
}

int Reading_Orientation(void)
{
	return atomic_load(&gOrientationPreference);
}

int Reading_TouchFeatherEnabled(void)
{
	return !atomic_load(&gTouchFeatherOff) && !Reading_LowPowerEnabled();
}

int Reading_TapAnywhereEnabled(void)
{
	return !atomic_load(&gTapAnywhereOff);
}

int Reading_AllowsOtherAudio(void) { return atomic_load(&gAllowOtherAudio); }
int Reading_AudioPreferenceReady(void) { return atomic_load(&gAudioPrefsReady); }
int Reading_ConfirmationsEnabled(void) { return !atomic_load(&gConfirmationsOff); }
int Reading_DockStyle(void) { return atomic_load(&gDockStyle); }
int Reading_LowPowerEnabled(void) { return atomic_load(&gLowPower); }
int Reading_MenuAnimationsEnabled(void) { return !gReadingPrefs.menuAnimationsOff && !Reading_LowPowerEnabled(); }
int Reading_LeftHandControls(void) { return atomic_load(&gLeftHandControls); }
int Reading_SwipeAction(int direction)
{
	if(direction < 1 || direction > 2)
		return 0;
	if(direction == atomic_load(&gNextSwipe))
		return READING_NEXT;
	return direction == atomic_load(&gBacklogSwipe) ? READING_BACKLOG : 0;
}

int Reading_SavePrefs(ReadingPrefs_t prefs)
{
#if defined(__ANDROID__) || defined(__APPLE__)
	ReadingPrefs_t stored = prefs;
	static const unsigned char storedSize[] = {3, 0, 2};
	stored.textSize = storedSize[prefs.textSize];
	if(!OS_FileWriteAtomic(kReadingPrefsPath, &stored, sizeof stored))
	{
		fprintf(stderr, "mobile: could not save reading preferences\n");
		return 0;
	}
#endif
	ApplyReadingPrefs(prefs);
	return 1;
}

void Reading_Reset(void)
{
	Reading_ClearPadDock();
	gPadDockLast = -1;
	gPadDockMenuScope = 0;
	FullReader_Reset();
	gReaderSpeaker.name[0] = 0;
	ActionMenu_Reset();
	HudLayout_Reset();
	SettingsPanel_ResetReturn();
	SettingsPanel_ResetArt();
	SavePanel_ResetPresentation();
	ExtrasPanel_ResetScroll();
	EndTitleTransition();
	gTitleScreen = 0;
	gStoryPresentation = gChoiceHandoff = 0;
	gStoryCameraSource = (MobileViewport_t){0};
	Bmp_Free(&gDialogue);
	Bmp_Free(&gDialogueBody);
	Bmp_Free(&gDialogueInk);
	Bmp_Free(&gDialogueInkScaled);
	Bmp_Free(&gDialogueAdvance);
	Bmp_Free(&gSpeakerInk);
	Bmp_Free(&gToolbar);
	Bmp_Free(&gToolbarScaled);
	Bmp_Free(&gLandscapeBody);
	Bmp_Free(&gLandscapeDock);
	Bmp_Free(&gHudDock);
	for(int state = 0; state < DOCK_STATES; ++state)
		Bmp_Free(&gDockArtwork[state]);
	gDockArtEdition = -1;
	gDockArtReady = 0;
	gDockAvailable = 0;
	atomic_store(&gMorePressed, 0);
	Reading_DockTouch(CONFIG_POINTER_CANCEL, -1);
	gDockHoldSlot = gDockHoverSlot = gDockPaintedTap = -1;
	gMenuDockState = DOCK_REST;
	atomic_store(&gDockTapSlot, 0);
	atomic_store(&gDockFeedbackOnlySlot, 0);
	atomic_store(&gDockTapUntil, 0);
	Bmp_Free(&gArtwork.bmp);
	Bmp_Free(&gVisualFrame.bmp);
	Bmp_Free(&gSeamlessArtwork);
	Bmp_Free(&gFeatheredScene);
}

enum {
	STEAM_TOOLBAR_X = 217, STEAM_TOOLBAR_Y = 896,
	STEAM_BUTTON_X = 17, STEAM_BUTTON_Y = 11, STEAM_ROW_HEIGHT = 64, STEAM_BUTTON_STEP = 166,
	STEAM_PORTRAIT_TOOLBAR_X = STEAM_TOOLBAR_X - STEAM_BUTTON_STEP,
	MORE_X = STEAM_PORTRAIT_TOOLBAR_X + STEAM_BUTTON_X + 6 * STEAM_BUTTON_STEP,
	MORE_Y = STEAM_TOOLBAR_Y + STEAM_BUTTON_Y, MORE_WIDTH = 159, MORE_HEIGHT = 42,
	FVHD_DOCK_X = 286, FVHD_DOCK_Y = 902, FVHD_DOCK_WIDTH = 939, FVHD_DOCK_HEIGHT = 40,
	FVHD_DOCK_STEP = 118, FVHD_DOCK_BUTTONS = 8, FVHD_DOCK_CONFIG = 6,
	DOCK_MENU_X = 0x7f82, DOCK_MENU_Y = 0x7f83
};

/* Both message controllers attach the body and the original icon panel to
 * one group. The row may slide within the band independently of the body. */
static int SteamMessage(const Window_t* window)
{
	return window->w == 1204 || window->w == 1248;
}

static DispObj_t* DialogueRow(const DispObj_t* body)
{
	if(!body || body->vt != &Window_Vtbl || !body->owner || body->owner->vt != &Group_Vtbl)
		return NULL;
	const Window_t* message = (const Window_t*)body;
	int nativePage = FullReader_IsNativePage(message);
	int fvhd = !SteamMessage(message);
	if(!nativePage && !(fvhd ? message->w == 1280 && message->h == 332 : message->w == 1204 && message->h == 283))
		return NULL;
	DispObj_t* row = NULL;
	int matched = 0;
	for(const ChildNode_t* child = body->owner->children; child; child = child->next)
	{
		if(child->obj == body)
			matched = nativePage || (child->dx == (fvhd ? 0 : 38) && child->dy == (fvhd ? 628 : 610));
		else if(child->obj->vt == &Window_Vtbl &&
			(fvhd ? child->dx == (nativePage ? 246 : FVHD_DOCK_X) :
				child->dx == STEAM_TOOLBAR_X || child->dx == STEAM_PORTRAIT_TOOLBAR_X))
		{
			const Window_t* window = (const Window_t*)child->obj;
			if(window->w == (fvhd ? 939 : 1026) && window->h == (fvhd ? 40 : 64))
				row = child->obj;
		}
	}
	return matched ? row : NULL;
}

int Reading_WindowHidden(void)
{
	if((!gMobileReading && !gMobileJapanese) || !gGfx || !gGfx->comp ||
		ActionMenu_NativeGameplay() || HudLayout_Active())
		return 0;
	for(const ObjNode_t* node = gGfx->comp->objects; node; node = node->next)
	{
		DispObj_t* body = node->obj;
		DispObj_t* row = DialogueRow(body);
		/* Hide W. fades the authored message group to 256 and waits for
		 * input. Its body and dock stay registered during that wait. */
		if(row && body->vt->sortKey(body) >= Gfx_GetDrawLimit(gGfx) &&
			(!gWindowsShown || gWindowsLevel >= 256 ||
				(DispObj_EffectiveLevel(body) >= 256 && DispObj_EffectiveLevel(row) >= 256)))
			return 1;
	}
	return 0;
}

int Reading_GestureAllowed(int x, int y)
{
	if(x < 0 || x >= 1280 || y < 0 || y >= 960 || !gGfx || !gGfx->comp || !gWindowsShown ||
		ActionMenu_NativeGameplay() || HudLayout_Active() || SettingsPanel_ReturnActive())
		return 0;
	for(const ObjNode_t* node = gGfx->comp->objects; node; node = node->next)
	{
		DispObj_t* body = node->obj;
		DispObj_t* row = DialogueRow(body);
		if(!row || !body->vt->isVisible(body) || body->vt->sortKey(body) < Gfx_GetDrawLimit(gGfx))
			continue;
		Rect_t dock;
		row->vt->screenRect(row, &dock);
		if((x >= dock.l && x <= dock.r && y >= dock.t && y <= dock.b) ||
			Reading_DockMenuHit(x, y))
			return 0;
		return 1;
	}
	return 0;
}

void Reading_SteamToolbarPosition(const DispObj_t* object, int* x, int* y)
{
	if(*x != STEAM_TOOLBAR_X || *y < STEAM_TOOLBAR_Y || *y > 954 || !SettingsPanel_InPortrait() ||
		(!gMobileReading && !gMobileJapanese) || !object->owner || object->vt != &Window_Vtbl)
		return;
	const Window_t* window = (const Window_t*)object;
	if(window->w != 1026 || window->h != STEAM_ROW_HEIGHT)
		return;
	for(const ChildNode_t* child = object->owner->children; child; child = child->next)
		if(DialogueRow(child->obj) == object)
		{
			*x = STEAM_PORTRAIT_TOOLBAR_X;
			*y = STEAM_TOOLBAR_Y;
			return;
		}
}

int Reading_DockMenuHit(int x, int y)
{
	return x == DOCK_MENU_X && y == DOCK_MENU_Y;
}

int Reading_DockMenuVisible(MobileViewport_t source)
{
	return HudLayout_Source(source) || (source.height > 0 && source.height < 960 &&
		(source.width == 1204 || source.width == 1280));
}

static void MapDockMenu(int steam, int* x, int* y)
{
	int left = steam ? MORE_X : FVHD_DOCK_X + FVHD_DOCK_STEP * FVHD_DOCK_BUTTONS;
	int top = steam ? MORE_Y : FVHD_DOCK_Y;
	int width = steam ? MORE_WIDTH : FVHD_DOCK_WIDTH + FVHD_DOCK_STEP - FVHD_DOCK_BUTTONS * FVHD_DOCK_STEP;
	int height = steam ? MORE_HEIGHT : FVHD_DOCK_HEIGHT;
	if(*x >= left && *x < left + width && *y >= top && *y < top + height)
	{
		*x = DOCK_MENU_X;
		*y = DOCK_MENU_Y;
	}
}

void Reading_DockMenuPressed(int pressed)
{
	atomic_store(&gMorePressed, pressed != 0);
}

int Reading_DockSlotAt(MobileViewport_t source, int x, int y)
{
	if(HudLayout_Source(source))
		return HudLayout_DockSlotAt(source, x - source.x, y - source.y);
	MobileViewport_t authored, displayed;
	if(source.height <= 0 || source.height >= 960 ||
		!Reading_DialogueToolbar(source.width, &authored, &displayed) ||
		!MobileViewport_PicturePoint(displayed, authored.width, authored.height, &x, &y))
		return -1;
	int steam = source.width == 1204;
	int slot = x / (steam ? STEAM_BUTTON_STEP : FVHD_DOCK_STEP);
	return slot <= (steam ? 6 : FVHD_DOCK_BUTTONS) ? slot : -1;
}

void Reading_DockTouch(int phase, int slot)
{
	if(phase == CONFIG_POINTER_DOWN)
		atomic_store(&gDockTouchStart, slot + 1);
	else if(phase != CONFIG_POINTER_MOVE || atomic_load(&gDockTouchStart) != slot + 1)
		atomic_store(&gDockTouchStart, 0);
	atomic_store(&gDockTouchSlot, atomic_load(&gDockTouchStart));
}

int Reading_DockTapFeedback(int slot)
{
	if(slot < 0)
		return 0;
	atomic_store(&gDockTapSlot, slot + 1);
	atomic_store(&gDockTapUntil, GetTicks() + PANEL_TOUCH_CLICK_MS);
	return atomic_load(&gDockFeedbackOnlySlot) == slot + 1;
}

int Reading_DockFeedback(int slot)
{
	if(gDockPaintedTap == slot)
		return DOCK_ACTIVATE;
	return gDockHoverSlot == slot ? DOCK_HOVER : DOCK_REST;
}

void Reading_DockMenuActivate(void)
{
	Reading_DockTapFeedback(gDockArtEdition == 1 ? 6 : FVHD_DOCK_BUTTONS);
	Present_RequestFull();
}

int Reading_DialogueToolbar(int panelWidth, MobileViewport_t* authored, MobileViewport_t* displayed)
{
	if(panelWidth == 1204)
	{
		int width = STEAM_TOOLBAR_X + 1026 - STEAM_PORTRAIT_TOOLBAR_X;
		*authored = (MobileViewport_t){STEAM_PORTRAIT_TOOLBAR_X, STEAM_TOOLBAR_Y, width, STEAM_ROW_HEIGHT};
		*displayed = (MobileViewport_t){authored->x, 881, width, 79};
	}
	else if(panelWidth == 1280)
	{
		*authored = (MobileViewport_t){FVHD_DOCK_X, FVHD_DOCK_Y, FVHD_DOCK_WIDTH + FVHD_DOCK_STEP, FVHD_DOCK_HEIGHT};
		*displayed = (MobileViewport_t){37, 894, 1206, 46};
	}
	else
		return 0;
	return 1;
}

static void MapAuthoredReaderDock(int steam, int* x, int* y)
{
	int left = steam ? STEAM_PORTRAIT_TOOLBAR_X : FVHD_DOCK_X;
	int top = steam ? STEAM_TOOLBAR_Y : FVHD_DOCK_Y;
	int width = steam ? 1026 : FVHD_DOCK_WIDTH, height = steam ? STEAM_ROW_HEIGHT : FVHD_DOCK_HEIGHT;
	if(!gGfx || *x < left || *x >= left + width || *y < top || *y >= top + height)
		return;
	for(const ObjNode_t* node = gGfx->comp->objects; node; node = node->next)
	{
		DispObj_t* body = node->obj;
		if(body->vt != &Window_Vtbl || !FullReader_IsNativePage((Window_t*)body) || !body->vt->isVisible(body))
			continue;
		DispObj_t* row = DialogueRow(body);
		if(row)
		{
			Rect_t bounds;
			row->vt->screenRect(row, &bounds);
			*x += bounds.l - left;
			*y += bounds.t - top;
			return;
		}
	}
}

void Reading_DialoguePoint(MobileViewport_t source, int* x, int* y)
{
	if(HudLayout_Source(source))
	{
		HudLayout_GamePoint(source, x, y);
		int steam = HudLayout_SteamSource(source);
		MapDockMenu(steam, x, y);
		if(HudLayout_PortraitSource(source) && HudLayout_ScriptedSource(source))
			MapAuthoredReaderDock(steam, x, y);
		return;
	}
	MobileViewport_t from, to;
	if(source.height > 0 && source.height < 960 && Reading_DialogueToolbar(source.width, &to, &from) &&
		MobileViewport_PicturePoint(from, to.width, to.height, x, y))
	{
		*x += to.x;
		*y += to.y;
		MapDockMenu(source.width == 1204, x, y);
	}
}

static uint32_t DockPixel(const Bmp_t* bitmap, int x, int y)
{
	return ((const uint32_t*)(bitmap->pixels + y * bitmap->pitch))[x];
}

static void BuildSteamMenuStrip(Bmp_t* strip, const Bmp_t* backing, const Bmp_t* art,
	int join, int width, int plateX)
{
	if(strip->pixels || art->w < MORE_WIDTH || art->h < MORE_HEIGHT ||
		!Bmp_Alloc(strip, width, STEAM_ROW_HEIGHT, PM_ARGB32))
		return;
	/* SAVE supplies the plate for every state. Keep its bevel and
	 * frame pixels, replacing the lettering in the center. */
	for(int y = 0; y < strip->h; ++y)
	{
		uint32_t* to = (uint32_t*)(strip->pixels + y * strip->pitch);
		for(int x = 0; x < width; ++x)
			to[x] = DockPixel(backing, BGI_MAX(join, backing->w - (width - x)), y);
		if(y < STEAM_BUTTON_Y || y >= STEAM_BUTTON_Y + MORE_HEIGHT)
			continue;
		int py = y - STEAM_BUTTON_Y;
		for(int x = 0; x < MORE_WIDTH; ++x)
			to[plateX + x] = DockPixel(art,
				py >= 6 && py < 34 && x >= 32 && x < 129 ? 23 : x, py);
	}
	FontRaster_t* font = FontRaster_New();
	Bmp_t glyph = {0};
	if(FontRaster_Init(font, "Times New Roman", 32, 0, 1, 0, 128) == 0 &&
		Bmp_Alloc(&glyph, font->cellW, font->size, PM_ARGB32))
	{
		const Rect_t label = {plateX, STEAM_BUTTON_Y,
			plateX + MORE_WIDTH - 1, STEAM_BUTTON_Y + MORE_HEIGHT - 1};
		const char* caption = "MENU";
		int advance = 0;
		for(const char* ch = caption; *ch; ++ch)
			advance += OS_FontCharAdvance(font->os, ch, 1);
		PortraitPanel_Label(strip, font, &glyph, caption, &label,
			BGI_MAX(0, (MORE_WIDTH - advance / gAaScale) / 2), 0x00001f1fu);
	}
	Bmp_Free(&glyph);
	FontRaster_Delete(font);
}

static void PaintDialogueWindow(Bmp_t* dst, DispObj_t* object, const Rect_t* band)
{
	Rect_t area;
	Bmp_t destination = *dst;
	if(!object->vt->isVisible(object) || object->vt->sortKey(object) < Gfx_GetDrawLimit(gGfx))
		return;
	object->vt->screenRect(object, &area);
	if(!Rect_Clip(&area, band))
		return;
	Rect_t target = area;
	Rect_Offset(&target, -band->l, -band->t);
	Bmp_Crop(&destination, &target);
	DispObj_ToLocal(object, &area);
	object->vt->draw(object, &destination, &area, 0);
}

static int ResizeDialogueSurface(Bmp_t* bmp, int w, int h)
{
	if(bmp->pixels && bmp->w == w && bmp->h == h)
		return 1;
	Bmp_Free(bmp);
	return Bmp_Alloc(bmp, w, h, PM_ARGB32);
}

/* Keep the origin of the enlarged line when cropping its ink. */
enum { AUTHORED_SPEAKER_SIZE = 38, MOBILE_SPEAKER_SIZE = 76, SPEAKER_INK_ORIGIN = 4, STEAM_SPEAKER_Y = 12, FVHD_SPEAKER_Y = 25, SPEAKER_BODY_INSET = 30, SPEAKER_BODY_GAP = 10 };

void Reading_ClearSpeakerCapture(void)
{
	gReaderSpeaker.name[0] = 0;
	gSpeakerInkBounds = (Rect_t){0, 0, -1, -1};
}

void Reading_CaptureSpeaker(const char* name, int font, int bold, uint32_t colour, const int32_t style[5])
{
	if(!name)
		return;
	snprintf(gReaderSpeaker.name, sizeof gReaderSpeaker.name, "%s", name);
	gReaderSpeaker.font = font;
	gReaderSpeaker.bold = bold;
	const char* face = FontNameByNo(font);
	FullReader_SpeakerFace(face, bold);
	enum { WIDTH = 960, HEIGHT = 112 };
	gSpeakerInkBounds = (Rect_t){0, 0, -1, -1};
	if(!ResizeDialogueSurface(&gSpeakerInk, WIDTH, HEIGHT))
		return;
	Bmp_Clear(&gSpeakerInk, NULL);
	FullReader_PaintName(&gSpeakerInk, name, face, MOBILE_SPEAKER_SIZE, bold, SPEAKER_INK_ORIGIN,
		SPEAKER_INK_ORIGIN, colour, style, &gSpeakerInkBounds);
}

static int RemoveAuthoredSpeaker(Bmp_t* target, const Window_t* window, const Rect_t* authored)
{
	Bmp_t clean;
	int patchLeft, patchTop;
	if(!SpeakerPatch(window, &clean, &patchLeft, &patchTop))
		return 0;
	const Rect_t restore = {
		authored->l - patchLeft, authored->t - patchTop, authored->r - patchLeft, authored->b - patchTop
	};
	Bmp_Crop(&clean, &restore);
	return Bmp_Blit(target, authored->l, authored->t, &clean, 0x80, 0) == 0;
}

int Reading_PortraitSpeakerInk(const Window_t* window, Bmp_t* ink, int* top, ReadingSpeaker_t* speaker)
{
	if(!gSpeakerInk.pixels || gSpeakerInkBounds.r < gSpeakerInkBounds.l)
		return 0;
	*ink = gSpeakerInk;
	*speaker = gReaderSpeaker;
	Bmp_Crop(ink, &gSpeakerInkBounds);
	*top = (window->w == 1204 ? STEAM_SPEAKER_Y : FVHD_SPEAKER_Y) +
		gSpeakerInkBounds.t - SPEAKER_INK_ORIGIN;
	return 1;
}

/* A restored frame can contain the authored name before the script draws
 * it again. Isolate its ink against the same clean patch used for erasure. */
static int SavedSpeakerInk(const Window_t* window, Rect_t bounds, Bmp_t* ink)
{
	Bmp_t patch;
	int left, top;
	if(!SpeakerPatch(window, &patch, &left, &top) ||
		!Bmp_Alloc(ink, bounds.r - bounds.l + 1, bounds.b - bounds.t + 1, PM_ARGB32))
		return 0;
	for(int y = 0; y < ink->h; ++y)
	{
		const uint32_t* bg = (const uint32_t*)(patch.pixels + (bounds.t - top + y) * patch.pitch) + bounds.l - left;
		const uint32_t* frame = (const uint32_t*)(window->frame.pixels + (bounds.t + y) * window->frame.pitch) + bounds.l;
		uint32_t* row = (uint32_t*)(ink->pixels + y * ink->pitch);
		for(int x = 0; x < ink->w; ++x)
		{
			int before = bg[x] >> 24, after = frame[x] >> 24;
			int coverage = (after - before) * 255 / BGI_MAX(1, 255 - before);
			for(int shift = 0; shift < 24; shift += 8)
			{
				int base = bg[x] >> shift & 255u, value = frame[x] >> shift & 255u;
				int extent = value > base ? 255 - base : base;
				coverage = BGI_MAX(coverage, abs(value - base) * 255 / BGI_MAX(1, extent));
			}
			int alpha = BGI_MIN(255, coverage);
			row[x] = (uint32_t)alpha << 24;
			if(alpha)
				for(int shift = 0; shift < 24; shift += 8)
				{
					int base = bg[x] >> shift & 255u, value = frame[x] >> shift & 255u;
					row[x] |= (uint32_t)BGI_MAX(0, BGI_MIN(255, base + (value - base) * 255 / alpha)) << shift;
				}
		}
	}
	return 1;
}

static void StampDialogueSpeaker(Bmp_t* out, const Bmp_t* ink, const ReadingSpeaker_t* speaker,
	int scale, int divisor, int x, int y, int width, int bottom)
{
	MobileViewport_t cell = {x, y, BGI_MIN(width, ink->w * scale / divisor),
		BGI_MIN(bottom - y, ink->h * scale / divisor)};
	if(cell.width <= 0 || cell.height <= 0)
		return;
	MobileViewport_t fit = MobileViewport_Fit(ink->w, ink->h, cell);
	if(speaker && speaker->name[0])
	{
		/* Use the same fitted height at the final scale, then rasterize
		 * the glyphs once there instead of resizing the captured bitmap. */
		int size = MOBILE_SPEAKER_SIZE * fit.height / ink->h;
		Rect_t clip = {x, y, x + width - 1, bottom - 1}, bounds;
		Rect_FromBmp(&bounds, out);
		if(size >= 4 && Rect_Clip(&clip, &bounds) && clip.l == x && clip.t == y)
		{
			static const int32_t outline[] = {2, 1, 1, 0x00ffffff, 256};
			Bmp_t target = *out;
			Bmp_Crop(&target, &clip);
			if(FullReader_PaintName(&target, speaker->name, FontNameByNo(speaker->font), size,
				speaker->bold, 0, 0, 0, outline, &bounds))
				return;
		}
	}
	PortraitPanel_Stamp(out, ink, x, y, fit.width, fit.height);
}

static int PortraitBodyType(const Window_t* window)
{
	static const int typeScale[] = {165, 218, 250};
	return BGI_MIN(200, window->fontSize * typeScale[gReadingPrefs.textSize] / 100);
}

static int DialogueBodyTop(const Window_t* window, int portrait)
{
	int headerTop = window->w == 1204 ? STEAM_SPEAKER_Y : FVHD_SPEAKER_Y;
	int headerHeight = portrait ? 56 : 48;
	return BGI_MAX(window->textArea.t + SPEAKER_BODY_INSET, headerTop + headerHeight);
}

static MobileViewport_t DialogueTextBounds(MobileViewport_t box, MobileViewport_t dock, int viewportHeight,
	int nativeWidth, int nativeLeft, int nativeTop, int portrait)
{
	int bottom = BGI_MIN(viewportHeight, box.y + box.height - (portrait ? 50 : 22) * box.width / nativeWidth);
	if(dock.width > 0 && dock.height > 0 && dock.x < box.x + box.width && dock.x + dock.width > box.x &&
		dock.y + dock.height > box.y)
		bottom = BGI_MIN(bottom, dock.y - BGI_MAX(4, box.width / 80));
	int inset = box.width * BGI_MIN(92, BGI_MAX(64, nativeLeft)) / nativeWidth;
	int top = box.y + nativeTop * box.width / nativeWidth;
	return (MobileViewport_t){box.x + inset, top, box.width - 2 * inset, bottom - top};
}

static int CustomDialogueType(int fontSize, int nativeWidth, int width, int portrait, int textSize)
{
	static const int portraitScale[] = {165, 218, 250};
	static const int landscapeScale[] = {115, 145, 170};
	int type = fontSize * (portrait ? portraitScale[textSize] : landscapeScale[textSize]) / 100;
	return BGI_MIN(200, type) * width / nativeWidth;
}

void Reading_PaintHudSampleDialogue(Bmp_t* out, MobileViewport_t box, MobileViewport_t dock,
	int steam, int portrait, ReadingPrefs_t prefs)
{
	int width = steam ? 1204 : 1280;
	int speakerY = steam ? STEAM_SPEAKER_Y : FVHD_SPEAKER_Y;
	int headerHeight = portrait ? 56 : 48;
	MobileViewport_t text = DialogueTextBounds(box, dock, out->h, width, steam ? 64 : 100,
		speakerY + headerHeight, portrait);
	int type = CustomDialogueType(28, width, box.width, portrait, prefs.textSize);
	int spacing = prefs.lineSpacing == 0 ? 0 : prefs.lineSpacing == 2 ? 20 : 0;
	int speakerType = (headerHeight - SPEAKER_BODY_GAP) * box.width / width;
	FullReader_PaintSampleDialogue(out, text, type, box.y + speakerY * box.width / width,
		speakerType, type + Font_Percent(type, spacing));
}

void Reading_DrawCustomDialogue(const Window_t* window, Bmp_t* out, MobileViewport_t box,
	MobileViewport_t dock, int steam, int portrait, int preview)
{
	int level = 256 - (256 - DispObj_EffectiveLevel((DispObj_t*)&window->obj)) * (256 - gWindowsLevel) / 256;
	if(level >= 256 || box.width <= 0 || box.height <= 0)
		return;
	Bmp_t faded = {0};
	Bmp_t* target = out;
	MobileViewport_t destination = box;
	MobileViewport_t text = DialogueTextBounds(box, dock, out->h, window->w, window->textArea.l,
		DialogueBodyTop(window, portrait), portrait);
	if(level)
	{
		if(!Bmp_Alloc(&faded, box.width, box.height, PM_ARGB32))
			return;
		Bmp_Clear(&faded, NULL);
		target = &faded;
		text.x -= box.x;
		text.y -= box.y;
		box.x = box.y = 0;
	}
	Rect_t speaker;
	int authoredSpeaker = Reading_SpeakerName(window, &speaker);
	Bmp_t ink, restored = {0};
	int nativeY, scale = portrait ? box.width : box.width * 2 / 3;
	ReadingSpeaker_t name;
	int hasCaptured = FullReader_DialogueSpeakerInk(window, &ink, &nativeY, &name) ||
		(authoredSpeaker && !FullReader_HasDialogue(window) && Reading_PortraitSpeakerInk(window, &ink, &nativeY, &name));
	if(!hasCaptured && authoredSpeaker && FullReader_DialogueSpeaker(window, authoredSpeaker) &&
		SavedSpeakerInk(window, speaker, &restored))
	{
		ink = restored;
		nativeY = speaker.t;
		scale = scale * MOBILE_SPEAKER_SIZE / AUTHORED_SPEAKER_SIZE;
	}
	if(hasCaptured || restored.pixels)
		StampDialogueSpeaker(target, &ink, hasCaptured ? &name : NULL, scale, window->w, text.x,
			box.y + nativeY * box.width / window->w, text.width,
			text.y - BGI_MAX(2, SPEAKER_BODY_GAP * box.width / window->w));
	Bmp_Free(&restored);
	int type = CustomDialogueType(window->fontSize, window->w, box.width, portrait, gReadingPrefs.textSize);
	FullReader_DrawDialogue(window, target, text, type, steam, preview);
	if(level)
	{
		Bmp_Blit(out, destination.x, destination.y, &faded, 1, level);
		Bmp_Free(&faded);
	}
}

static int DialogueInkBounds(Window_t* w, Rect_t* area)
{
	Window_UsableArea(w, area);
	int padding = Window_GetFontSize(w);
	area->l = BGI_MAX(0, area->l - padding / 2);
	area->r = BGI_MIN(w->w - 1, area->r + padding);
	area->b = BGI_MIN(w->h - 1, area->b + padding);
	int bottom = area->t - 1;
	if(w->textVisible && w->textLevel < 256)
	{
		for(int y = area->b; y >= area->t && bottom < area->t; --y)
		{
			const uint8_t* row = w->text.pixels + y * w->text.pitch;
			for(int x = area->l; x <= area->r; ++x)
				if(row[x * 4 + 3])
				{
					bottom = y;
					break;
				}
		}
	}
	for(int i = 0; i < WIN_ITEMS; ++i)
	{
		const WinItem_t* item = &w->item[i];
		if(item->advance || !item->enabled || !item->bmp.pixels || item->level >= 256 || item->y < area->t)
			continue;
		area->r = BGI_MIN(w->w - 1, BGI_MAX(area->r, item->x + item->bmp.w - 1));
		bottom = BGI_MAX(bottom, item->y + item->bmp.h - 1);
	}
	area->b = BGI_MIN(w->h - 1, bottom);
	return area->b >= area->t;
}

static void PaintDialogueAdvance(const WinItem_t* item, const Rect_t* area,
	const ReadingInkTail_t* tail, int left, int top, int bottom)
{
	const Bmp_t* marker = &item->bmp;
	if(!item->advance || !item->enabled || !marker->pixels || marker->w <= 0 || marker->h <= 0 || item->level >= 256)
		return;
	if(!tail->scale || marker->bpp != 4)
	{
		Bmp_Blit(&gDialogueBody, item->x, item->y, marker, 1, item->level);
		return;
	}
	int gap = BGI_MAX(5, BGI_MIN(14, item->x - area->l - tail->source.r - 1));
	int end = tail->source.r - tail->source.l + 1;
	int offset = item->y - area->t - tail->source.t;
	/* The script can put the cursor on a new desktop line when it would
	 * overrun the text area. Keep it beside the final portrait fragment. */
	offset = BGI_MAX(-marker->h / 2, BGI_MIN(marker->h / 4, offset));
	int x = left + tail->x + (int)(((int64_t)(end + gap) * tail->scale + 32768) / 65536);
	int y = BGI_MAX(0, top + tail->y + (int)((int64_t)offset * tail->scale / 65536));
	int availableW = gDialogueBody.w - x - 16, availableH = bottom - y;
	if(availableW < 1 || availableH < 1)
		return;
	int scale = (int)BGI_MIN(tail->scale, BGI_MIN((int64_t)availableW * 65536 / marker->w,
		(int64_t)availableH * 65536 / marker->h));
	int width = (int)(((int64_t)marker->w * scale + 32768) / 65536);
	int height = (int)(((int64_t)marker->h * scale + 32768) / 65536);
	if(scale < 256 || width < 1 || height < 1 || !ResizeDialogueSurface(&gDialogueAdvance, width, height))
		return;
	Blit_Scale(&gDialogueAdvance, marker, scale, scale);
	Bmp_Blit(&gDialogueBody, x, y, &gDialogueAdvance, 1, item->level);
}

static void PaintDialogueFrame(const Bmp_t* frame, int extraHeight)
{
	/* Keep the authored top, speaker ink and lower ornaments at their
	 * original size. Extend the plate through its middle only. */
	enum { UPPER = 80, LOWER = 160 };
	Rect_t middle = {0, UPPER, frame->w - 1, LOWER - 1};
	Rect_t lower = {0, LOWER, frame->w - 1, frame->h - 1};
	Bmp_t upper = *frame, stretch = *frame, footer = *frame, target = gDialogueBody;
	upper.h = UPPER;
	Bmp_Crop(&stretch, &middle);
	Bmp_Crop(&footer, &lower);
	middle.b += extraHeight;
	Bmp_Crop(&target, &middle);
	Bmp_Blit(&gDialogueBody, 0, 0, &upper, 0x80, 0);
	Blit_Scale(&target, &stretch, 65536, (target.h << 16) / stretch.h);
	Bmp_Blit(&gDialogueBody, 0, LOWER + extraHeight, &footer, 0x80, 0);
}

static int PaintDialogueBody(Window_t* w, const Rect_t* band, int toolbarTop, int extraHeight, int separateInk)
{
	if(!w->text.pixels || w->text.bpp != 4 || w->subCount || w->layerOrder[0] != 0 ||
		!ResizeDialogueSurface(&gDialogueBody, w->w, w->h + extraHeight))
		return 0;
	if(w->frameVisible)
		PaintDialogueFrame(&w->frame, extraHeight);
	else
		Bmp_Clear(&gDialogueBody, NULL);
	Rect_t area = w->textArea;
	ReadingInkTail_t tail = {0};
	int left = BGI_MIN(92, BGI_MAX(64, w->textArea.l));
	int inkBottom = BGI_MIN(gDialogueBody.h, toolbarTop - band->t - 64);
	Rect_t speaker;
	int hasSpeaker = Reading_SpeakerName(w, &speaker);
	Bmp_t speakerInk;
	int speakerY;
	int captured = gMobileReading && !gReadingPrefs.readerMode && FullReader_HasDialogue(w);
	ReadingSpeaker_t name;
	int hasMobileSpeaker = captured ? FullReader_DialogueSpeakerInk(w, &speakerInk, &speakerY, &name) :
		hasSpeaker && Reading_PortraitSpeakerInk(w, &speakerInk, &speakerY, &name);
	int level = 256 - (256 - DispObj_EffectiveLevel(&w->obj)) * (256 - gWindowsLevel) / 256;
	int top = DialogueBodyTop(w, 1);
	if(separateInk)
	{
		if(hasSpeaker)
			RemoveAuthoredSpeaker(&gDialogueBody, w, &speaker);
		Bmp_Blit(&gDialogue, 0, 0, &gDialogueBody, DispObj_GetEffect(&w->obj), level);
		return 1;
	}
	if(hasSpeaker)
		RemoveAuthoredSpeaker(&gDialogueBody, w, &speaker);
	if(hasMobileSpeaker)
		StampDialogueSpeaker(&gDialogueBody, &speakerInk, &name, 1, 1, left, speakerY,
			w->w - 2 * left, top - SPEAKER_BODY_GAP);
	else if(hasSpeaker && FullReader_DialogueSpeaker(w, hasSpeaker))
	{
		Bmp_t restored = {0};
		if(SavedSpeakerInk(w, speaker, &restored))
			StampDialogueSpeaker(&gDialogueBody, &restored, NULL, MOBILE_SPEAKER_SIZE, AUTHORED_SPEAKER_SIZE,
				left, speaker.t, w->w - 2 * left, top - SPEAKER_BODY_GAP);
		Bmp_Free(&restored);
	}
	MobileViewport_t ink = {left, top, w->w - 2 * left, inkBottom - top};
	if(gMobileReading && !gReadingPrefs.readerMode &&
		FullReader_DrawDialogue(w, &gDialogueBody, ink, PortraitBodyType(w), w->w == 1204, 0))
	{
		Bmp_Blit(&gDialogue, 0, 0, &gDialogueBody, DispObj_GetEffect(&w->obj), level);
		return 1;
	}
	if(DialogueInkBounds(w, &area))
	{
		int width = area.r - area.l + 1, height = area.b - area.t + 1;
		int maxWidth = w->w - 2 * left;
		if(maxWidth <= 0 || inkBottom <= top || !ResizeDialogueSurface(&gDialogueInk, width, height))
			return 0;
		/* Fit the composed text independently of the blinking indicator. */
		Bmp_Clear(&gDialogueInk, NULL);
		Window_ComposeTextRegion(w, &gDialogueInk, &area, 1);
		static const int textScale[] = {165, 218, 250};
		if(!ReadingInk_Layout(&gDialogueInkScaled, &gDialogueInk, maxWidth, inkBottom - top,
			textScale[gReadingPrefs.textSize], w->readingWrapRows, w->readingWrapCount, area.t, &tail))
			return 0;
		Bmp_t lines = gDialogueInkScaled;
		if(tail.firstY > 0 && tail.firstY < lines.h)
		{
			/* Measure the gap from the first visible dialogue line. */
			const Rect_t visible = {0, tail.firstY, lines.w - 1, lines.h - 1};
			Bmp_Crop(&lines, &visible);
			tail.y -= tail.firstY;
		}
		Bmp_Blit(&gDialogueBody, left, top, &lines, 1, 0);
	}
	PaintDialogueAdvance(&w->item[0], &area, &tail, left, top, inkBottom + 10);
	Bmp_Blit(&gDialogue, 0, 0, &gDialogueBody, DispObj_GetEffect(&w->obj), level);
	return 1;
}

/* Tone down the cool, bright part of Steam's pressed bevel while retaining
 * its authored shape and upper highlight. Work on the mobile strip copy. */
static void SoftenSteamDockBevel(Bmp_t* dock)
{
	for(int y = STEAM_BUTTON_Y + MORE_HEIGHT / 2; y < STEAM_BUTTON_Y + MORE_HEIGHT; ++y)
	{
		uint8_t* row = dock->pixels + (size_t)y * dock->pitch;
		for(int button = 0; button < 7; ++button)
		{
			int left = STEAM_BUTTON_X + button * STEAM_BUTTON_STEP;
			for(int x = left + 2; x < left + MORE_WIDTH - 2; ++x)
			{
				uint8_t* pixel = row + x * 4;
				int cool = (int)pixel[0] - pixel[2];
				if(pixel[0] < 144 || cool <= 22)
					continue;
				int blend = BGI_MIN(96, (cool - 22) * 5);
				for(int c = 0; c < 3; ++c)
				{
					static const int dockTone[] = {158, 155, 135};
					pixel[c] = (pixel[c] * (256 - blend) + dockTone[c] * blend) / 256;
				}
			}
		}
	}
}

enum { FVHD_MENU_WIDTH = 113, FVHD_INK_TOP = 9, FVHD_INK_BOTTOM = 30 };

static void FvhdDockEdge(Bmp_t* dock, int left, int width, int top, int height, int config)
{
	if(dock->mode != PM_ARGB32 || left < 0 || top < 0 || width > FVHD_MENU_WIDTH || height > FVHD_DOCK_HEIGHT ||
		left + width > dock->w || top + height > dock->h)
		return;
	int firstY[FVHD_MENU_WIDTH], lastY[FVHD_MENU_WIDTH];
	int firstX[FVHD_DOCK_HEIGHT], lastX[FVHD_DOCK_HEIGHT];
	for(int x = 0; x < width; ++x)
	{
		firstY[x] = height;
		lastY[x] = -1;
	}
	for(int y = 0; y < height; ++y)
	{
		firstX[y] = width;
		lastX[y] = -1;
		for(int x = 0; x < width; ++x)
		{
			if(DockPixel(dock, left + x, top + y) >> 24 < 24)
				continue;
			firstX[y] = BGI_MIN(firstX[y], x);
			lastX[y] = x;
			firstY[x] = BGI_MIN(firstY[x], y);
			lastY[x] = y;
		}
	}
	/* Tint the existing outer bevel only. Internal alpha changes belong
	 * to the state's texture or lettering and must never become edges. */
	for(int y = 0; y < height; ++y)
	{
		uint32_t* line = (uint32_t*)(dock->pixels + (top + y) * dock->pitch) + left;
		for(int x = firstX[y]; x <= lastX[y]; ++x)
		{
			unsigned alpha = line[x] >> 24;
			int edge = BGI_MIN(BGI_MIN(x - firstX[y], lastX[y] - x),
				BGI_MIN(y - firstY[x], lastY[x] - y));
			if(alpha < 24 || edge < 0)
				continue;
			if(edge == 0)
				line[x] = alpha << 24 | 0x003b2c25u;
			else if(edge == 1)
				line[x] = alpha << 24 | ((line[x] & 0x00fefefeu) >> 1) + 0x001d1612u;
			else if(config && edge < 5)
			{
				/* CONFIG's source has a cool reflection on the lower
				 * bevel. Neutralize the highlight before resizing. */
				unsigned red = (line[x] >> 16) & 255, green = (line[x] >> 8) & 255, blue = line[x] & 255;
				if((y >= height - 8 || x >= width - 13) && blue > red + 12 && red >= 132)
					line[x] = alpha << 24 | ((red + 59) / 2) << 16 |
						((green + 44) / 2) << 8 | ((blue + 37) / 2);
			}
		}
	}
}

static uint32_t FvhdBlank(const Bmp_t* normal, int y)
{
	/* This column lies between the end of SAVE and the bevel. */
	return DockPixel(normal, 101, y);
}

/* Separate the authored ink and its antialiased rim from the idle plate.
 * That one caption can then sit over the original plate in any state. */
static uint32_t FvhdCaptionPixel(uint32_t pixel)
{
	const int plateAlpha = 38;
	const uint32_t plate = 0x231815u;
	int alpha = pixel >> 24;
	if(alpha <= plateAlpha)
		return 0;
	int inkAlpha = ((alpha - plateAlpha) * 255 + 108) / (255 - plateAlpha);
	uint32_t ink = (uint32_t)inkAlpha << 24;
	for(int shift = 0; shift < 24; shift += 8)
	{
		int raw = (pixel >> shift) & 255, base = (plate >> shift) & 255;
		int value = (raw * alpha - base * (alpha - inkAlpha) + inkAlpha / 2) / inkAlpha;
		ink |= (uint32_t)BGI_MAX(0, BGI_MIN(255, value)) << shift;
	}
	return ink;
}

static int FvhdMenuCapitalM(Bmp_t* label, int left)
{
	enum { STRIDE = 1275, TOP = 16, HEIGHT = 30, WIDTH = 34, START = 65, BASE_ROW = 12,
		INK_W = WIDTH / 2, INK_H = HEIGHT / 2 };
	uint32_t* rows = BGI_Alloc((size_t)STRIDE * HEIGHT * 4);
	int ok = !LoadFileRangeDecoded(rows, "sysgrp.arc", "SGTitle001200",
		16 + STRIDE * TOP * 4, STRIDE * HEIGHT * 4);
	if(ok)
	{
		/* The Music title uses the same serif lettering at twice the dock's
		 * cap height. Filter its original ink uniformly in both dimensions. */
		uint32_t inkPixels[INK_H + 1][INK_W + 1] = {{0}};
		for(int y = 0; y < INK_H; ++y)
		{
			for(int x = 0; x < INK_W; ++x)
			{
				int opacity = 0;
				for(int dy = 0; dy < 2; ++dy)
					for(int dx = 0; dx < 2; ++dx)
					{
						uint32_t pixel = rows[(2 * y + dy) * STRIDE + START + 2 * x + dx];
						int red = (pixel >> 16) & 255;
						opacity += (255 - red) * (pixel >> 24) / 220;
					}
				inkPixels[y + 1][x + 1] = (uint32_t)BGI_MIN(255, (opacity + 2) / 4) << 24 | 0x231815u;
			}
		}
		/* Build the light bevel underneath the ink, including beneath
		 * partially covered pixels. The baked E, N and U have this rim. */
		for(int y = 0; y <= INK_H; ++y)
		{
			uint32_t* to = (uint32_t*)(label->pixels + (BASE_ROW + y) * label->pitch) + left;
			for(int x = 0; x <= INK_W; ++x)
			{
				unsigned diagonal = inkPixels[y][x] >> 24;
				unsigned side = BGI_MAX(x < INK_W ? inkPixels[y][x + 1] >> 24 : 0,
					y < INK_H ? inkPixels[y + 1][x] >> 24 : 0);
				unsigned rim = BGI_MAX(diagonal * 3 / 4, side / 2);
				to[x] = rim << 24 | 0xe3e1e1u;
			}
		}
		Bmp_t ink = {.pixels = (uint8_t*)&inkPixels[1][1], .pitch = sizeof inkPixels[0],
			.w = INK_W, .h = INK_H, .mode = PM_ARGB32, .bpp = 4};
		Bmp_Blit(label, left, BASE_ROW, &ink, 1, 0);
	}
	BGI_Free(rows);
	return ok;
}

static int FvhdMenuCaption(Bmp_t* label)
{
	enum { ATLAS_WIDTH = 339, TOP = 11, HEIGHT = 19, ICON_X = 15, TEXT_X = 41 };
	static const struct { const char* name; int source, width, left; } letters[] = {
		{"SGMsgWnd000000", 81, 13, TEXT_X + 18}, /* E in SAVE */
		{"SGMsgWnd000400", 57, 13, TEXT_X + 31}, /* N in CONFIG */
		{"SGMsgWnd000200", 52, 13, TEXT_X + 44}, /* U in AUTO */
	};
	if(!Bmp_Alloc(label, FVHD_MENU_WIDTH, FVHD_DOCK_HEIGHT, PM_ARGB32))
		return 0;
	Bmp_Clear(label, NULL);
	int ok = FvhdMenuCapitalM(label, TEXT_X);
	uint32_t* rows = BGI_Alloc(ATLAS_WIDTH * HEIGHT * 4);
	for(int i = 0; ok && i < BGI_COUNTOF(letters); ++i)
	{
		ok = !LoadFileRangeDecoded(rows, "sysgrp.arc", letters[i].name,
			16 + TOP * ATLAS_WIDTH * 4, ATLAS_WIDTH * HEIGHT * 4);
		if(!ok)
			break;
		for(int y = 0; y < HEIGHT; ++y)
		{
			uint32_t* to = (uint32_t*)(label->pixels + (TOP + y) * label->pitch) + letters[i].left;
			const uint32_t* from = rows + y * ATLAS_WIDTH + letters[i].source;
			for(int x = 0; x < letters[i].width; ++x)
				to[x] = FvhdCaptionPixel(from[x]);
		}
		if(i == 0)
		{
			/* Use the horizontal stroke of the SAVE tray for each bar,
			 * preserving the antialiased ends and dark stroke weight. */
			static const int strokeRows[] = {25, 27, 28, 29};
			for(int bar = 0; bar < 3; ++bar)
				for(int y = 0; y < BGI_COUNTOF(strokeRows); ++y)
				{
					const uint32_t* from = rows + (strokeRows[y] - TOP) * ATLAS_WIDTH + 16;
					uint32_t* to = (uint32_t*)(label->pixels + (12 + 6 * bar + y) * label->pitch) + ICON_X;
					for(int x = 0; x < 19; ++x)
						to[x] = FvhdCaptionPixel(from[x + (x >= 9 ? 4 : 0)]);
				}
		}
	}
	BGI_Free(rows);
	if(!ok)
		Bmp_Free(label);
	return ok;
}

static void RenderFvhdMenu(Bmp_t* menu, const Bmp_t* normal, const Bmp_t* sprites, const Bmp_t* caption)
{
	const Bmp_t* save = &sprites[0];
	if(menu->pixels || !Bmp_Alloc(menu, save->w, save->h, save->mode))
		return;
	Blit_Copy(menu, save);
	for(int y = FVHD_INK_TOP; y < FVHD_INK_BOTTOM; ++y)
	{
		uint32_t* to = (uint32_t*)(menu->pixels + y * menu->pitch);
		uint32_t clear = FvhdBlank(&normal[0], y);
		for(int x = 16; x <= 93; ++x)
		{
			if(DockPixel(&normal[0], x, y) == clear)
				continue;
			/* The eight original buttons share the same state artwork.
			 * Recover the area under SAVE from any unlettered donor pixel. */
			to[x] = FvhdBlank(save, y);
			for(int i = 1; i < FVHD_DOCK_BUTTONS; ++i)
				if(DockPixel(&normal[i], x, y) == clear)
				{
					to[x] = DockPixel(&sprites[i], x, y);
					break;
				}
		}
	}
	Bmp_Blit(menu, 0, 0, caption, 1, 0);
}

static void LocalizeFvhdDock(Bmp_t* dock, MobileViewport_t cell, int count)
{
	if(!gMobileJapanese)
		return;
	static const char* const captions[] = {
		"セーブ", "ロード", "Ｑセーブ", "Ｑロード", "オート", "スキップ", "設定", "非表示", "メニュー"
	};
	for(int i = 0; i < count; ++i)
	{
		int x = cell.x + i * FVHD_DOCK_STEP;
		if(x < 0 || cell.y < 0 || x + cell.width > dock->w || cell.y + cell.height > dock->h)
			continue;
		Bmp_t tile = *dock, localized = {0};
		Bmp_Crop(&tile, &(Rect_t){x, cell.y, x + cell.width - 1, cell.y + cell.height - 1});
		if(PortraitPanel_LocalizedButtonArt(&localized, &tile,
			(Rect_t){9, 8, tile.w - 11, tile.h - 8}, captions[i], PAD_UNBOUND, 0, FVHD_BUTTON_INK))
			Bmp_Blit(dock, x, cell.y, &localized, 0x80, 0);
		Bmp_Free(&localized);
	}
}

static int DockButtonFocused(const ButtonPanel_t* panel, int button)
{
	if(Reading_DockFocus(panel, panel->focus) != button)
		return 0;
	if(MobilePad_IsActive() && Reading_PadDockFocus() >= 0)
		return 1;
	if(gPointerSuppressed && !(GetKeyStateEx(1) & 0x8000))
		return 0;
	DispObj_t* hit = panel->buttons[button].virt;
	if(!hit)
		return 0;
	Rect_t bounds;
	int point[2];
	DispObj_ScreenRect(hit, &bounds);
	GetMouseClientPos(point);
	return point[0] >= bounds.l && point[0] <= bounds.r &&
		point[1] >= bounds.t && point[1] <= bounds.b;
}

static int DockButtonAvailable(const PanelInfo_t* item)
{
	return item->hasBitmap && item->virt && item->button->enabled && item->button->hitMaskBmp != -2;
}

static int DockButtonSlot(const PanelInfo_t* item, const Rect_t* row, int steam)
{
	if(!item->virt)
		return -1;
	Rect_t box;
	DispObj_ScreenRect(item->virt, &box);
	int center = (box.l + box.r) / 2 - row->l;
	int step = steam ? STEAM_BUTTON_STEP : FVHD_DOCK_STEP;
	return center >= 0 && center < (steam ? 6 : FVHD_DOCK_BUTTONS) * step ? center / step : -1;
}

static int LoadDockArtwork(int steam);

static Rect_t DockFaceBounds(int steam, int slot)
{
	int x = steam ? STEAM_BUTTON_X + slot * STEAM_BUTTON_STEP : slot * FVHD_DOCK_STEP;
	int y = steam ? STEAM_BUTTON_Y : 0;
	return (Rect_t){x, y, x + (steam ? MORE_WIDTH : FVHD_MENU_WIDTH) - 1,
		y + (steam ? MORE_HEIGHT : FVHD_DOCK_HEIGHT) - 1};
}

static int PaintDockRow(Bmp_t* dock, const Window_t* row, int steam, int sample)
{
	if(!LoadDockArtwork(steam))
		return 0;
	int count = steam ? 6 : FVHD_DOCK_BUTTONS;
	int skip = steam ? 3 : 5, autoButton = steam ? 2 : 4;
	const ButtonPanel_t* panel = row ? DialogueToolbarPanel((DispObj_t*)&row->obj) : NULL;
	int indexes[FVHD_DOCK_BUTTONS];
	unsigned available = 0, known = 0;
	for(int i = 0; i < count; ++i)
		indexes[i] = -1;
	Rect_t rowBounds;
	if(panel)
		DispObj_ScreenRect(&row->obj, &rowBounds);
	for(int i = 0; panel && i < panel->total; ++i)
	{
		const PanelInfo_t* item = &panel->buttons[i];
		int slot = DockButtonSlot(item, &rowBounds, steam);
		if(slot < 0)
			continue;
		int enabled = DockButtonAvailable(item);
		if(enabled || indexes[slot] < 0)
			indexes[slot] = i;
		known |= 1u << slot;
		if(enabled)
			available |= 1u << slot;
	}
	/* A transient missing handle preserves only the affected slot. */
	gDockAvailable = (gDockAvailable & ~known) | available;
	int choice = row && (RouteChoice_Presenting() || gChoiceHandoff);
	int skipping = row && !choice && Input_SkipVisualActive();
	if(row && !sample)
		atomic_store(&gDockFeedbackOnlySlot, !choice && !(gDockAvailable & (1u << skip)) ? skip + 1 : 0);
	int level = row && !sample ?
		256 - (256 - DispObj_EffectiveLevel((DispObj_t*)&row->obj)) * (256 - gWindowsLevel) / 256 : 0;
	int pressed = !sample && ((GetKeyStateEx(1) & 0x8000) || MobilePad_ConfirmHeld());
	Bmp_Clear(dock, NULL);
	if(steam)
		Bmp_Blit(dock, 0, 0, &gDockArtwork[DOCK_REST], 1, level);
	for(int slot = 0; slot <= count; ++slot)
	{
		int enabled = !row || slot == count || (gDockAvailable & (1u << slot));
		if(slot == skip)
			enabled = !choice;
		int state = DOCK_REST;
		if(enabled && row && !sample)
		{
			state = Reading_DockFeedback(slot);
			if(state == DOCK_REST)
			{
				if(slot == count)
					state = gMenuDockState;
				else if(slot == skip && Reading_PadDockFocus() == slot)
					state = pressed ? DOCK_ACTIVATE : DOCK_HOVER;
				else if(indexes[slot] >= 0 && DockButtonFocused(panel, indexes[slot]))
					state = pressed ? DOCK_ACTIVATE : DOCK_HOVER;
				else if((slot == autoButton && gAutoAdvanceOn) || (slot == skip && skipping))
					state = DOCK_ACTIVATE;
			}
		}
		Rect_t bounds = DockFaceBounds(steam, slot);
		Bmp_t face = gDockArtwork[state];
		Bmp_Crop(&face, &bounds);
		int opacity = enabled ? 256 : steam ? 128 : 106;
		Bmp_Clear(dock, &bounds);
		Bmp_Blit(dock, bounds.l, bounds.t, &face, 1, 256 - (256 - level) * opacity / 256);
	}
	return 1;
}

static const Bmp_t* CaptureHudDock(DispObj_t* row, int steam, int portrait)
{
	if(!row || !row->vt->isVisible(row))
		return NULL;
	MobileViewport_t size, shown;
	if(!Reading_DialogueToolbar(steam ? 1204 : 1280, &size, &shown) ||
		!ResizeDialogueSurface(&gHudDock, size.width, size.height) ||
		!PaintDockRow(&gHudDock, (const Window_t*)row, steam, 1))
		return NULL;
	if(steam && portrait)
		SoftenSteamDockBevel(&gHudDock);
	return &gHudDock;
}

static int PaintDialogueToolbar(DispObj_t* row, const Rect_t* band, int width)
{
	if(!row->vt->isVisible(row) || row->vt->sortKey(row) < Gfx_GetDrawLimit(gGfx))
		return 0;
	MobileViewport_t from, to;
	if(!Reading_DialogueToolbar(width, &from, &to))
		return 0;
	if(gToolbar.w != from.width || !gToolbar.pixels || !gToolbarScaled.pixels)
	{
		Bmp_Free(&gToolbar);
		Bmp_Free(&gToolbarScaled);
		if(!Bmp_Alloc(&gToolbar, from.width, from.height, PM_ARGB32) ||
			!Bmp_Alloc(&gToolbarScaled, to.width, to.height, PM_ARGB32))
			return 0;
	}
	if(!PaintDockRow(&gToolbar, (Window_t*)row, width == 1204, 0))
		return 0;
	if(width == 1204)
		SoftenSteamDockBevel(&gToolbar);
	Blit_Scale(&gToolbarScaled, &gToolbar, (to.width << 16) / from.width, (to.height << 16) / from.height);
	Bmp_Blit(&gDialogue, to.x - band->l, to.y - band->t, &gToolbarScaled, 1, 0);
	return 1;
}

int Reading_IsDialogue(const Window_t* window)
{
	return window && !FullReader_IsNativePage(window) && DialogueRow(&window->obj) != NULL;
}

int Reading_LoadHudSampleArt(Bmp_t* bmp, const char* archive, const char* name, int alpha)
{
	uint8_t header[16];
	if(LoadFileRangeDecoded(header, archive, name, 0, sizeof header))
		return 0;
	int width = header[0] | header[1] << 8, height = header[2] | header[3] << 8;
	int channels = header[4] / 8;
	if(width <= 0 || height <= 0 || width > 3072 || height > 1440 || header[5] || header[6] || header[7] ||
		(header[4] != 32 && (header[4] != 24 || alpha)) ||
		!Bmp_Alloc(bmp, width, height, alpha ? PM_ARGB32 : PM_RGB32))
		return 0;
	if(LoadFileRangeDecoded(bmp->pixels, archive, name, sizeof header, width * height * channels))
	{
		Bmp_Free(bmp);
		return 0;
	}
	if(channels == 3)
		for(int i = width * height - 1; i >= 0; --i)
		{
			uint8_t* to = bmp->pixels + i * 4;
			const uint8_t* from = bmp->pixels + i * 3;
			to[3] = 255;
			to[2] = from[2];
			to[1] = from[1];
			to[0] = from[0];
		}
	return 1;
}

static int LoadDockArtwork(int steam)
{
	if(gDockArtEdition == steam)
		return gDockArtReady;
	for(int state = 0; state < DOCK_STATES; ++state)
		Bmp_Free(&gDockArtwork[state]);
	gDockArtEdition = steam;
	gDockArtReady = 0;

	MobileViewport_t size, shown;
	Reading_DialogueToolbar(steam ? 1204 : 1280, &size, &shown);
	Bmp_t atlases[FVHD_DOCK_BUTTONS] = {0}, regular[FVHD_DOCK_BUTTONS] = {0}, caption = {0}, frame = {0};
	static const int fvhdIndices[] = {0, 1, 6, 7, 2, 3, 4, 5};
	int count = steam ? 6 : FVHD_DOCK_BUTTONS;
	int width = steam ? MORE_WIDTH : FVHD_MENU_WIDTH;
	int height = steam ? MORE_HEIGHT : FVHD_DOCK_HEIGHT;
	int ready = steam ? Reading_LoadHudSampleArt(&frame, "sysgrp.arc", "SGMsgWnd900000", 1) &&
		frame.w == 1026 && frame.h == size.height : FvhdMenuCaption(&caption);
	for(int i = 0; ready && i < count; ++i)
	{
		char name[24];
		snprintf(name, sizeof name, "SGMsgWnd%06d", (steam ? i : fvhdIndices[i]) * 100);
		ready = Reading_LoadHudSampleArt(&atlases[i], "sysgrp.arc", name, 1) &&
			atlases[i].w >= DOCK_STATES * width && atlases[i].h >= height;
		if(ready)
		{
			regular[i] = atlases[i];
			Bmp_Crop(&regular[i], &(Rect_t){0, 0, width - 1, height - 1});
		}
	}
	/* Work from the original atlas for each action. Native slots and their
	 * sub-sprites can be reassigned while the dialogue script advances. */
	for(int state = 0; ready && state < DOCK_STATES; ++state)
	{
		Bmp_t* dock = &gDockArtwork[state];
		ready = Bmp_Alloc(dock, size.width, size.height, PM_ARGB32);
		if(!ready)
			break;
		Bmp_Clear(dock, NULL);
		if(steam)
			Bmp_Blit(dock, 0, 0, &frame, 1, 0);
		Bmp_t faces[FVHD_DOCK_BUTTONS];
		for(int i = 0; i < count; ++i)
		{
			faces[i] = atlases[i];
			Bmp_Crop(&faces[i], &(Rect_t){state * width, 0, (state + 1) * width - 1, height - 1});
			Rect_t at = DockFaceBounds(steam, i);
			Bmp_Clear(dock, &at);
			Bmp_Blit(dock, at.l, at.t, &faces[i], 1, 0);
			if(steam && i == 0)
			{
				/* Match the side bevels to the fill on each scanline.
				 * Keep their original alpha coverage at the corners. */
				const int bevel = 4;
				for(int y = at.t; y <= at.b; ++y)
				{
					uint8_t* row = dock->pixels + (size_t)y * dock->pitch;
					for(int x = 0; x < bevel; ++x)
					{
						uint8_t* left = row + (at.l + x) * 4;
						uint8_t* right = row + (at.r - x) * 4;
						memcpy(left, row + (at.l + bevel) * 4, 3);
						memcpy(right, row + (at.r - bevel) * 4, 3);
						left[3] = left[3] * (x + 2) / (bevel + 1);
						right[3] = right[3] * (x + 2) / (bevel + 1);
					}
				}
			}
		}
		Bmp_t menu = {0};
		if(steam)
		{
			int join = frame.w - 16;
			BuildSteamMenuStrip(&menu, &frame, &faces[0], join, size.width - join,
				MORE_X - size.x - join);
			if(menu.pixels)
			{
				Bmp_Clear(dock, &(Rect_t){join, 0, dock->w - 1, dock->h - 1});
				Bmp_Blit(dock, join, 0, &menu, 1, 0);
			}
		}
		else
		{
			RenderFvhdMenu(&menu, regular, faces, &caption);
			if(menu.pixels)
				Bmp_Blit(dock, count * FVHD_DOCK_STEP, 0, &menu, 1, 0);
			LocalizeFvhdDock(dock, (MobileViewport_t){0, 0, width, height}, count + 1);
			for(int i = 0; i <= count; ++i)
				FvhdDockEdge(dock, i * FVHD_DOCK_STEP, width, 0, height, i == FVHD_DOCK_CONFIG);
		}
		ready = menu.pixels != NULL;
		Bmp_Free(&menu);
	}
	for(int i = 0; i < count; ++i)
		Bmp_Free(&atlases[i]);
	Bmp_Free(&caption);
	Bmp_Free(&frame);
	gDockArtReady = ready;
	if(ready)
		gDockAvailable = (1u << count) - 1;
	return ready;
}

static int BuildHudSampleDock(int steam, Bmp_t* dock)
{
	MobileViewport_t size, shown;
	Reading_DialogueToolbar(steam ? 1204 : 1280, &size, &shown);
	if(!Bmp_Alloc(dock, size.width, size.height, PM_ARGB32))
		return 0;
	if(!PaintDockRow(dock, NULL, steam, 1))
	{
		Bmp_Free(dock);
		return 0;
	}
	if(steam)
		SoftenSteamDockBevel(dock);
	return 1;
}

static void BuildHudSampleCast(Bmp_t* scene)
{
	/* Two staggered rows show how the scene behaves at its busiest.
	 * This sample uses original standing art, with intact proportions. */
	static const struct { const char* name; int center, height, bottom; } cast[] = {
		{"zk0000", 32, 66, 92}, {"kg0000", 71, 70, 91},
		{"tk0000", 13, 75, 103}, {"ay0000", 89, 69, 103}, {"yk0000", 49, 74, 103}
	};
	for(unsigned i = 0; i < BGI_COUNTOF(cast); ++i)
	{
		Bmp_t sprite = {0}, scaled = {0};
		if(!Reading_LoadHudSampleArt(&sprite, "data02920.arc", cast[i].name, 1))
			continue;
		Rect_t ink = {sprite.w, sprite.h, -1, -1};
		for(int y = 0; y < sprite.h; ++y)
		{
			const uint8_t* pixels = sprite.pixels + y * sprite.pitch;
			for(int x = 0; x < sprite.w; ++x)
				if(pixels[x * 4 + 3] > 8)
				{
					ink.l = BGI_MIN(ink.l, x);
					ink.t = BGI_MIN(ink.t, y);
					ink.r = BGI_MAX(ink.r, x);
					ink.b = y;
				}
		}
		if(ink.r >= ink.l)
		{
			Bmp_t crop = sprite;
			Bmp_Crop(&crop, &ink);
			int height = scene->h * cast[i].height / 100;
			int width = crop.w * height / crop.h;
			if(Bmp_Alloc(&scaled, width, height, PM_ARGB32))
			{
				Blit_Scale(&scaled, &crop, (width << 16) / crop.w, (height << 16) / crop.h);
				Bmp_Blit(scene, scene->w * cast[i].center / 100 - width / 2,
					scene->h * cast[i].bottom / 100 - height, &scaled, 1, 0);
			}
		}
		Bmp_Free(&scaled);
		Bmp_Free(&sprite);
	}
}

int Reading_BuildHudSample(int steam, Bmp_t* scene, Bmp_t* dialogue, Bmp_t* dock)
{
	if(!Reading_LoadHudSampleArt(scene, "data02910.arc", "bg1015a", 0) ||
		!Reading_LoadHudSampleArt(dialogue, "sysgrp.arc", "SGMsgWnd990000", 1) || !BuildHudSampleDock(steam, dock))
	{
		Bmp_Free(scene);
		Bmp_Free(dialogue);
		Bmp_Free(dock);
		return 0;
	}
	BuildHudSampleCast(scene);
	return 1;
}

static int SpeakerPatch(const Window_t* window, Bmp_t* clean, int* left, int* top)
{
	enum { NAME_PLATE = 1024 + 61, NAME_WIDTH = 38 * 15 + 8, NAME_HEIGHT = 38 + 8 };
	int steam = window->w == 1204 && window->h == 283;
	*left = steam ? 64 : gMobileJapanese ? 186 : 100;
	*top = steam ? STEAM_SPEAKER_Y : FVHD_SPEAKER_Y;
	return gGfxBmpMgr && window->frameVisible && window->frame.pixels && window->frame.bpp == 4 &&
		BmpMgr_GetInfo(gGfxBmpMgr, clean, NAME_PLATE) && clean->bpp == 4 &&
		clean->w == NAME_WIDTH && clean->h == NAME_HEIGHT && Reading_IsDialogue(window);
}

int Reading_SpeakerName(const Window_t* window, Rect_t* ink)
{
	Bmp_t clean;
	int left, top;
	if(!SpeakerPatch(window, &clean, &left, &top))
		return 0;
	/* Both scripts save the clean patch before drawing the name into the
	 * frame. A narration frame still matches that patch. */
	*ink = (Rect_t){left + clean.w, top + clean.h, left - 1, top - 1};
	for(int y = 0; y < clean.h; ++y)
	{
		const uint32_t* base = (const uint32_t*)(clean.pixels + y * clean.pitch);
		const uint32_t* frame = (const uint32_t*)(window->frame.pixels + (top + y) * window->frame.pitch) + left;
		for(int x = 0; x < clean.w; ++x)
		{
			if(frame[x] == base[x])
				continue;
			ink->l = BGI_MIN(ink->l, left + x);
			ink->r = BGI_MAX(ink->r, left + x);
			ink->t = BGI_MIN(ink->t, top + y);
			ink->b = top + y;
		}
	}
	return ink->r >= ink->l;
}

static ButtonPanel_t* DialogueToolbarPanel(DispObj_t* row)
{
	ObjProc_t* proc = row ? row->proc : NULL;
	ButtonPanel_t* panel = proc && proc->kind == 0x80 ? (ButtonPanel_t*)proc : NULL;
	return panel && ButtonPanel_IsSprite(panel) && panel->started ? panel : NULL;
}

enum { PAD_DOCK_SLOTS = FVHD_DOCK_BUTTONS + 1 };
typedef struct PadDockTarget
{
	MobileViewport_t cell;
	int item, clickX, clickY;
} PadDockTarget_t;

static ButtonPanel_t* PadDockPanel(int* steam, int* scripted)
{
	if(!gGfx || !gGfx->comp)
		return NULL;
	for(const ObjNode_t* node = gGfx->comp->objects; node; node = node->next)
	{
		DispObj_t* body = node->obj;
		DispObj_t* row = DialogueRow(body);
		ButtonPanel_t* panel = DialogueToolbarPanel(row);
		if(panel && (body->vt->isVisible(body) || (RouteChoice_Active() && row->vt->isVisible(row))) &&
			row->vt->sortKey(row) >= Gfx_GetDrawLimit(gGfx))
		{
			*steam = SteamMessage((Window_t*)body);
			*scripted = FullReader_IsNativePage((Window_t*)body);
			return panel;
		}
	}
	return NULL;
}

void Reading_CaptureDockOptions(const ButtonPanel_t* panel, int button)
{
	if(!(gMobileReading || gMobileJapanese) || button < 0 || button >= panel->total)
		return;
	int steam, scripted;
	if(PadDockPanel(&steam, &scripted) != panel)
		return;
	Rect_t row;
	DispObj_ScreenRect(&panel->win->obj, &row);
	if(DockButtonSlot(&panel->buttons[button], &row, steam) == (steam ? 4 : 6))
		Reading_CaptureHudSample();
}

int Reading_BeginHold(void)
{
	if(RouteChoice_Active() || Reading_WindowHidden())
		return 0;
	int steam, scripted;
	ButtonPanel_t* panel = PadDockPanel(&steam, &scripted);
	if(!PortraitPanel_Active(panel))
		return 0;
	int action = gReadingPrefs.holdAction;
	int slot = action == READING_HOLD_SAVE ? 0 : action == READING_HOLD_OPTIONS ? (steam ? 4 : 6) :
		action == READING_HOLD_SKIP ? (steam ? 3 : 5) : (steam ? 5 : 7);
	Rect_t row;
	DispObj_ScreenRect(&panel->win->obj, &row);
	for(int i = 0; i < panel->total; ++i)
	{
		const PanelInfo_t* info = &panel->buttons[i];
		if(!DockButtonAvailable(info) || DockButtonSlot(info, &row, steam) != slot)
			continue;
		if(action == READING_HOLD_SKIP)
			Input_HoldTouchSkip(1);
		else
		{
			Rect_t bounds;
			DispObj_ScreenRect(info->virt, &bounds);
			panel->clickX = (bounds.r - bounds.l) / 2;
			panel->clickY = (bounds.b - bounds.t) / 2;
			if(!PortraitPanel_Decide(panel, i))
				return 0;
		}
		TouchFeedback_Haptic(TOUCH_HAPTIC_HOLD);
		Present_RequestFull();
		return 1;
	}
	return 0;
}

static int PadDockTargets(ButtonPanel_t* panel, int steam, int scripted, PadDockTarget_t* targets)
{
	int limit = steam ? 6 : FVHD_DOCK_BUTTONS;
	int skip = steam ? 3 : 5;
	int choice = RouteChoice_Presenting() || gChoiceHandoff;
	Rect_t row;
	DispObj_ScreenRect(&panel->win->obj, &row);
	int count = 0;
	for(int i = 0; i < panel->total; ++i)
	{
		const PanelInfo_t* item = &panel->buttons[i];
		int slot = DockButtonSlot(item, &row, steam);
		if(!DockButtonAvailable(item) || slot < 0 || (choice && slot == skip))
			continue;
		Rect_t box;
		DispObj_ScreenRect(item->virt, &box);
		MobileViewport_t cell = HudLayout_PadDockCell(steam, SettingsPanel_InPortrait(), scripted, slot);
		targets[slot] = (PadDockTarget_t){cell, i, (box.r - box.l + 1) / 2, (box.b - box.t + 1) / 2};
		count += cell.width > 0;
	}
	if(!choice && !targets[skip].cell.width)
	{
		MobileViewport_t cell = HudLayout_PadDockCell(steam, SettingsPanel_InPortrait(), scripted, skip);
		targets[skip] = (PadDockTarget_t){.cell = cell, .item = -1};
		count += cell.width > 0;
	}
	if(gDockArtReady && gDockArtEdition == steam)
	{
		targets[limit] = (PadDockTarget_t){.cell = HudLayout_PadDockCell(steam, SettingsPanel_InPortrait(), scripted, limit),
			.item = panel->total};
		count += targets[limit].cell.width > 0;
	}
	return count;
}

static int NextPadDockTarget(const PadDockTarget_t* targets, int focused, MobilePadAction_t action)
{
	if(focused < 0 || !targets[focused].cell.width)
	{
		int first = -1;
		for(int i = 0; i < PAD_DOCK_SLOTS; ++i)
			if(targets[i].cell.width && (first < 0 ||
				targets[i].cell.y < targets[first].cell.y ||
				(targets[i].cell.y == targets[first].cell.y && targets[i].cell.x < targets[first].cell.x)))
				first = i;
		return first;
	}
	if(action == PAD_NO_ACTION)
		return focused;
	int horizontal = action == PAD_MOVE_LEFT || action == PAD_MOVE_RIGHT;
	int reverse = action == PAD_MOVE_LEFT || action == PAD_MOVE_UP;
	const MobileViewport_t here = targets[focused].cell;
	int x = here.x + here.width / 2, y = here.y + here.height / 2;
	int next = focused, closest = INT_MAX, aligned = INT_MAX;
	for(int i = 0; i < PAD_DOCK_SLOTS; ++i)
	{
		const MobileViewport_t cell = targets[i].cell;
		if(i == focused || !cell.width)
			continue;
		int sameRow = cell.y < here.y + here.height && here.y < cell.y + cell.height;
		if(sameRow != horizontal)
			continue;
		int dx = cell.x + cell.width / 2 - x, dy = cell.y + cell.height / 2 - y;
		int forward = (horizontal ? dx : dy) * (reverse ? -1 : 1);
		int cross = abs(horizontal ? dy : dx);
		if(forward > 0 && (forward < closest || (forward == closest && cross < aligned)))
		{
			next = i;
			closest = forward;
			aligned = cross;
		}
	}
	return next;
}

int Reading_PadDockFocus(void)
{
	return MobilePad_IsActive() ? gPadDockItem : -1;
}

int Reading_DockFocus(const ButtonPanel_t* panel, int pointerFocus)
{
	return panel == gPadDockPanel && MobilePad_IsActive() ? gPadDockButton : pointerFocus;
}

static void LeavePadDock(void)
{
	if(gPadDockItem < 0)
		return;
	int steam, scripted;
	ButtonPanel_t* panel = PadDockPanel(&steam, &scripted);
	if(panel)
		PANEL_VT(panel)->setFocus(panel, -1, 1);
	gPadDockItem = gPadDockButton = -1;
	gPadDockPanel = NULL;
	Reading_DockMenuPressed(0);
	if(gPadOpenedDrawer)
		HudLayout_CloseDrawer();
	gPadOpenedDrawer = 0;
	MobilePad_CancelPending();
	Present_RequestFull();
}

void Reading_ClearPadDock(void)
{
	gPadDockReturn = -1;
	gPadDockMenuSeen = 0;
	LeavePadDock();
}

void Reading_PadDockScope(uint32_t scope)
{
	gPadDockMenuScope = scope != 0 && !PortraitPanel_IsRouteChoice(scope);
	if(gPadDockMenuScope)
	{
		if(gPadDockReturn >= 0)
			gPadDockMenuSeen = 1;
		LeavePadDock();
	}
}

int Reading_PadDock(MobilePadAction_t action)
{
	int entering = gPadDockItem < 0 && action == PAD_DOCK;
	if(gPadDockItem < 0 && !entering)
		return 0;
	if(action == PAD_BACK || (action == PAD_DOCK && !entering))
	{
		Reading_ClearPadDock();
		return 1;
	}
	int steam, scripted;
	ButtonPanel_t* panel = PadDockPanel(&steam, &scripted);
	if(!PortraitPanel_Active(panel))
	{
		Reading_ClearPadDock();
		return !entering;
	}
	if(entering)
		gPadOpenedDrawer = HudLayout_ExposeDrawer();
	PadDockTarget_t targets[PAD_DOCK_SLOTS] = {0};
	if(!PadDockTargets(panel, steam, scripted, targets))
	{
		if(gPadOpenedDrawer)
			HudLayout_CloseDrawer();
		gPadOpenedDrawer = 0;
		Reading_ClearPadDock();
		return 1;
	}
	if(entering)
	{
		gPadDockItem = NextPadDockTarget(targets, gPadDockReturn >= 0 ? gPadDockReturn : gPadDockLast, PAD_NO_ACTION);
		gPadDockReturn = -1;
		gPadDockMenuSeen = 0;
	}
	else if(action >= PAD_MOVE_UP && action <= PAD_MOVE_RIGHT)
		gPadDockItem = NextPadDockTarget(targets, gPadDockItem, action);
	else if(action == PAD_PAUSE)
	{
		gPadDockReturn = gPadDockItem;
		gPadDockMenuSeen = 0;
		gPadDockMenuStart = GetTicks();
		LeavePadDock();
		return 0;
	}
	else if(action == PAD_CONFIRM && targets[gPadDockItem].cell.width)
	{
		int slot = gPadDockItem;
		PadDockTarget_t target = targets[slot];
		LeavePadDock();
		if(slot < 2 || slot == (steam ? 4 : 6) || target.item == panel->total)
		{
			gPadDockReturn = slot;
			gPadDockMenuSeen = 0;
			gPadDockMenuStart = GetTicks();
		}
		if(target.item == panel->total)
		{
			Reading_DockMenuActivate();
			return 2;
		}
		if(target.item < 0)
		{
			Reading_DockTapFeedback(slot);
			return 1;
		}
		panel->clickX = target.clickX;
		panel->clickY = target.clickY;
		if(!PortraitPanel_Decide(panel, target.item))
			gPadDockReturn = -1;
		return 1;
	}
	else
		return 1;
	int item = targets[gPadDockItem].item;
	gPadDockLast = gPadDockItem;
	gPadDockPanel = panel;
	gPadDockButton = item == panel->total ? -1 : item;
	PANEL_VT(panel)->setFocus(panel, gPadDockButton, 1);
	Reading_DockMenuPressed(item == panel->total);
	Present_RequestFull();
	if(getenv("BGI_PREVIEW_PRESENTATION"))
		fprintf(stderr, "mobile: dock focus slot=%d item=%d drawer=%d\n", gPadDockItem, item, Reading_DockStyle());
	return 1;
}

static void UpdatePadDock(uint32_t now)
{
	if(gPadDockItem < 0 && gPadDockReturn < 0)
		return;
	if(gPadDockMenuScope || ActionMenu_NativeGameplay())
	{
		if(gPadDockReturn >= 0)
			gPadDockMenuSeen = 1;
		LeavePadDock();
		return;
	}
	int steam, scripted;
	ButtonPanel_t* panel = PadDockPanel(&steam, &scripted);
	if(gPadDockItem >= 0)
	{
		if(!PortraitPanel_Active(panel))
			Reading_ClearPadDock();
	}
	else if(gPadDockMenuSeen && MobilePad_IsActive() && PortraitPanel_Active(panel))
		Reading_PadDock(PAD_DOCK);
	else if(!gPadDockMenuSeen && now - gPadDockMenuStart > 1200)
		gPadDockReturn = -1;
}

static DispObj_t* LandscapeDockAt(int* x, int* y)
{
	if(SettingsPanel_InPortrait() || !gGfx || !gGfx->comp || ActionMenu_NativeGameplay())
		return NULL;
	for(const ObjNode_t* node = gGfx->comp->objects; node; node = node->next)
	{
		DispObj_t* body = node->obj;
		DispObj_t* row = DialogueRow(body);
		if(!row || !body->vt->isVisible(body) || body->vt->sortKey(body) < Gfx_GetDrawLimit(gGfx))
			continue;
		int steam = SteamMessage((Window_t*)body);
		int left = steam ? STEAM_PORTRAIT_TOOLBAR_X : 286, top = steam ? STEAM_TOOLBAR_Y : 902;
		Window_t* dock = (Window_t*)row;
		if(*x < left || *x >= left + dock->w || *y < top || *y >= top + dock->h)
			return NULL;

		/* The HUD maps its dock to the authored resting coordinates. The
		 * script can still slide or offset its live hit regions underneath. */
		Rect_t bounds;
		row->vt->screenRect(row, &bounds);
		*x += bounds.l - left;
		*y += bounds.t - top;
		return row;
	}
	return NULL;
}

void Reading_LandscapeDockPoint(int* x, int* y)
{
	LandscapeDockAt(x, y);
}

int Reading_LandscapeDockTap(int x, int y)
{
	int tx = x, ty = y;
	DispObj_t* row = LandscapeDockAt(&tx, &ty);
	if(!row)
		return 0;
	int32_t point[] = {tx, ty}, offset[2];
	ButtonPanel_t* panel = DialogueToolbarPanel(row);
	int item = panel ? ButtonPanel_HitTestAt(panel, point, offset, 1) : -1;
	int decided = 0;
	if(item >= 0)
	{
		panel->clickX = offset[0];
		panel->clickY = offset[1];
		decided = PortraitPanel_Decide(panel, item);
		if(decided)
			Present_RequestFull();
	}
	if(getenv("BGI_PREVIEW_PRESENTATION"))
		fprintf(stderr, "mobile: landscape dock %d,%d -> %d,%d item=%d active=%d decision=%d\n",
			x, y, tx, ty, item, PortraitPanel_Active(panel), decided);
	return 1;
}

int Reading_OptionsDialogueReady(DispObj_t* body)
{
	DispObj_t* row = DialogueRow(body);
	return DialogueToolbarPanel(row) && row->vt->isVisible(row) &&
		!DispObj_EffectiveLevel(row) && !DispObj_EffectiveLevel(body) && !gWindowsLevel;
}

static const Bmp_t* AuthoredDialogue(uint32_t* serial, DispObj_t** window, MobileViewport_t* source)
{
	if((!gMobileReading && !gMobileJapanese) || !gGfx || !gGfx->back.pixels ||
		gGfx->back.bpp != 4 || gGfx->scaledMem)
		return NULL;
	static uint32_t transparent;
	static const Bmp_t sceneOnly = {(uint8_t*)&transparent, 4, 1, 1, PM_ARGB32, 4};
	int hasDialogue = gStoryPresentation;
	int reader = Reading_GetPrefs().readerMode;
	Rect_t band;
	Gfx_GetScreenRect(gGfx, &band);
	for(const ObjNode_t* node = gGfx->comp->objects; node; node = node->next)
	{
		DispObj_t* body = node->obj;
		DispObj_t* row = DialogueRow(body);
		if(!row || FullReader_IsNativePage((Window_t*)body))
			continue;
		hasDialogue = 1;
		if(reader)
			*window = body;
		if(!gWindowsShown || !body->vt->isVisible(body) || body->vt->sortKey(body) < Gfx_GetDrawLimit(gGfx) ||
			!Compositor_CanBand(gGfx->comp))
			continue;
		Rect_t bodyRect;
		body->vt->screenRect(body, &bodyRect);
		if(bodyRect.t < (band.t + band.b) / 2 || bodyRect.t > band.b)
			continue;
		int width = bodyRect.r - bodyRect.l + 1;
		MobileViewport_t from, toolbar;
		int hasToolbar = Reading_DialogueToolbar(width, &from, &toolbar);
		/* Keep a strip of backdrop between Steam's rounded message plate
		 * and the separate control row. Move the plate without squashing it. */
		int lift = width == 1204 && hasToolbar ? BGI_MAX(0, bodyRect.b + 18 - toolbar.y) : 0;
		int extra = hasToolbar ? 86 : 0;
		band.t = bodyRect.t - lift - extra;
		band.l = bodyRect.l;
		band.r = bodyRect.r;
		int height = band.b - band.t + 1;
		if(gDialogue.w != width || gDialogue.h != height || !gDialogue.pixels)
		{
			Bmp_Free(&gDialogue);
			if(!Bmp_Alloc(&gDialogue, width, height, PM_ARGB32))
				return NULL;
		}
		Bmp_Clear(&gDialogue, NULL);
		int separateInk = gMobileReading && !reader && HudLayout_Custom(1) && FullReader_HasDialogue((Window_t*)body);
		if(!hasToolbar || !PaintDialogueBody((Window_t*)body, &band, toolbar.y, extra, separateInk))
		{
			separateInk = 0;
			PaintDialogueWindow(&gDialogue, body, lift ? &bodyRect : &band);
		}
		if(SettingsPanel_ReturnActive())
		{
			ButtonPanel_t* p = DialogueToolbarPanel(row);
			if(p)
				PANEL_VT(p)->setFocus(p, -1, 0);
		}
		int showDock = PaintDialogueToolbar(row, &band, width);
		*window = body;
		*source = (MobileViewport_t){band.l, band.t, width, height};
		*serial = ++gDialogueSerial;
		int sample = gSamplingHud || (showDock && Reading_OptionsDialogueReady(body) && HudLayout_SampleDue(1));
		if(hasToolbar && (sample || HudLayout_Custom(1)))
		{
			Bmp_t plate = gDialogue;
			plate.h = BGI_MIN(plate.h, toolbar.y - band.t - 14);
			const Bmp_t* dock = showDock ? &gToolbar : NULL;
			if(sample)
			{
				const Bmp_t* sampleDock = CaptureHudDock(row, width == 1204, 1);
				if(separateInk)
				{
					Bmp_t ink = {0};
					if(Bmp_Alloc(&ink, plate.w, plate.h, PM_ARGB32))
					{
						Bmp_Clear(&ink, NULL);
						Reading_DrawCustomDialogue((Window_t*)body, &ink,
							(MobileViewport_t){0, 0, plate.w, plate.h}, (MobileViewport_t){0}, width == 1204, 1, 1);
					}
					HudLayout_Sample(Reading_Artwork(body), &plate, &ink, sampleDock, 1, width == 1204);
					Bmp_Free(&ink);
				}
				else
					HudLayout_Sample(Reading_Artwork(body), &plate, NULL, sampleDock, 1, width == 1204);
			}
			if(HudLayout_Custom(1))
			{
				const Bmp_t* custom = HudLayout_Compose((Window_t*)body, &plate, dock, width == 1204, 1, separateInk, source);
				if(custom)
					return custom;
			}
		}
		if(reader)
		{
			*source = (MobileViewport_t){0};
			return &sceneOnly;
		}
		if(showDock)
			HudLayout_PaintDockFocus(&gDialogue,
				(MobileViewport_t){toolbar.x - band.l, toolbar.y - band.t, toolbar.width, toolbar.height},
				width == 1204, 1);
		return &gDialogue;
	}
	/* A fade or a hidden message group still belongs to the same portrait scene.
	 * An empty source leaves the original frame intact and disables panel hits. */
	if(!hasDialogue)
		return NULL;
	*serial = ++gDialogueSerial;
	return &sceneOnly;
}

static int LandscapeDialogueHasInk(const Window_t* window)
{
	return gMobileReading && !gReadingPrefs.readerMode && window->frame.pixels &&
		!window->subCount && window->layerOrder[0] == 0 && FullReader_HasDialogue(window);
}

static int PaintProjectedDock(DispObj_t* row, int steam)
{
	MobileViewport_t size, shown;
	Reading_DialogueToolbar(steam ? 1204 : 1280, &size, &shown);
	if(!ResizeDialogueSurface(&gLandscapeDock, size.width, size.height))
		return 0;
	/* Project the same authored faces in every orientation and reader. */
	int drawer = Reading_DockStyle() != READING_DOCK_CLASSIC || Reading_LeftHandControls();
	if(gWindowsShown && (row->vt->isVisible(row) || drawer))
		return PaintDockRow(&gLandscapeDock, (Window_t*)row, steam, 0);
	Bmp_Clear(&gLandscapeDock, NULL);
	return 1;
}

static DispObj_t* ChoiceDialogue(void)
{
	for(const ObjNode_t* node = gGfx->comp->objects; node; node = node->next)
	{
		DispObj_t* body = node->obj;
		DispObj_t* row = DialogueRow(body);
		if(row && row->vt->isVisible(row) && row->vt->sortKey(row) >= Gfx_GetDrawLimit(gGfx))
			return body;
	}
	return NULL;
}

int Reading_ChoiceDockHit(MobileViewport_t source, int x, int y, int activate)
{
	if(!HudLayout_GameDockPoint(source, &x, &y))
		return -1;
	if(HudLayout_DrawerHit(x, y))
	{
		if(activate)
		{
			Reading_DockTapFeedback(HudLayout_SteamSource(source) ? 7 : 9);
			HudLayout_DrawerButton(x, y, 1);
			HudLayout_DrawerButton(x, y, 0);
		}
		return 0;
	}
	int steam = HudLayout_SteamSource(source);
	int authoredX = steam ? STEAM_PORTRAIT_TOOLBAR_X : FVHD_DOCK_X;
	int authoredY = steam ? STEAM_TOOLBAR_Y : FVHD_DOCK_Y;
	int slot = (x - authoredX) / (steam ? STEAM_BUTTON_STEP : FVHD_DOCK_STEP);
	MapDockMenu(steam, &x, &y);
	if(Reading_DockMenuHit(x, y))
	{
		if(activate)
		{
			Reading_DockMenuActivate();
			Window_SimulateClick(2);
		}
		return 1;
	}

	DispObj_t* row = DialogueRow(ChoiceDialogue());
	ButtonPanel_t* panel = DialogueToolbarPanel(row);
	if(!panel)
		return -1;
	Rect_t bounds;
	DispObj_ScreenRect(row, &bounds);
	const int32_t point[] = {bounds.l + x - authoredX, bounds.t + y - authoredY};
	int32_t offset[2];
	int item = ButtonPanel_HitTestAt(panel, point, offset, 1);
	if(item < 0)
		return -1;
	if(activate)
	{
		panel->clickX = offset[0];
		panel->clickY = offset[1];
		if(PortraitPanel_Decide(panel, item))
			Reading_DockTapFeedback(slot);
	}
	return 2 + BGI_MAX(0, slot);
}

static const Bmp_t* ChoiceHud(const Bmp_t* plate, int portrait, MobileViewport_t* source, uint32_t* menuSerial)
{
	DispObj_t* body = ChoiceDialogue();
	DispObj_t* row = DialogueRow(body);
	int steam = !RouteChoice_IsFvhd();
	int scripted = body && FullReader_IsNativePage((Window_t*)body);
	const Bmp_t* dock = row && PaintProjectedDock(row, steam) ? &gLandscapeDock : NULL;
	MobileViewport_t hit;
	const Bmp_t* hud = HudLayout_ComposeChoices(plate, dock, steam, portrait, scripted, source, &hit);
	if(hud && plate)
		RouteChoice_Viewport(*source, hit, dock != NULL, menuSerial);
	return hud;
}

static const Bmp_t* AuthoredPage(uint32_t* serial, DispObj_t** window, MobileViewport_t* source, int portrait)
{
	if(!gGfx || !gGfx->back.pixels || gGfx->scaledMem || !Compositor_CanBand(gGfx->comp))
		return NULL;
	for(const ObjNode_t* node = gGfx->comp->objects; node; node = node->next)
	{
		DispObj_t* body = node->obj;
		if(body->vt != &Window_Vtbl || !FullReader_IsNativePage((Window_t*)body) ||
			!body->vt->isVisible(body) || body->vt->sortKey(body) < Gfx_GetDrawLimit(gGfx))
			continue;
		DispObj_t* row = DialogueRow(body);
		int steam = SteamMessage((Window_t*)body);
		if(!row || !PaintProjectedDock(row, steam))
			return NULL;
		const Window_t* message = (Window_t*)body;
		if(gSamplingHud || HudLayout_SampleDue(portrait))
			HudLayout_SampleReader(Reading_Artwork(body), CaptureHudDock(row, steam, portrait),
				portrait, steam);
		*window = body;
		*serial = ++gDialogueSerial;
		return HudLayout_Compose(message, NULL, &gLandscapeDock, steam, portrait, 0, source);
	}
	return NULL;
}

static void PaintUncapturedLandscapeDialogue(const Window_t* window, const Rect_t* bounds)
{
	Rect_t speaker;
	if(!Reading_SpeakerName(window, &speaker) ||
		!ResizeDialogueSurface(&gDialogueBody, window->w, window->h))
	{
		PaintDialogueWindow(&gLandscapeBody, (DispObj_t*)&window->obj, bounds);
		return;
	}
	Bmp_CopyRect(&gDialogueBody, &window->comp);
	if(RemoveAuthoredSpeaker(&gDialogueBody, window, &speaker))
	{
		Bmp_t ink, restored = {0};
		int y, scale = 2;
		ReadingSpeaker_t name;
		int captured = Reading_PortraitSpeakerInk(window, &ink, &y, &name);
		if(!captured && SavedSpeakerInk(window, speaker, &restored))
		{
			ink = restored;
			y = speaker.t;
			scale *= MOBILE_SPEAKER_SIZE / AUTHORED_SPEAKER_SIZE;
		}
		if(restored.pixels || captured)
		{
			int left = BGI_MIN(92, BGI_MAX(64, window->textArea.l));
			StampDialogueSpeaker(&gDialogueBody, &ink, captured ? &name : NULL, scale, 3, left, y, window->w - 2 * left,
				DialogueBodyTop(window, 0) - SPEAKER_BODY_GAP);
		}
		Bmp_Free(&restored);
	}
	int level = 256 - (256 - DispObj_EffectiveLevel((DispObj_t*)&window->obj)) * (256 - gWindowsLevel) / 256;
	Bmp_BlitEffect(&gLandscapeBody, &gDialogueBody, DispObj_GetEffect((DispObj_t*)&window->obj), level);
}

static const Bmp_t* LandscapeDialogue(uint32_t* serial, DispObj_t** window, MobileViewport_t* source)
{
	if(!gGfx || !gGfx->back.pixels || gGfx->scaledMem || !gWindowsShown || !Compositor_CanBand(gGfx->comp))
		return NULL;
	for(const ObjNode_t* node = gGfx->comp->objects; node; node = node->next)
	{
		DispObj_t* body = node->obj;
		DispObj_t* row = DialogueRow(body);
		if(!row || FullReader_IsNativePage((Window_t*)body) || !body->vt->isVisible(body) ||
			body->vt->sortKey(body) < Gfx_GetDrawLimit(gGfx))
			continue;
		Rect_t bodyRect;
		body->vt->screenRect(body, &bodyRect);
		int w = bodyRect.r - bodyRect.l + 1;
		int steam = w == 1204;
		if(!ResizeDialogueSurface(&gLandscapeBody, w, bodyRect.b - bodyRect.t + 1) ||
			!PaintProjectedDock(row, steam))
			return NULL;
		Bmp_Clear(&gLandscapeBody, NULL);
		const Window_t* message = (Window_t*)body;
		int separateInk = LandscapeDialogueHasInk(message);
		if(separateInk)
		{
			int level = 256 - (256 - DispObj_EffectiveLevel(body)) * (256 - gWindowsLevel) / 256;
			if(message->frameVisible && ResizeDialogueSurface(&gDialogueBody, message->w, message->h))
			{
				Bmp_CopyRect(&gDialogueBody, &message->frame);
				Rect_t speaker;
				if(Reading_SpeakerName(message, &speaker))
					RemoveAuthoredSpeaker(&gDialogueBody, message, &speaker);
				Bmp_BlitEffect(&gLandscapeBody, &gDialogueBody, DispObj_GetEffect(body), level);
			}
		}
		else
			PaintUncapturedLandscapeDialogue(message, &bodyRect);
		if(gSamplingHud || HudLayout_SampleDue(0))
		{
			Bmp_t ink = {0};
			if(separateInk && Bmp_Alloc(&ink, gLandscapeBody.w, gLandscapeBody.h, PM_ARGB32))
			{
				Bmp_Clear(&ink, NULL);
				Reading_DrawCustomDialogue(message, &ink, (MobileViewport_t){0, 0, ink.w, ink.h},
					(MobileViewport_t){0}, steam, 0, 1);
			}
			HudLayout_Sample(Reading_Artwork(body), &gLandscapeBody, &ink,
				CaptureHudDock(row, steam, 0), 0, steam);
			Bmp_Free(&ink);
		}
		*window = body;
		*serial = ++gDialogueSerial;
		return HudLayout_Compose(message, &gLandscapeBody, &gLandscapeDock, steam, 0, separateInk, source);
	}
	return NULL;
}

const char* Reading_ReaderSpeaker(const Window_t* window)
{
	Rect_t ink;
	return Reading_SpeakerName(window, &ink) ? gReaderSpeaker.name : "";
}

int Reading_HudInGame(void)
{
	if(!gGfx)
		return 0;
	for(const ObjNode_t* node = gGfx->comp->objects; node; node = node->next)
		if(DialogueRow(node->obj) && node->obj->vt->isVisible(node->obj))
			return 1;
	return 0;
}

void Reading_CaptureHudSample(void)
{
	uint32_t serial = 0;
	DispObj_t* owner = NULL;
	MobileViewport_t source = {0};
	gSamplingHud = 1;
	int portrait = SettingsPanel_InPortrait();
	if(!AuthoredPage(&serial, &owner, &source, portrait))
	{
		if(portrait)
			AuthoredDialogue(&serial, &owner, &source);
		else
			LandscapeDialogue(&serial, &owner, &source);
	}
	gSamplingHud = 0;
}

static const Bmp_t* CurrentPanel(uint32_t* serial, DispObj_t** window, uint32_t* menuSerial, MobileViewport_t* source)
{
	*menuSerial = 0;
	*window = NULL;
	if(source)
		*source = (MobileViewport_t){0};
	int portrait = source && SettingsPanel_InPortrait();
	const Bmp_t* menu = ConfirmationPanel_Bitmap(serial, window);
	if(menu)
	{
		*menuSerial = ConfirmationPanel_Identity();
		const Bmp_t* composed = source ? SavePanel_Confirmation(menu, ConfirmationPanel_Opacity(*window), serial) : NULL;
		if(composed)
		{
			*menuSerial |= CONFIRMATION_SAVE_GRID_FLAG;
			*window = NULL;
			menu = composed;
		}
		else if(portrait && (composed = ConfirmationPanel_Compose(menu, ConfirmationPanel_Opacity(*window), *serial)))
		{
			*serial |= CONFIRMATION_GAMEPLAY_FLAG;
			*menuSerial |= CONFIRMATION_GAMEPLAY_FLAG;
			*window = NULL;
			menu = composed;
		}
		return menu;
	}
	if(!menu && !portrait && (menu = SettingsPanel_OrientationBitmap(serial)))
	{
		*menuSerial = SettingsPanel_OrientationIdentity(*serial);
		return menu;
	}
	if(!menu && portrait && (menu = SettingsPanel_Bitmap(serial, menuSerial)))
		return menu;
	if(!menu && source && (menu = SavePanel_Bitmap(serial, menuSerial)))
		return menu;
	if(!menu && portrait && (menu = BacklogPanel_Bitmap(serial, menuSerial)))
		return menu;
	if(!menu && (menu = ChapterPanel_Bitmap(serial, menuSerial)))
		return menu;
	if(!menu && (menu = ActionMenu_Bitmap(serial, window, menuSerial)))
		return menu;
	if(!menu && (menu = ExtrasPanel_Bitmap(serial, window, menuSerial)))
		return menu;
	if(menu)
	{
		*menuSerial = *serial;
		return menu;
	}
	menu = KeyConfigPanel_Bitmap(serial, menuSerial);
	if(menu)
		return menu;
	if(ActionMenu_NativeGameplay())
		return portrait ? ActionMenu_GameplayPortrait(serial, window, source) : NULL;
	menu = RouteChoice_Bitmap(serial, window, menuSerial);
	if(menu)
	{
		if(gChoiceHandoff)
			gChoiceHandoffUntil = GetTicks() + CHOICE_DOCK_HANDOFF_MS;
		const Bmp_t* hud = source ? ChoiceHud(menu, portrait, source, menuSerial) : NULL;
		if(hud)
		{
			*serial = ++gDialogueSerial;
			return hud;
		}
		return menu;
	}
	/* Keep the projected dock while the choice has closed and the script
	 * is still preparing its next dialogue window. */
	int bridge = gChoiceHandoff && source && !gMoviePlaying && gWindowsShown &&
		(int32_t)(gChoiceHandoffUntil - GetTicks()) > 0;
	gChoiceHandoff = 0;
	if(source && (gMobileReading || gMobileJapanese))
		menu = AuthoredPage(serial, window, source, portrait);
	if(!menu)
		menu = portrait ? AuthoredDialogue(serial, window, source) :
			source && (gMobileReading || gMobileJapanese) ? LandscapeDialogue(serial, window, source) : NULL;
	if(bridge && (!menu || !source->width))
	{
		DispObj_t* body = ChoiceDialogue();
		if(body)
		{
			gChoiceHandoff = 1;
			const Bmp_t* hud = ChoiceHud(NULL, portrait, source, menuSerial);
			if(hud)
			{
				*window = body;
				*menuSerial = ROUTE_CHOICE_SERIAL;
				*serial = ++gDialogueSerial;
				if(!gChoiceBridgeDrawn && getenv("BGI_PREVIEW_PRESENTATION"))
					fprintf(stderr, "mobile: retaining route choice dock during handoff\n");
				gChoiceBridgeDrawn = 1;
				return hud;
			}
			gChoiceHandoff = 0;
		}
	}
	return menu;
}

void Reading_TitleViewport(MobileViewport_t output, MobileViewport_t safe)
{
	if(output.width != gTitleOutput.width || output.height != gTitleOutput.height)
		EndTitleTransition();
	gTitleOutput = output;
	gTitleSafe = safe;
}

int Reading_TitleOwns(uint32_t screen)
{
	return gTitleScreen == screen || gTitleTo == screen || (gTitleTo && gTitleFrom == screen);
}

static int TitleScreenMatches(uint32_t serial, uint32_t screen)
{
	if(screen == PORTRAIT_COVER_TITLE_SERIAL)
		return PortraitPanel_IsCoverTitle(serial);
	if(screen == PORTRAIT_SETTINGS_SERIAL)
		return (PortraitPanel_IsSettings(serial) || PortraitPanel_IsLandscapeSettings(serial)) &&
			(!gSaveTransferTransition || SaveTransferPage_Active());
	if(screen == EXTRAS_PANEL_SERIAL)
		return PortraitPanel_IsExtras(serial);
	return screen == PORTRAIT_SAVE_SERIAL && PortraitPanel_IsSaveGrid(serial);
}

static void OpenImportMenuFromDock(void)
{
	int returning = SaveTransferLoad_WantsReturn();
	if((!returning && !SaveTransferLoad_WantsOpen()) || !SettingsPanel_LoadImportCanOpen() || ActionMenu_NativeGameplay())
		return;
	int steam, scripted;
	ButtonPanel_t* panel = PadDockPanel(&steam, &scripted);
	if(!PortraitPanel_Active(panel))
		return;
	Rect_t row;
	DispObj_ScreenRect(&panel->win->obj, &row);
	for(int i = 0; i < panel->total; ++i)
	{
		const PanelInfo_t* item = &panel->buttons[i];
		int slot = returning ? (steam ? 4 : 6) : 1;
		if(!DockButtonAvailable(item) || DockButtonSlot(item, &row, steam) != slot)
			continue;
		Rect_t bounds;
		DispObj_ScreenRect(item->virt, &bounds);
		panel->clickX = (bounds.r - bounds.l + 1) / 2;
		panel->clickY = (bounds.b - bounds.t + 1) / 2;
		if(PortraitPanel_Decide(panel, i))
		{
			if(returning)
				SaveTransferLoad_Returning();
			else
				SaveTransferLoad_Opening();
			Present_RequestFull();
		}
		return;
	}
}

void Reading_UpdateTitleTransition(uint32_t now)
{
	FullReader_Update(now);
	UpdatePadDock(now);
	OpenImportMenuFromDock();
	SavePanel_Update(now);
	BacklogPanel_Update(now);
	ChapterPanel_Update(now);
	ExtrasPanel_Update(now);
	ConfirmationPanel_UpdatePointer(now);
	int held = atomic_load(&gDockTouchSlot) - 1;
	if(held != gDockHoldSlot)
	{
		gDockHoldSlot = held;
		gDockHoldAt = now;
	}
	int count = gDockArtEdition == 1 ? 6 : FVHD_DOCK_BUTTONS;
	int canHover = held >= 0 && (held >= count || (gDockAvailable & (1u << held)) ||
		atomic_load(&gDockFeedbackOnlySlot) == held + 1);
	int hovered = canHover && now - gDockHoldAt >= PANEL_TOUCH_HOVER_MS ? held : -1;
	if(hovered >= 0 && hovered != gDockHoverSlot)
		TouchFeedback_Haptic(TOUCH_HAPTIC_HOLD);
	uint32_t until = atomic_load(&gDockTapUntil);
	int tapped = until && (int32_t)(until - now) > 0 ? atomic_load(&gDockTapSlot) - 1 : -1;
	int press = MobilePad_ConfirmHeld() && gPadDockPanel && gPadDockItem == count;
	int state = press ? DOCK_ACTIVATE : atomic_load(&gMorePressed) ? DOCK_HOVER : DOCK_REST;
	if(state != gMenuDockState || hovered != gDockHoverSlot || tapped != gDockPaintedTap)
	{
		gMenuDockState = state;
		gDockHoverSlot = hovered;
		gDockPaintedTap = tapped;
		Present_RequestFull();
	}
	if(gTitleTo && (int32_t)(now - gTitleFadeNext) >= 0)
	{
		gTitleFadeNext = now + (Reading_MenuAnimationsEnabled() ? 16 : 100);
		Present_RequestFull();
	}
}

/* Compose each title or menu using its production viewport placement. */
static int ComposeTitleTransition(Bmp_t* frame, const Bmp_t* panel, uint32_t menu, DispObj_t* owner)
{
	MobileViewport_t safe = {
		gTitleSafe.x * frame->w / gTitleOutput.width, gTitleSafe.y * frame->h / gTitleOutput.height,
		gTitleSafe.width * frame->w / gTitleOutput.width, gTitleSafe.height * frame->h / gTitleOutput.height
	};
	MobileViewport_t screen = {0, 0, frame->w, frame->h};
	int full = PortraitPanel_IsCoverTitle(menu) || PortraitPanel_IsSettings(menu) ||
		PortraitPanel_IsLandscapeFullBleed(menu);
	if(full && panel->w == frame->w && panel->h == frame->h && panel->mode == frame->mode)
	{
		Bmp_CopyRect(frame, panel);
		return 1;
	}
	const Bmp_t* art = full ? panel : Reading_Artwork(owner);
	ReadingLayout_t layout;
	if(!art || !PortraitPanel_Layout(&layout, menu, full ? screen : safe,
		art->w, art->h, panel->w, panel->h, safe.width / 36))
		return 0;
	Bmp_Clear(frame, NULL);
	MobileViewport_t pic = layout.picture, box = layout.panel;
	return (!pic.width || PortraitPanel_Stamp(frame, art, pic.x, pic.y, pic.width, pic.height)) &&
		PortraitPanel_Stamp(frame, panel, box.x, box.y, box.width, box.height);
}

static int PrepareTitleTransition(void)
{
	if(gTitleTo || gTitleOutput.width <= 0 || gTitleOutput.height <= 0)
		return 0;
	int width = 720, height = BGI_MIN(2340, (int)((int64_t)width * gTitleOutput.height / gTitleOutput.width));
	MobileViewport_t safe;
	int wideWidth = MobileViewport_LandscapeCanvas(gTitleOutput, gTitleSafe, &safe);
	if(wideWidth)
	{
		width = wideWidth;
		height = 960;
	}
	if(Bmp_Alloc(&gTitleTransitionSource, width, height, PM_RGB32) &&
		Bmp_Alloc(&gTitleTransitionFrame, width, height, PM_RGB32))
		return 1;
	EndTitleTransition();
	return 0;
}

void Reading_TitleReturnFromGameplay(void)
{
	uint32_t serial;
	DispObj_t* owner = NULL;
	MobileViewport_t source = {0};
	const Bmp_t* menu = ActionMenu_GameplayPortrait(&serial, &owner, &source);
	if(!menu || !PrepareTitleTransition())
		return;
	/* The engine replaces the scene before the portrait overlay is removed.
	 * Fade one composed surface while the authored title is being rebuilt. */
	PortraitPanel_ComposeUnderlay(&gTitleTransitionSource, menu, owner, 0, source);
	gTitleFrom = gTitleScreen = 0;
	gTitleTo = PORTRAIT_COVER_TITLE_SERIAL;
	gTitleFadeStart = gTitleFadeNext = GetTicks();
	gTitleFadeIn = gTitleFadeBlack = 0;
	gTitleReturningFromGameplay = 1;
	Present_RequestFull();
	if(getenv("BGI_PREVIEW_PRESENTATION"))
		fprintf(stderr, "mobile: fading portrait gameplay menu and scene to title\n");
}

void Reading_StoryReplay(int active)
{
	Reading_ClearPadDock();
	FullReader_Reset();
	gReaderSpeaker.name[0] = 0;
	gStoryPresentation = active;
	gChoiceHandoff = 0;
	gStoryCameraSource = (MobileViewport_t){0};
	HudLayout_CloseDrawer();
}

void Reading_TitleOpening(void)
{
	Reading_StoryReplay(0);
	/* Reserve the cover surface before the script publishes its controls. */
	if(!PrepareTitleTransition())
		return;
	Bmp_Clear(&gTitleTransitionSource, NULL);
	gTitleFrom = gTitleScreen = 0;
	gTitleTo = PORTRAIT_COVER_TITLE_SERIAL;
	gTitleFadeStart = GetTicks() - TITLE_FADE_MS;
	gTitleFadeNext = GetTicks();
	gTitleFadeIn = gTitleFadeBlack = 0;
}

static int BeginMenuTransition(ButtonPanel_t* panel, int button, uint32_t from, uint32_t to,
	const Bmp_t* artwork, int saveTransfer)
{
	if(gTitleOutput.width <= 0 || gTitleOutput.height <= 0 ||
		(!saveTransfer && from != PORTRAIT_COVER_TITLE_SERIAL && !Reading_TitleOwns(from)))
		return PortraitPanel_Decide(panel, button);
	if(gTitleTo)
		return 0;
	uint32_t serial, menu = from;
	DispObj_t* owner = NULL;
	MobileViewport_t source;
	if(!artwork)
	{
		artwork = CurrentPanel(&serial, &owner, &menu, &source);
		if(!artwork || !TitleScreenMatches(menu, from))
			return PortraitPanel_Decide(panel, button);
	}
	if(!PrepareTitleTransition())
		return PortraitPanel_Decide(panel, button);
	if(!ComposeTitleTransition(&gTitleTransitionSource, artwork, menu, owner))
	{
		EndTitleTransition();
		return PortraitPanel_Decide(panel, button);
	}
	gTitleWindowSlot = panel->win->obj.slotId;
	if(to)
		gTitleCrossfade = Bmp_Alloc(&gTitleTransitionTarget, gTitleTransitionSource.w, gTitleTransitionSource.h, PM_RGB32);
	if(saveTransfer && !gTitleCrossfade)
	{
		EndTitleTransition();
		return PortraitPanel_Decide(panel, button);
	}
	int titleOwned = !saveTransfer || gTitleScreen == from;
	if(!PortraitPanel_Decide(panel, button))
	{
		EndTitleTransition();
		return 0;
	}
	gSaveTransferTransition = saveTransfer;
	gTitleFrom = from;
	gTitleTo = to ? to : TITLE_LEAVING;
	gTitleScreen = titleOwned && to != PORTRAIT_COVER_TITLE_SERIAL ? to : 0;
	/* Start and FVHD's bonus both enter the story compositor. */
	if(!to && (button == 0 || button == 10))
		gStoryPresentation = 1;
	gTitleFadeStart = gTitleFadeNext = GetTicks();
	gTitleFadeIn = gTitleFadeBlack = 0;
	return 1;
}

int Reading_TitleTransition(ButtonPanel_t* panel, int button, uint32_t from, uint32_t to, const Bmp_t* artwork)
{
	return BeginMenuTransition(panel, button, from, to, artwork, 0);
}

int Reading_SaveTransferTransition(ButtonPanel_t* panel, int button, int returning)
{
	/* The original scripts still close and open their own menus. Hold the
	 * composed screen until the final destination is available. */
	uint32_t from = returning ? PORTRAIT_SAVE_SERIAL : PORTRAIT_SETTINGS_SERIAL;
	uint32_t to = returning ? PORTRAIT_SETTINGS_SERIAL : PORTRAIT_SAVE_SERIAL;
	return BeginMenuTransition(panel, button, from, to, NULL, 1);
}

int Reading_SaveTransferTransitionActive(void) { return gSaveTransferTransition; }

static int DepartingTitleVisible(void)
{
	if(!gGfx || !gWindowsShown)
		return 0;
	for(const ObjNode_t* node = gGfx->comp->objects; node; node = node->next)
	{
		DispObj_t* object = node->obj;
		if(object->vt == &Window_Vtbl && object->slotId == gTitleWindowSlot)
			return object->vt->isVisible(object) && object->vt->sortKey(object) >= Gfx_GetDrawLimit(gGfx);
	}
	return 0;
}

const Bmp_t* Reading_Panel(uint32_t* serial, DispObj_t** window, uint32_t* menuSerial, MobileViewport_t* source)
{
	if(HudLayout_Active())
	{
		uint32_t settingsMenu = 0;
		const Bmp_t* settings = SettingsPanel_InPortrait() ? SettingsPanel_Bitmap(serial, &settingsMenu) :
			SettingsPanel_OrientationBitmap(&settingsMenu);
		const Bmp_t* editor = HudLayout_Editor(settings, settingsMenu, serial, menuSerial);
		if(editor)
		{
			*window = NULL;
			if(source)
				*source = (MobileViewport_t){0};
			return editor;
		}
	}
	const Bmp_t* panel = CurrentPanel(serial, window, menuSerial, source);
	if(panel && *menuSerial && !PortraitPanel_IsRouteChoice(*menuSerial))
		gChoiceHandoff = 0;
	if(panel && source && (!*menuSerial || PortraitPanel_IsRouteChoice(*menuSerial)) && !ActionMenu_NativeGameplay() &&
		(!gTitleTo || gTitleTo == TITLE_LEAVING))
	{
		BacklogPanel_RememberScene(*source);
		if(source->width)
		{
			/* Loading a save can enter gameplay without a title Start action. */
			gStoryPresentation = 1;
			gStoryCameraSource = *source;
		}
	}
	if(panel && PortraitPanel_IsConfirmation(*menuSerial) && !gSaveTransferTransition)
		return panel;
	if(source && !gTitleTo)
	{
		const Bmp_t* slotTransition = SavePanel_Transition(panel, *window, *menuSerial, *source, serial, menuSerial);
		if(slotTransition)
		{
			*window = NULL;
			*source = (MobileViewport_t){0};
			return slotTransition;
		}
		const Bmp_t* closing = SettingsPanel_ReturnBitmap(panel, *window, *menuSerial, *source, serial);
		if(closing)
		{
			*window = NULL;
			*menuSerial = SettingsPanel_InPortrait() ? PORTRAIT_SETTINGS_SERIAL :
				LANDSCAPE_ORIENTATION_SERIAL | LANDSCAPE_SETTINGS_LIST | LANDSCAPE_SETTINGS_FULL_BLEED;
			*source = (MobileViewport_t){0};
			return closing;
		}
	}
	if(!gTitleTo && gTitleScreen == PORTRAIT_SAVE_SERIAL && source && source->width)
		gTitleScreen = 0;
	if(!gTitleTo || !source)
		return panel;
	uint32_t now = GetTicks(), elapsed = now - gTitleFadeStart;
	/* A menu handoff can outlive the authored tween while the destination
	 * allocates its sheet and decodes assets. Keep the old layout during
	 * that wait, and let a started crossfade finish. */
	uint32_t timeout = gSaveTransferTransition ? SAVE_TRANSFER_MENU_WAIT_MS :
		gTitleCrossfade ? TITLE_MENU_WAIT_MS : TITLE_FADE_TIMEOUT_MS;
	if(!gTitleFadeIn && elapsed >= timeout)
	{
		gTitleScreen = 0;
		EndTitleTransition();
		return panel;
	}
	if(!Reading_MenuAnimationsEnabled())
	{
		/* Keep the previous composition inert until the next screen is ready. */
		int ready = gTitleTo == TITLE_LEAVING ? !DepartingTitleVisible() :
			panel && TitleScreenMatches(*menuSerial, gTitleTo);
		if(ready)
		{
			EndTitleTransition();
			return panel;
		}
		*serial = PORTRAIT_COVER_TITLE_SERIAL | 0x08000000u | (gTitleFadeSerial & 0x07ffffffu);
		*menuSerial = PORTRAIT_COVER_TITLE_SERIAL;
		*window = NULL;
		*source = (MobileViewport_t){0};
		return &gTitleTransitionSource;
	}
	if(gTitleCrossfade)
	{
		if(!gTitleFadeIn && panel && TitleScreenMatches(*menuSerial, gTitleTo) &&
			ComposeTitleTransition(&gTitleTransitionTarget, panel, *menuSerial, *window))
		{
			gTitleFadeIn = 1;
			gTitleFadeInStart = now;
			if(getenv("BGI_PREVIEW_PRESENTATION"))
				fprintf(stderr, "mobile: title crossfade ready %08x to %08x\n", gTitleFrom, gTitleTo);
		}
		uint32_t fade = gTitleFadeIn ? now - gTitleFadeInStart : 0;
		int duration = TITLE_MENU_FADE_MS;
		if(fade >= (uint32_t)duration)
		{
			EndTitleTransition();
			return panel;
		}
		Blit_Copy(&gTitleTransitionFrame, &gTitleTransitionSource);
		if(fade)
			Blit_Blend(&gTitleTransitionFrame, &gTitleTransitionTarget, 256 - (int)fade * 256 / duration);
		*serial = PORTRAIT_COVER_TITLE_SERIAL | 0x08000000u | (++gTitleFadeSerial & 0x07ffffffu);
		*menuSerial = PORTRAIT_COVER_TITLE_SERIAL;
		*window = NULL;
		*source = (MobileViewport_t){0};
		return &gTitleTransitionFrame;
	}
	int darkness = 256;
	uint32_t fadeOut = gTitleReturningFromGameplay ? TITLE_GAMEPLAY_FADE_MS : TITLE_FADE_MS;
	if(elapsed < fadeOut)
		darkness = (int)elapsed * 256 / fadeOut;
	else if(!gTitleFadeBlack)
	{
		gTitleFadeBlack = 1;
		if(getenv("BGI_PREVIEW_PRESENTATION"))
			fprintf(stderr, "mobile: title transition %08x to %08x black\n", gTitleFrom, gTitleTo);
	}
	else if(gTitleTo == TITLE_LEAVING)
	{
		if(!DepartingTitleVisible())
		{
			EndTitleTransition();
			return panel;
		}
	}
	else if(gTitleFadeIn || (panel && TitleScreenMatches(*menuSerial, gTitleTo)))
	{
		if(!gTitleFadeIn && ComposeTitleTransition(&gTitleTransitionSource, panel, *menuSerial, *window))
		{
			gTitleFadeIn = 1;
			gTitleFadeInStart = now;
		}
		if(gTitleFadeIn)
		{
			uint32_t fade = now - gTitleFadeInStart;
			if(fade >= TITLE_FADE_MS)
			{
				EndTitleTransition();
				return panel;
			}
			darkness = 256 - (int)fade * 256 / TITLE_FADE_MS;
		}
	}
	Blit_Dim(&gTitleTransitionFrame, &gTitleTransitionSource, darkness);
	*serial = PORTRAIT_COVER_TITLE_SERIAL | 0x08000000u | (++gTitleFadeSerial & 0x07ffffffu);
	/* A separate texture serial and inert cover identity keep taps away from
	 * both menus until the new screen is fully visible. */
	*menuSerial = PORTRAIT_COVER_TITLE_SERIAL;
	*window = NULL;
	*source = (MobileViewport_t){0};
	return &gTitleTransitionFrame;
}

MobileViewport_t Reading_StoryPicture(MobileViewport_t safe, int width, int height, int gap)
{
	if(!gStoryPresentation || !gStoryCameraSource.width || (!gMobileReading && !gMobileJapanese))
		return (MobileViewport_t){0};
	int portrait = safe.width < safe.height;
	MobileViewport_t source = gStoryCameraSource;
	ReadingLayout_t reading;
	if(HudLayout_Source(source) || (!portrait && HudLayout_Custom(0)))
	{
		/* The source identifies the HUD profile even when the story's text
		 * window has already hidden for a native overlay. Rebuild against
		 * the current safe area, so a rotation uses the proper profile. */
		int scripted = HudLayout_ScriptedSource(source);
		if(!portrait || scripted || HudLayout_Custom(1))
		{
			int steam = HudLayout_SteamSource(source) || source.width == 1204;
			int reader = scripted ? 2 : Reading_GetPrefs().readerMode != 0;
			MobileViewport_t canvas = HudLayout_Canvas(safe, portrait);
			source = (MobileViewport_t){steam ? -2 : -1, (portrait ? -1 : -2) - 2 * reader, canvas.width, canvas.height};
			if(HudLayout_GameLayout(&reading, safe, source, gap))
				return reading.picture;
		}
	}
	if(portrait && Reading_AuthoredLayout(&reading, safe, width, height, 1, 1, gap))
		return reading.picture;
	return MobileViewport_Fit(width, height, safe);
}

static int ReadingSceneActive(void)
{
	if((!gMobileReading && !gMobileJapanese) || !gGfx || gGfx->scaledMem ||
		(!gReadingPrefs.sceneDim && !gReadingPrefs.characterSpritesOff))
		return 0;
	if(gReadingPrefs.characterSpritesOff || gStoryPresentation)
		return 1;
	for(const ObjNode_t* n = gGfx->comp->objects; n; n = n->next)
		if(DialogueRow(n->obj))
			return 1;
	return 0;
}

static void PaintReadingScene(const ScreenBmp_t* target, const Rect_t* clip,
	const DispObj_t* body, const DispObj_t* dock, uint32_t lastKey)
{
	Compositor_PaintReading(gGfx->comp, target, clip, body, dock,
		gReadingPrefs.sceneDim * 160 / (READING_VISUAL_STEPS - 1), gReadingPrefs.characterSpritesOff, lastKey);
}

const Bmp_t* Reading_PresentationFrame(const Bmp_t* native)
{
	int scene = ReadingSceneActive();
	int logPad = BacklogPanel_NativePadReady();
	if((!scene && !logPad) || !native->pixels)
		return native;
	if(!gVisualFrame.bmp.pixels || gVisualFrame.bmp.w != native->w ||
		gVisualFrame.bmp.h != native->h || gVisualFrame.bmp.mode != native->mode)
	{
		Bmp_Free(&gVisualFrame.bmp);
		if(!Bmp_Alloc(&gVisualFrame.bmp, native->w, native->h, native->mode))
			return native;
		Rect_FromBmp(&gVisualFrame.screen, &gVisualFrame.bmp);
	}
	if(scene)
		PaintReadingScene(&gVisualFrame, &gVisualFrame.screen, NULL, NULL, UINT32_MAX);
	else
		Bmp_CopyRect(&gVisualFrame.bmp, native);
	if(logPad)
		BacklogPanel_DrawNativePad(&gVisualFrame.bmp);
	return &gVisualFrame.bmp;
}

void Reading_SceneSnapshot(const Bmp_t* target, int priority)
{
	if(!ReadingSceneActive())
	{
		Compositor_Snapshot(gGfx->comp, target, priority);
		return;
	}
	ScreenBmp_t frame = {.bmp = *target};
	Rect_FromBmp(&frame.screen, target);
	PaintReadingScene(&frame, &frame.screen, NULL, NULL, ((uint32_t)priority << 20) | 0xfffffu);
}

void Reading_FilterMenuSnapshot(int bitmap)
{
	Bmp_t snap;
	if(!gReadingPrefs.characterSpritesOff || !ReadingSceneActive() ||
		!BmpMgr_GetInfo(gGfxBmpMgr, &snap, bitmap) || !snap.pixels)
		return;
	ScreenBmp_t frame = {.bmp = snap};
	Rect_FromBmp(&frame.screen, &snap);
	Compositor_PaintReading(gGfx->comp, &frame, &frame.screen, NULL, NULL, 0, 1, UINT32_MAX);
}

static int RepaintReadingArea(DispObj_t* area, const DispObj_t* message, const DispObj_t* status, Rect_t* rect)
{
	DispObj_ScreenRect(area, rect);
	if(!Rect_Clip(rect, &gArtwork.screen))
		return 0;
	Bmp_Fill(&gArtwork.bmp, rect, 0);
	if(ReadingSceneActive())
		PaintReadingScene(&gArtwork, rect, message, status, UINT32_MAX);
	else
		Compositor_PaintWithout(gGfx->comp, &gArtwork, rect, message, status);
	return 1;
}

const Bmp_t* Reading_Artwork(DispObj_t* window)
{
	const Bmp_t* back = &gGfx->back;
	const Bmp_t* menuFrame = ActionMenu_Frame(window);
	Rect_t below;
	if(!back->pixels || gGfx->scaledMem)
		return NULL;
	if(menuFrame)
		return menuFrame;
	const Bmp_t* extrasFrame = ExtrasPanel_Frame(window);
	if(extrasFrame)
		return extrasFrame;
	back = Reading_PresentationFrame(back);
	if(!window)
		return back;
	if(!gArtwork.bmp.pixels || gArtwork.bmp.w != back->w || gArtwork.bmp.h != back->h || gArtwork.bmp.mode != back->mode)
	{
		Bmp_Free(&gArtwork.bmp);
		if(!Bmp_AllocScreen(&gArtwork.bmp, back->w, back->h, 0))
			return NULL;
		Rect_FromBmp(&gArtwork.screen, &gArtwork.bmp);
	}
	Bmp_Blit(&gArtwork.bmp, 0, 0, back, 0, 0);
	DispObj_t* status = DialogueRow(window);
	if(RouteChoice_OwnsWindow(window))
	{
		DispObj_t* body = ChoiceDialogue();
		DispObj_t* dock = DialogueRow(body);
		if(dock)
			status = RouteChoice_IsFvhd() || FullReader_UsesPage() ? body->owner : dock;
		/* Compose the scene in one pass without the authored choice plate
		 * or the dock that was projected into the customizable HUD. */
		if(ReadingSceneActive())
			PaintReadingScene(&gArtwork, &gArtwork.screen, window, status, UINT32_MAX);
		else
		{
			Bmp_Clear(&gArtwork.bmp, NULL);
			Compositor_PaintWithout(gGfx->comp, &gArtwork, &gArtwork.screen, window, status);
		}
		return &gArtwork.bmp;
	}
	if(status)
		RepaintReadingArea(status, window, status, &below);
	int dim = ConfirmationPanel_Opacity(window) / 2;
	if(RepaintReadingArea(window, window, status, &below) && dim)
	{
		Bmp_t scene = gArtwork.bmp;
		Bmp_Crop(&scene, &below);
		Blit_Dim(&scene, &scene, dim);
	}
	return &gArtwork.bmp;
}

static uint32_t ScenePixel(const Bmp_t* artwork, int x, int y)
{
	const uint8_t* pixel = artwork->pixels + (size_t)y * artwork->pitch + x * artwork->bpp;
	if(artwork->mode == PM_RGB16)
	{
		unsigned packed = pixel[0] | (unsigned)pixel[1] << 8;
		return (((packed >> 10) & 31) * 255 / 31 << 16) |
			(((packed >> 5) & 31) * 255 / 31 << 8) | ((packed & 31) * 255 / 31);
	}
	return (uint32_t)pixel[2] << 16 | (uint32_t)pixel[1] << 8 | pixel[0];
}

static int SceneRowPeak(const Bmp_t* artwork, int y)
{
	int peak = 0;
	for(int i = 0; i < 32; ++i)
	{
		uint32_t pixel = ScenePixel(artwork, (2 * i + 1) * artwork->w / 64, y);
		peak = BGI_MAX(peak, (int)BGI_MAX(pixel >> 16, BGI_MAX((pixel >> 8) & 255, pixel & 255)));
	}
	return peak;
}

static int SceneEdgeAttenuated(const Bmp_t* artwork, int y, int inside)
{
	int compared = 0, dimmed = 0;
	for(int i = 0; i < 32; ++i)
	{
		int x = (2 * i + 1) * artwork->w / 64;
		uint32_t edge = ScenePixel(artwork, x, y), reference = ScenePixel(artwork, x, inside);
		int level = (edge >> 16) + ((edge >> 8) & 255) + (edge & 255);
		int normal = (reference >> 16) + ((reference >> 8) & 255) + (reference & 255);
		if(normal < 64)
			continue;
		++compared;
		dimmed += level * 5 < normal * 4;
	}
	return compared >= 12 && dimmed * 8 >= compared * 7;
}

static int SceneClearEdge(const Bmp_t* artwork, int outer, int direction, int limit)
{
	int reference = outer + direction * limit;
	int first = 0;
	/* Bilinear scaling can weaken the outermost row of an otherwise dark seam. */
	for(int i = 0; i < limit; ++i)
	{
		int y = outer + direction * i;
		if(SceneRowPeak(artwork, y) <= 3 || SceneEdgeAttenuated(artwork, y, reference))
			first = i + 1;
		else if(first || i >= 2)
			return first && SceneRowPeak(artwork, y) >= 24 ? y : outer;
	}
	return outer;
}

const Bmp_t* Reading_SceneArtwork(const Bmp_t* artwork)
{
	if(!artwork || !artwork->pixels || artwork->h < 100)
		return artwork;
	/* Desktop scenes can have black or partially dimmed edge pixels. Only
	 * extend narrow strips with a consistent brightness drop across the scene. */
	int limit = artwork->h * 3 / 200;
	int top = SceneClearEdge(artwork, 0, 1, limit);
	int bottom = SceneClearEdge(artwork, artwork->h - 1, -1, limit);
	return SceneEdges_RepairFrame(&gSeamlessArtwork, artwork, top, bottom,
		gReadingPrefs.backdrop == READING_BACKDROP_SOFT);
}

static uint32_t MixBackdropColor(uint32_t from, uint32_t to, int weight)
{
	uint32_t color = 0xff000000u;
	for(int shift = 0; shift < 24; shift += 8)
	{
		unsigned a = (from >> shift) & 255, b = (to >> shift) & 255;
		color |= ((a * (256 - weight) + b * weight + 128) >> 8) << shift;
	}
	return color;
}

static void CarryWhiteFade(const Bmp_t* artwork, uint32_t* colors, int bottom)
{
	enum { GRID = READING_BACKDROP_GRID, SAMPLES = 12 };
	uint32_t edge[GRID];
	unsigned red = 0, green = 0, blue = 0;
	int y = bottom ? artwork->h - 1 : 0;
	for(int tile = 0; tile < GRID; ++tile)
	{
		unsigned r = 0, g = 0, b = 0;
		for(int i = 0; i < SAMPLES; ++i)
		{
			int x = (2 * (tile * SAMPLES + i) + 1) * artwork->w / (2 * GRID * SAMPLES);
			uint32_t pixel = ScenePixel(artwork, x, y);
			r += pixel >> 16;
			g += (pixel >> 8) & 255;
			b += pixel & 255;
		}
		edge[tile] = 0xff000000u | ((r / SAMPLES) << 16) | ((g / SAMPLES) << 8) | (b / SAMPLES);
		red += r;
		green += g;
		blue += b;
	}
	int darkest = BGI_MIN(red, BGI_MIN(green, blue)) / (GRID * SAMPLES);
	int range = BGI_MAX(red, BGI_MAX(green, blue)) / (GRID * SAMPLES) - darkest;
	int brightness = BGI_MIN(256, BGI_MAX(0, darkest - 168) * 256 / 44);
	int neutrality = BGI_MIN(256, BGI_MAX(0, 51 - range) * 256 / 20);
	int weight = brightness * neutrality / 256;
	if(!weight)
		return;
	/* Continue the color from each actual edge segment into its margin.
	 * Ease toward white farther from the artwork. */
	int outer = bottom ? (GRID - 1) * GRID : 0;
	int inner = bottom ? outer - GRID : GRID;
	/* The scene meets the lower inner row near its center. Keep that
	 * join matched and let the farther margin wash out more fully. */
	int falloff = bottom ? 196 : 20;
	for(int tile = 0; tile < GRID; ++tile)
	{
		uint32_t tint = MixBackdropColor(edge[tile], 0xffffffffu, falloff);
		colors[outer + tile] = MixBackdropColor(colors[outer + tile], tint, weight);
		colors[inner + tile] = MixBackdropColor(colors[inner + tile], edge[tile], weight);
	}
}

static void SampleBackdrop(const Bmp_t* artwork, uint32_t colors[READING_BACKDROP_GRID * READING_BACKDROP_GRID],
	int video)
{
	enum { GRID = READING_BACKDROP_GRID, SAMPLES = 8 };
	/* Share the coarse scene colors without reproducing characters or text in the margins. */
	int brightestTile = 0;
	for(int y = 0; y < GRID; ++y)
	{
		int dim = 82 - 14 * y / (GRID - 1);
		for(int x = 0; x < GRID; ++x)
		{
			unsigned red = 0, green = 0, blue = 0;
			for(int sy = 0; sy < SAMPLES; ++sy)
			{
				int row = (2 * (y * SAMPLES + sy) + 1) * artwork->h / (2 * GRID * SAMPLES);
				for(int sx = 0; sx < SAMPLES; ++sx)
				{
					int column = (2 * (x * SAMPLES + sx) + 1) * artwork->w / (2 * GRID * SAMPLES);
					uint32_t pixel = ScenePixel(artwork, column, row);
					red += pixel >> 16;
					green += (pixel >> 8) & 255;
					blue += pixel & 255;
				}
			}
			const unsigned divisor = SAMPLES * SAMPLES * 100;
			int brightness = BGI_MAX(red, BGI_MAX(green, blue));
			brightestTile = BGI_MAX(brightestTile, brightness);
			colors[y * GRID + x] = 0xff000000u | ((red * dim / divisor) << 16) |
				((green * dim / divisor) << 8) | (blue * dim / divisor);
		}
	}
	/* The sampled frame already includes the authored fade. Preserve its
	 * remaining light all the way to black. Only suppress decoder noise
	 * on video frames whose brightest tile is essentially already black. */
	if(video && brightestTile <= 3 * SAMPLES * SAMPLES)
	{
		for(int i = 0; i < GRID * GRID; ++i)
			colors[i] = 0xff000000u;
		return;
	}
	CarryWhiteFade(artwork, colors, 0);
	CarryWhiteFade(artwork, colors, 1);
}

static int UsesBackdrop(const Bmp_t* artwork)
{
	return artwork && artwork->pixels &&
		artwork->w > 0 && artwork->h > 0 &&
		(artwork->mode == PM_RGB16 || artwork->mode == PM_RGB32 || artwork->mode == PM_ARGB32);
}

const Bmp_t* Reading_SoftBackdrop(const Bmp_t* artwork)
{
	enum { GRID = READING_BACKDROP_GRID, SIDE = 64 };
	static uint32_t pixels[SIDE * SIDE];
	static const Bmp_t backdrop = {(uint8_t*)pixels, SIDE * 4, SIDE, SIDE, PM_ARGB32, 4};
	if(!UsesBackdrop(artwork))
		return NULL;
	uint32_t palette[GRID * GRID];
	SampleBackdrop(artwork, palette, 0);
	/* Resolve the small palette in software so a native frame handoff
	 * cannot expose the individual color cells as full-screen blocks. */
	int coords[SIDE];
	for(int i = 0; i < SIDE; ++i)
		coords[i] = BGI_MAX(0, BGI_MIN((GRID - 1) * 256 - 1,
			(2 * i + 1) * GRID * 128 / SIDE - 128));
	for(int y = 0; y < SIDE; ++y)
	{
		int row = coords[y] / 256, fy = coords[y] % 256;
		for(int x = 0; x < SIDE; ++x)
		{
			int col = coords[x] / 256, fx = coords[x] % 256;
			uint32_t a = MixBackdropColor(palette[row * GRID + col], palette[row * GRID + col + 1], fx);
			uint32_t b = MixBackdropColor(palette[(row + 1) * GRID + col], palette[(row + 1) * GRID + col + 1], fx);
			pixels[y * SIDE + x] = MixBackdropColor(a, b, fy);
		}
	}
	return &backdrop;
}

static uint32_t BackdropAverage(const int sums[][3], int row, int radius, int height)
{
	int first = BGI_MAX(0, row - radius);
	int last = BGI_MIN(height, row + radius + 1);
	uint32_t pixel = 0xff000000u;
	for(int c = 0; c < 3; ++c)
		pixel |= (uint32_t)((sums[last][c] - sums[first][c]) / (last - first)) << (8 * c);
	return pixel;
}

const Bmp_t* Reading_SceneBackdrop(const Bmp_t* artwork, MobileViewport_t output, MobileViewport_t picture)
{
	if(atomic_load(&gBackdropPreference) != READING_BACKDROP_SOFT)
		return NULL;
	if(output.width <= output.height)
		return Reading_SoftBackdrop(artwork);
	if(!UsesBackdrop(artwork) || picture.width <= 0 || picture.height <= 0)
		return NULL;

	enum { SIDE = READING_LANDSCAPE_BACKDROP_SIDE, GRID = READING_BACKDROP_GRID };
	static uint32_t pixels[SIDE * SIDE];
	static const Bmp_t backdrop = {(uint8_t*)pixels, SIDE * 4, SIDE, SIDE, PM_ARGB32, 4};
	int left = (picture.x - output.x) * SIDE / output.width;
	int right = (picture.x + picture.width - output.x) * SIDE / output.width;
	int top = (picture.y - output.y) * SIDE / output.height;
	int height = BGI_MAX(1, picture.height * SIDE / output.height);
	left = BGI_MAX(0, BGI_MIN(SIDE, left));
	right = BGI_MAX(left, BGI_MIN(SIDE, right));
	if(!left && right == SIDE && top <= 0 && height >= SIDE)
		return NULL;

	/* Retain detail only at the join. Let it dissipate at its natural
	 * spatial scale into the same sampled palette as the portrait bars. */
	uint32_t palette[GRID * GRID];
	SampleBackdrop(artwork, palette, 0);
	int blend[SIDE], radius[SIDE], rows[SIDE];
	for(int d = 0; d < SIDE; ++d)
	{
		int t = BGI_MIN(256, d * 256 / 21);
		blend[d] = t * t * (768 - 2 * t) / 65536;
		radius[d] = d ? (2 * d + 1) * output.width / output.height : 0;
		rows[d] = BGI_MAX(0, BGI_MIN(artwork->h - 1, ((2 * (d - top) + 1) * artwork->h) / (2 * height)));
	}
	int sums[2][SIDE + 1][3] = {0};
	for(int side = 0; side < 2; ++side)
	{
		int edge = side ? artwork->w - 1 : 0;
		for(int y = 0; y < SIDE; ++y)
		{
			uint32_t color = ScenePixel(artwork, edge, rows[y]);
			for(int c = 0; c < 3; ++c)
				sums[side][y + 1][c] = sums[side][y][c] + ((color >> (8 * c)) & 255);
		}
	}
	for(int y = 0; y < SIDE; ++y)
	{
		uint32_t* dest = pixels + y * SIDE;
		uint32_t seam[] = {ScenePixel(artwork, 0, rows[y]) | 0xff000000u,
			ScenePixel(artwork, artwork->w - 1, rows[y]) | 0xff000000u};
		int position = BGI_MAX(0, BGI_MIN((GRID - 1) * 256 - 1,
			(rows[y] * GRID * 256) / artwork->h - 128));
		int tile = position / 256;
		for(int side = 0; side < 2; ++side)
		{
			int span = side ? SIDE - right : left;
			int column = side ? GRID - 1 : 0;
			uint32_t wash = MixBackdropColor(palette[tile * GRID + column],
				palette[(tile + 1) * GRID + column], position % 256);
			int neighbor = side ? column - 1 : 1;
			uint32_t outer = MixBackdropColor(palette[tile * GRID + neighbor],
				palette[(tile + 1) * GRID + neighbor], position % 256);
			for(int d = 0; d < span; ++d)
			{
				uint32_t value = MixBackdropColor(wash, outer, 56 * d / span);
				if(blend[d] < 256)
				{
					int smooth = BGI_MAX(7, radius[d]);
					uint32_t narrow = BackdropAverage(sums[side], y, smooth / 2, SIDE);
					uint32_t wide = BackdropAverage(sums[side], y, smooth, SIDE);
					value = MixBackdropColor(MixBackdropColor(narrow, wide, 144), value, blend[d]);
				}
				dest[side ? right + d : left - 1 - d] = value;
			}
		}
		/* Extend the same colors under the feathered picture edges. */
		uint32_t edges[] = {left ? dest[left - 1] : seam[0], right < SIDE ? dest[right] : seam[1]};
		/* The space above and below the picture can expose this band.
		 * Interpolate between the joins across the whole width. */
		int span = BGI_MAX(1, right - left - 1);
		for(int x = left; x < right; ++x)
		{
			int weight = (x - left) * 256 / span;
			dest[x] = MixBackdropColor(edges[0], edges[1], weight);
		}
	}
	return &backdrop;
}

const Bmp_t* Reading_FeatherLandscapeEdges(const Bmp_t* artwork, const Bmp_t* backdrop,
	MobileViewport_t output, MobileViewport_t picture)
{
	if(!artwork || !backdrop || artwork->bpp != 4)
		return artwork;
	if(output.width <= output.height)
		return SceneEdges_FeatherVertical(&gFeatheredScene, artwork, backdrop, output, picture);
	int left = picture.x - output.x;
	int right = left + picture.width;
	const Bmp_t* vertical = SceneEdges_FeatherVertical(&gFeatheredScene, artwork, backdrop, output, picture);
	if(left <= 0 && right >= output.width)
		return vertical;
	if(!gFeatheredScene.pixels || gFeatheredScene.w != artwork->w || gFeatheredScene.h != artwork->h ||
		gFeatheredScene.mode != artwork->mode)
	{
		Bmp_Free(&gFeatheredScene);
		if(!Bmp_Alloc(&gFeatheredScene, artwork->w, artwork->h, artwork->mode))
			return artwork;
	}
	if(vertical != &gFeatheredScene)
		Bmp_CopyRect(&gFeatheredScene, artwork);

	int fade = BGI_MAX(1, artwork->w / 58);
	int x[] = {left * backdrop->w / output.width, right * backdrop->w / output.width - 1};
	for(int y = 0; y < artwork->h; ++y)
	{
		int64_t displayY = (int64_t)(picture.y - output.y) * artwork->h + (int64_t)y * picture.height;
		int sample = (int)(displayY * backdrop->h * 256 / ((int64_t)output.height * artwork->h)) - 128;
		sample = BGI_MAX(0, BGI_MIN((backdrop->h - 1) * 256, sample));
		int row = sample / 256, next = BGI_MIN(row + 1, backdrop->h - 1);
		uint32_t* line = (uint32_t*)(gFeatheredScene.pixels + y * gFeatheredScene.pitch);
		for(int side = 0; side < 2; ++side)
		{
			if(side ? right >= output.width : left <= 0)
				continue;
			int column = BGI_MAX(0, BGI_MIN(backdrop->w - 1, x[side]));
			uint32_t color = MixBackdropColor(ScenePixel(backdrop, column, row),
				ScenePixel(backdrop, column, next), sample % 256);
			for(int d = 0; d < fade; ++d)
			{
				int columnInScene = side ? artwork->w - 1 - d : d;
				int t = d * 256 / fade;
				int amount = t * t * (768 - 2 * t) / 65536;
				line[columnInScene] = MixBackdropColor(color, line[columnInScene], amount);
			}
		}
	}
	return &gFeatheredScene;
}

const Bmp_t* Reading_NativeSceneArtwork(void)
{
	if((!gMobileReading && !gMobileJapanese) || !gGfx || !gGfx->comp || gGfx->scaledMem ||
		gReadingPrefs.backdrop != READING_BACKDROP_SOFT)
		return NULL;
	if(gStoryPresentation)
		return Reading_SceneArtwork(Reading_PresentationFrame(&gGfx->back));
	for(const ObjNode_t* node = gGfx->comp->objects; node; node = node->next)
		if(DialogueRow(node->obj))
			return Reading_SceneArtwork(Reading_PresentationFrame(&gGfx->back));
	return NULL;
}

const Bmp_t* Reading_NativeBackdrop(MobileViewport_t output, MobileViewport_t picture)
{
	if(!gGfx)
		return NULL;
	DispObj_t* menu = output.width > output.height ? ActionMenu_GameplayWindow() : NULL;
	if(!menu)
		return Reading_SceneBackdrop(Reading_PresentationFrame(&gGfx->back), output, picture);
	const Bmp_t* backdrop = Reading_SceneBackdrop(Reading_SceneArtwork(Reading_Artwork(menu)), output, picture);
	if(!backdrop)
		return NULL;
	const Bmp_t* frame = &((Window_t*)menu)->frame;
	if(frame->pixels && frame->mode == PM_ARGB32)
	{
		const uint8_t* shade = frame->pixels + (frame->h / 2) * frame->pitch + (frame->w - 1) * 4;
		Bmp_t dimmed = *backdrop;
		int alpha = shade[3] * (256 - DispObj_EffectiveLevel(menu)) * (256 - gWindowsLevel) / 65536;
		Blit_TintKeepAlpha(&dimmed, &dimmed, ScenePixel(frame, frame->w - 1, frame->h / 2), alpha);
	}
	return backdrop;
}

int Reading_MovieBackdrop(const Bmp_t* artwork, uint32_t colors[READING_BACKDROP_GRID * READING_BACKDROP_GRID])
{
	if(Reading_LowPowerEnabled() || atomic_load(&gBackdropPreference) != READING_BACKDROP_SOFT || !UsesBackdrop(artwork))
		return 0;
	SampleBackdrop(artwork, colors, 1);
	return 1;
}
