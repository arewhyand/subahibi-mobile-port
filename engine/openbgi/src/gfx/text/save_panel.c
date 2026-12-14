/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/display.h"
#include "bgi/file.h"
#include "bgi/gfx.h"
#include "bgi/gfx/bmpmgr.h"
#include "bgi/gfx/bmpops.h"
#include "bgi/gfx/gfxmgr.h"
#include "bgi/gfx/launch_resume.h"
#include "bgi/gfx/portrait_panel.h"
#include "bgi/gfx/save_transfer_page.h"
#include "bgi/gfx/reading.h"
#include "bgi/gfx/save_progress_line.h"
#include "bgi/gfx/text.h"
#include "bgi/gfx/touch_feedback.h"
#include "bgi/gfx/window.h"
#include "bgi/panel.h"
#include "bgi/mobile_scroll.h"
#include "bgi/engine.h"
#include "bgi/sys.h"
#include "bgi/strutil.h"
#include "bgi/vm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SLOT_COUNT = 8, GRID_WIDTH = 720, GRID_MAX_HEIGHT = 2340, MAX_ACTIONS = 12 + SLOT_COUNT + 3 };
enum { DESKTOP_W = 1280, DESKTOP_H = 960 };
enum { DELETE_HOLD_MS = 750, DELETE_YES = 1, DELETE_NO = 2 };

static MobileViewport_t gGridOutput, gGridSafe;
static MobileViewport_t gGridCells[MAX_ACTIONS];
static int gGridLeftHand;
static MobileViewport_t gSaveDeleteFoot, gSaveLogoFoot;
static int gRetainedModal;
static Bmp_t gGridSheet, gGridChrome, gOtherChrome, gGridModal, gGridDatePlate;
static const char *gChromeArt, *gOtherChromeArt;
static Bmp_t gSlotThumbnail, gSlotDate, gSlotChapter, gSlotProgressLine;
static MobileViewport_t gGridPreview;
static int gGridPaintedFocus = -1, gGridPaintedPreview = -1, gSlotPreviewItem = -1;
static struct { int generation, font; char text[2][160]; } gChapterText[SLOT_COUNT];
static int ChapterIndex(int bitmap);
static MobileViewport_t gModalCell;
static uint32_t gModalSerial;
static int32_t gGridBitmaps[MAX_ACTIONS];
static int gGridReady, gGridViewportRedraw;
static const char* gGridArt;

static ButtonPanel_t* gSavePanel;
static uint32_t gSaveIdentity = PORTRAIT_SAVE_SERIAL, gSavePixels = PORTRAIT_SAVE_SERIAL;
enum { SAVE_SCROLL_UNIT = 1024, SAVE_SCROLL_MAX_SLOTS = 96 };
static MobileViewport_t gSaveList, gSaveTrack;
static int gImportRefreshPage;
static uint32_t gImportRefreshUntil;
static int gSaveScroll, gPaintedScroll = -1, gPaintedEdge, gSaveRow;
static int gSaveScrollDown, gSaveScrolling, gSaveThumbDrag, gSaveScrollAt, gSaveScrollLast;
static MobileScroll_t gSaveMomentum;
static uint32_t gSaveMomentumScope;
static int gSaveDownSlot = -1;
static uint32_t gSaveDownAt;
enum { SAVE_SCROLL_VIEW, SAVE_SCROLL_SELECT, SAVE_SCROLL_DELETE, SAVE_SCROLL_PREVIEW, SAVE_SCROLL_PAD, SAVE_SCROLL_REFRESH };
static int gSavePendingPage, gSavePendingSlot = -1, gSavePendingAction;
static uint32_t gSavePendingAt;
static struct { uint8_t header[16]; uint32_t size, modified[2]; } gScrollDeleteIdentity;
static uint32_t gSaveTrackUntil, gSaveTrackNext;
static int gSaveTrackAlpha, gPaintedTrackAlpha;
static char gScrollDate[SAVE_SCROLL_MAX_SLOTS][24];
static uint8_t gScrollDateReady[SAVE_SCROLL_MAX_SLOTS];
static int gPaintedPadActive, gPaintedPadFamily;
static int SaveScrollLimit(const ButtonPanel_t* panel);
static int SaveScrollSet(int position);
static MobileViewport_t NativeSaveCell(const ButtonPanel_t* panel, int i);
static int RequestSaveScrollPage(int page, int slot, int action);
static void UpdateSaveScroll(uint32_t now);
static int gSavePage;
static int gTraceReady;
static int gGridPressed = -1, gGridPointerFocus = -1;
static int gGridHold = -1, gGridClick = -1;
static int gPadSaveRow = -1;
static int gPadPageDelta;
/* Native Save/Load can replace the panel after answering a slot prompt. */
static int gChosenSlot = -1, gChosenWithPad;
static uint32_t gGridHoldAt;
static int gGridHoldHaptic;
static uint32_t gGridTapAt, gGridTapSerial;
static int gGridTapX, gGridTapY;
static int gDeleteCandidate = -1, gDeleteX, gDeleteY;
static struct
{
	char path[0x104];
	uint8_t header[16];
	uint32_t size, modified[2], pointerAt, pixels;
	int page, slot, overwrite, pressed, hover, focus, clicked, dirty, failed, holdHaptic;
	Bmp_t plate, painted, caption;
} gDelete;

static void ClearDeletePrompt(void)
{
	/* The renderer may have cached the composed prompt using the last
	 * grid texture number. Redraw the uncovered grid on dismissal. */
	if(gDelete.page)
		gGridReady = 0;
	Bmp_Free(&gDelete.plate);
	Bmp_Free(&gDelete.painted);
	Bmp_Free(&gDelete.caption);
	memset(&gDelete, 0, sizeof gDelete);
	gModalSerial = 0;
}

static void ResetGridPointer(void)
{
	gSaveMomentum.active = 0;
	gGridPressed = gGridPointerFocus = gGridHold = gGridClick = -1;
	gDeleteCandidate = gSlotPreviewItem = -1;
	if(!gSavePendingPage)
		gPadSaveRow = -1;
	gGridTapSerial = 0;
	gDelete.pressed = gDelete.hover = gDelete.focus = gDelete.clicked = 0;
	gDelete.dirty = 1;
}

enum { GRID_STILL, GRID_WAIT, GRID_BLEND, GRID_SWITCH_WAIT, GRID_SWITCH_BLEND, GRID_SWITCH_REVERT, GRID_REFRESH_WAIT };
enum { GRID_FADE_MS = 150, GRID_WAIT_MS = 1600, LOAD_WAIT_MS = 6000 };
static enum { GRID_TO_MENU, GRID_TO_GAME } gFadeDestination;
static Bmp_t gFadeBefore, gFadeAfter, gFadeFrame;
static uint32_t gFadeTime, gFadeNext, gFadePixels, gSwitchVisualAt, gRefreshIdentity;
static uint32_t gDepartingSaveGrid;
static int gFadePhase, gSwitchFrom, gSwitchPreview, gSwitchPresented, gRestoringStory, gLoadFadeStarted;
static int gRefreshingSlot = -1;
static const Window_t* gGridWindow;
static const Bmp_t* PaintGrid(ButtonPanel_t* panel);
static int PrepareSlotSwitch(ButtonPanel_t* panel);
static int OpenSlotPrompt(int button, int overwrite);
static int OccupiedSlot(const ButtonPanel_t* panel, int button);
static void FinishDeletePrompt(int choice);
static const Bmp_t* DeletePromptBitmap(uint32_t* serial);

static void BeginTransition(int toMenu)
{
	gFadeDestination = toMenu ? GRID_TO_MENU : GRID_TO_GAME;
	gFadePhase = GRID_WAIT;
	gFadeTime = gFadeNext = GetTicks();
	Present_RequestFull();
}

static void ResetTransition(void)
{
	Bmp_Free(&gFadeBefore);
	Bmp_Free(&gFadeAfter);
	Bmp_Free(&gFadeFrame);
	gFadePhase = GRID_STILL;
	gRestoringStory = gLoadFadeStarted = 0;
	gDepartingSaveGrid = 0;
}

static int TransitionSurfaces(void)
{
	if(gFadeBefore.pixels)
		return 1;
	if(gGridOutput.width <= 0 || gGridOutput.height <= 0)
		return 0;
	MobileViewport_t safe;
	int wide = MobileViewport_LandscapeCanvas(gGridOutput, gGridSafe, &safe);
	int height = wide ? DESKTOP_H : BGI_MIN(GRID_MAX_HEIGHT, (int)((int64_t)GRID_WIDTH * gGridOutput.height / gGridOutput.width));
	int width = wide ? wide : GRID_WIDTH;
	if(Bmp_Alloc(&gFadeBefore, width, height, PM_RGB32) &&
		Bmp_Alloc(&gFadeAfter, width, height, PM_RGB32) &&
		Bmp_Alloc(&gFadeFrame, width, height, PM_RGB32))
		return 1;
	ResetTransition();
	return 0;
}

static int SlotSwitchActive(void)
{
	return gFadePhase == GRID_SWITCH_WAIT || gFadePhase == GRID_SWITCH_BLEND;
}

static void TraceSlotSwitchStage(const char* stage)
{
	if(gFadePhase == GRID_SWITCH_WAIT && getenv("BGI_PREVIEW_PRESENTATION"))
		fprintf(stderr, "mobile: slot switch %s at %ums\n", stage, (unsigned)(GetTicks() - gFadeTime));
}

static void BeginSlotSwitch(void)
{
	if(!gGridReady || !gGridArt || !TransitionSurfaces())
		return;
	/* The previous frame may predate a quick press. Snapshot the
	 * authored highlight so the transition itself shows that feedback. */
	if(gGridPointerFocus >= 0 || gGridClick >= 0)
		PaintGrid(gSavePanel);
	Bmp_CopyRect(&gFadeBefore, &gGridSheet);
	gSwitchFrom = gGridArt[12];
	gFadeDestination = GRID_TO_MENU;
	gFadePhase = GRID_SWITCH_WAIT;
	gFadeTime = gFadeNext = GetTicks();
	gSwitchPreview = PrepareSlotSwitch(gSavePanel);
	gSwitchPresented = 0;
	gSwitchVisualAt = GetTicks();
	Present_RequestFull();
}

int SavePanel_SwitchFadeDuration(const Thread_t* thread, int duration)
{
	uint32_t offset;
	if(gFadePhase == GRID_SWITCH_WAIT && duration > 0 && Thread_SubahibiSaveMenuPages(thread, &offset) &&
		(offset == 0x22a || offset == 0x337 || offset == 0x63c))
	{
		/* The visible portrait crossfade replaces these desktop tweens. */
		if(getenv("BGI_PREVIEW_PRESENTATION"))
			fprintf(stderr, "mobile: bypassed hidden slot tween offset=%x duration=%dms\n", offset, duration);
		return 0;
	}
	return duration;
}

static void ClearSlotChrome(void)
{
	Bmp_Free(&gGridChrome);
	Bmp_Free(&gOtherChrome);
	gChromeArt = gOtherChromeArt = NULL;
}

static void SelectSlotChrome(const char* art)
{
	if(gChromeArt == art || (gChromeArt && art && strcmp(gChromeArt, art) == 0))
		return;
	if(gOtherChromeArt != art && (!gOtherChromeArt || !art || strcmp(gOtherChromeArt, art) != 0))
	{
		Bmp_Free(&gOtherChrome);
		gOtherChromeArt = art;
	}
	Bmp_t previous = gGridChrome;
	const char* previousArt = gChromeArt;
	gGridChrome = gOtherChrome;
	gChromeArt = gOtherChromeArt;
	gOtherChrome = previous;
	gOtherChromeArt = previousArt;
}

static void BeginSlotDeparture(void)
{
	if(!gGridReady || !gGridSheet.pixels || SlotSwitchActive() || gFadePhase == GRID_REFRESH_WAIT ||
		Reading_TitleOwns(PORTRAIT_COVER_TITLE_SERIAL) || Reading_SaveTransferTransitionActive() ||
		(gFadePhase != GRID_STILL && gFadeDestination == GRID_TO_GAME) || !TransitionSurfaces())
		return;
	Bmp_CopyRect(&gFadeBefore, &gGridSheet);
	gDepartingSaveGrid = gSaveIdentity;
	BeginTransition(0);
}

void SavePanel_BeginStoryLoad(void)
{
	if(gRestoringStory || !gGridArt || gGridArt[12] != '1' || !gGridSheet.pixels || !TransitionSurfaces())
		return;
	/* The confirmation owns its authored exit fade. The outgoing Load
	 * frame is the selected slot view underneath it, with its preview. */
	if(gSavePanel)
		PaintGrid(gSavePanel);
	Bmp_CopyRect(&gFadeBefore, &gGridSheet);
	gChosenSlot = -1;
	gPadPageDelta = 0;
	gDepartingSaveGrid = gSaveIdentity;
	BeginTransition(0);
	gRestoringStory = 1;
}

int SavePanel_Suppress(const Window_t* window)
{
	/* The mobile sheet owns these transitions. Keep the desktop
	 * window out of the scene while either screen's controls are built
	 * or cleared, including the first frame on the way in. */
	return window == gGridWindow && gGridOutput.width > 0;
}

void SavePanel_Prepare(const Window_t* window)
{
	if(!window || window->w != DESKTOP_W || window->h != DESKTOP_H)
		return;
	if(Reading_TitleOwns(PORTRAIT_SAVE_SERIAL))
	{
		/* The title transition provides the outgoing portrait frame. Mask
		 * the native window while it builds the destination slot grid. */
		gGridWindow = window;
		return;
	}
	if(!TransitionSurfaces())
		return;
	TraceSlotSwitchStage("native frame");
	if(gFadePhase == GRID_STILL)
	{
		uint32_t texture, menu;
		DispObj_t* owner;
		MobileViewport_t source;
		const Bmp_t* previous = Reading_Panel(&texture, &owner, &menu, &source);
		PortraitPanel_ComposeUnderlay(&gFadeBefore, previous, owner, menu, source);
	}
	gGridWindow = window;
	if(gFadePhase == GRID_STILL)
		BeginTransition(1);
	else if(gFadeDestination == GRID_TO_GAME && !gRestoringStory)
		gFadeDestination = GRID_TO_MENU;
}

void SavePanel_Release(const Window_t* window)
{
	if(window == gGridWindow)
		gGridWindow = NULL;
}

static void ReleaseSaveModal(void)
{
	if(!SlotSwitchActive())
		Bmp_Free(&gGridSheet);
	Bmp_Free(&gGridModal);
	Bmp_Free(&gSlotThumbnail);
	Bmp_Free(&gSlotDate);
	Bmp_Free(&gSlotChapter);
	Bmp_Free(&gSlotProgressLine);
	gRetainedModal = 0;
}

void SavePanel_Update(uint32_t now)
{
	if(gRetainedModal && !ConfirmationPanel_Closing())
	{
		if(gSavePanel)
			gRetainedModal = 0;
		else
			ReleaseSaveModal();
	}
	UpdateSaveScroll(now);
	if(gImportRefreshPage && (int32_t)(now - gImportRefreshUntil) >= 0)
		gImportRefreshPage = 0;
	if(gImportRefreshPage && gGridReady && SavePanel_Visible() && gFadePhase == GRID_STILL && !gSavePendingPage)
	{
		int current = gSavePanel->mobilePage;
		int target = gImportRefreshPage;
		if(RequestSaveScrollPage(target, -1, SAVE_SCROLL_REFRESH))
		{
			if(current != target)
				SaveScrollSet((target - 1) * SLOT_COUNT * SAVE_SCROLL_UNIT);
			gImportRefreshPage = 0;
		}
	}
	if(gSaveMomentum.active)
	{
		int edge = MobileScroll_EdgeOffset(&gSaveMomentum);
		if(!gGridReady || !SavePanel_Visible() || gFadePhase != GRID_STILL || gDelete.page ||
			gSaveMomentumScope != gSaveIdentity || !gSaveRow)
			gSaveMomentum.active = 0;
		int carried = MobileScroll_Step(&gSaveMomentum, now);
		if(carried && !SaveScrollSet(gSaveScroll + carried * SAVE_SCROLL_UNIT / gSaveRow))
			MobileScroll_HitEdge(&gSaveMomentum, now, gSaveList.height, carried, Reading_MenuAnimationsEnabled());
		if(edge != MobileScroll_EdgeOffset(&gSaveMomentum))
			Present_RequestFull();
	}
	if(!gGridHoldHaptic && (gGridHold >= 0 || gDeleteCandidate >= 0) &&
		SavePanel_Visible() && now - gGridHoldAt >= PANEL_TOUCH_HOVER_MS)
	{
		gGridHoldHaptic = 1;
		TouchFeedback_Haptic(TOUCH_HAPTIC_HOLD);
	}
	if(gDelete.hover && !gDelete.holdHaptic && SavePanel_Visible() &&
		now - gDelete.pointerAt >= PANEL_TOUCH_HOVER_MS)
	{
		gDelete.holdHaptic = 1;
		TouchFeedback_Haptic(TOUCH_HAPTIC_HOLD);
	}
	if(gDeleteCandidate >= 0 && now - gGridHoldAt >= DELETE_HOLD_MS)
	{
		int button = gDeleteCandidate;
		/* Consume the hold even if the save changed or the prompt could
		 * not allocate its artwork. Release must never load or overwrite. */
		gGridPressed = gDeleteCandidate = -1;
		OpenSlotPrompt(button, 0);
	}
	if(gDelete.hover && gDelete.focus != gDelete.hover && now - gDelete.pointerAt >= PANEL_TOUCH_HOVER_MS)
	{
		gDelete.focus = gDelete.hover;
		gDelete.dirty = 1;
		Present_RequestFull();
	}
	if(gDelete.clicked && now - gDelete.pointerAt >= PANEL_TOUCH_CLICK_MS)
		FinishDeletePrompt(gDelete.clicked);
	if(gGridHold >= 0 && gGridPointerFocus != gGridHold && now - gGridHoldAt >= PANEL_TOUCH_HOVER_MS)
	{
		gGridPointerFocus = gGridHold;
		Present_RequestFull();
	}
	if(gGridViewportRedraw)
	{
		gGridViewportRedraw = 0;
		Present_RequestFull();
	}
	if(gGridTapSerial && (int32_t)(now - gGridTapAt) >= 0)
	{
		uint32_t serial = gGridTapSerial;
		gGridTapSerial = 0;
		SavePanel_Tap(serial, gGridTapX, gGridTapY);
		gGridPointerFocus = -1;
		gGridClick = -1;
		Present_RequestFull();
	}
	if(gFadePhase != GRID_STILL && (int32_t)(now - gFadeNext) >= 0)
	{
		gFadeNext = now + (Reading_MenuAnimationsEnabled() ? 16 : 100);
		Present_RequestFull();
	}
}

static int StoryArtworkVisible(DispObj_t* owner)
{
	const Bmp_t* back = Reading_Artwork(owner);
	if(!back || !back->pixels || back->bpp != 4)
		return 0;
	/* Sample above the dialogue band. A ready dock on a black frame
	 * must not fade in before the restored scene. */
	int visible = 0;
	for(int y = 1; y <= 4; ++y)
	{
		const uint32_t* row = (const uint32_t*)(back->pixels + (y * back->h / 9) * back->pitch);
		for(int x = 1; x <= 7; ++x)
			visible += (row[x * back->w / 8] & 0x00e0e0e0u) != 0;
	}
	return visible >= 3;
}

const Bmp_t* SavePanel_Transition(const Bmp_t* next, DispObj_t* owner, uint32_t menu,
	MobileViewport_t source, uint32_t* pixels, uint32_t* identity)
{
	if(gFadePhase == GRID_STILL)
		return NULL;
	uint32_t now = GetTicks();
	int animate = Reading_MenuAnimationsEnabled();
	if(gRestoringStory && !gLoadFadeStarted)
	{
		gLoadFadeStarted = 1;
		gFadeTime = now;
		if(getenv("BGI_PREVIEW_PRESENTATION"))
			fprintf(stderr, "mobile: fading from load to black\n");
	}
	uint32_t elapsed = now - gFadeTime;
	int progress = animate ? BGI_MIN(elapsed, (uint32_t)GRID_FADE_MS) * 256 / GRID_FADE_MS : 256;
	int toMenu = gFadeDestination == GRID_TO_MENU;
	if(gFadePhase == GRID_REFRESH_WAIT)
	{
		if((next && PortraitPanel_IsSaveGrid(menu) && menu != gRefreshIdentity && gRefreshingSlot < 0) ||
			elapsed >= GRID_WAIT_MS)
		{
			if(gRefreshingSlot >= 0)
				gGridReady = 0;
			ResetTransition();
			return NULL;
		}
		Bmp_CopyRect(&gFadeFrame, &gFadeBefore);
	}
	else if(SlotSwitchActive())
	{
		int ready = next && PortraitPanel_IsSaveGrid(menu) && gGridArt && gGridArt[12] != gSwitchFrom;
		if(!animate && (ready || elapsed >= GRID_WAIT_MS))
		{
			ResetTransition();
			return NULL;
		}
		if(gFadePhase == GRID_SWITCH_WAIT && ready)
		{
			Bmp_CopyRect(&gFadeAfter, next);
			gFadePhase = GRID_SWITCH_BLEND;
			if(!gSwitchPreview)
				gSwitchVisualAt = now;
			if(getenv("BGI_PREVIEW_PRESENTATION"))
				fprintf(stderr, "mobile: slot switch native ready delay=%ums\n", (unsigned)elapsed);
		}
		if(!ready && elapsed >= GRID_WAIT_MS)
		{
			if(!gSwitchPresented)
			{
				ResetTransition();
				return NULL;
			}
			/* Ease back to the confirmed screen if the native script could
			 * not complete this switch. Slot input stays gated throughout. */
			Bmp_t attempted = gFadeAfter;
			gFadeAfter = gFadeBefore;
			gFadeBefore = attempted;
			gFadePhase = GRID_SWITCH_REVERT;
			gFadeTime = now;
			if(getenv("BGI_PREVIEW_PRESENTATION"))
				fprintf(stderr, "mobile: slot switch timed out; restoring previous screen\n");
		}
		Bmp_CopyRect(&gFadeFrame, &gFadeBefore);
		if(animate && gFadePhase != GRID_SWITCH_REVERT && (gSwitchPreview || gFadePhase == GRID_SWITCH_BLEND))
		{
			if(!gSwitchPresented && getenv("BGI_PREVIEW_PRESENTATION"))
				fprintf(stderr, "mobile: slot mode crossfade destination=%s delay=%ums\n",
					gSwitchFrom == '0' ? "load" : "save", (unsigned)elapsed);
			gSwitchPresented = 1;
			int blend = BGI_MIN(now - gSwitchVisualAt, (uint32_t)GRID_FADE_MS) * 256 / GRID_FADE_MS;
			if(blend == 256 && ready)
			{
				ResetTransition();
				return NULL;
			}
			Blit_Blend(&gFadeFrame, &gFadeAfter, 256 - blend);
		}
	}
	else
	{
		if(gFadePhase == GRID_WAIT)
		{
			uint32_t wait = gRestoringStory ? LOAD_WAIT_MS : GRID_WAIT_MS;
			int gameReady = gRestoringStory ? StoryArtworkVisible(owner) :
				next && Reading_OptionsDialogueReady(owner);
			int ready = toMenu ? next && PortraitPanel_IsSaveGrid(menu) :
				!gGridWindow && !menu && (gameReady ||
					(elapsed >= wait && (gRestoringStory || source.width)));
			if(ready && (!gRestoringStory || progress == 256))
			{
				if(!animate)
				{
					ResetTransition();
					return NULL;
				}
				if(toMenu)
					Bmp_CopyRect(&gFadeAfter, next);
				else
					PortraitPanel_ComposeUnderlay(&gFadeAfter, next, owner, menu, source);
				gFadePhase = GRID_BLEND;
				gFadeTime = now;
				progress = 0;
				if(getenv("BGI_PREVIEW_PRESENTATION"))
					fprintf(stderr, "mobile: slot crossfade destination=%s\n", toMenu ? "slots" : "game");
			}
			else if(elapsed >= wait)
			{
				ResetTransition();
				return NULL;
			}
		}
		if(gFadePhase == GRID_BLEND && progress == 256)
		{
			ResetTransition();
			return NULL;
		}
		if(gRestoringStory && animate)
		{
			if(gFadePhase == GRID_BLEND)
			{
				if(!menu && StoryArtworkVisible(owner))
					PortraitPanel_ComposeUnderlay(&gFadeAfter, next, owner, menu, source);
				Blit_Dim(&gFadeFrame, &gFadeAfter, 256 - progress);
			}
			else
				Blit_Dim(&gFadeFrame, &gFadeBefore, progress);
		}
		else
		{
			Bmp_CopyRect(&gFadeFrame, &gFadeBefore);
			if(gFadePhase == GRID_BLEND)
				Blit_Blend(&gFadeFrame, &gFadeAfter, 256 - progress);
		}
	}
	*identity = PORTRAIT_SAVE_SERIAL | PORTRAIT_SAVE_GRID_FLAG;
	*pixels = *identity | 0x01000000u | (++gFadePixels & 0x00ffffffu);
	return &gFadeFrame;
}

static uint32_t NextSaveSerial(uint32_t serial)
{
	return PORTRAIT_SAVE_SERIAL | (gGridArt ? PORTRAIT_SAVE_GRID_FLAG : 0) | ((serial + 1) & 0x01ffffffu);
}

static uint32_t VisibleSaveIdentity(void)
{
	return gGridReady ? gSaveIdentity : gSaveIdentity & ~PORTRAIT_SAVE_GRID_FLAG;
}

void SavePanel_Start(ButtonPanel_t* panel, const char* frameArt)
{
	if(gSavePanel || panel->groupCount != 3 || !panel->mobilePage || !panel->win->frame.pixels ||
		panel->win->frame.w != 1280 || panel->win->frame.h != 960)
		return;
	int pages = (int)panel->groups[0].count;
	if((pages != 8 && pages != 12) || panel->mobilePage > pages || panel->groups[1].count != SLOT_COUNT ||
		panel->groups[2].count != 3 || panel->total != pages + SLOT_COUNT + 3)
		return;
	int samePage = gSavePage == panel->mobilePage && gGridArt && frameArt && strcmp(gGridArt, frameArt) == 0;
	int returningToGrid = gDepartingSaveGrid && gFadePhase == GRID_WAIT && samePage && !gRestoringStory;
	if(!samePage)
		gChosenSlot = -1;
	if(returningToGrid)
	{
		/* FVHD rebuilds the grid after No. Hold the last assembled view until
		 * its replacement is ready, and keep the offset that revealed the slot. */
		gRefreshIdentity = gDepartingSaveGrid;
		gFadePhase = GRID_REFRESH_WAIT;
		gFadeTime = gFadeNext = GetTicks();
	}
	if(gFadePhase != GRID_STILL && gFadeDestination == GRID_TO_GAME && !gRestoringStory)
		gFadeDestination = GRID_TO_MENU;
	TraceSlotSwitchStage("native panel");
	gRefreshingSlot = -1;
	ClearDeletePrompt();
	ResetGridPointer();
	gSavePanel = panel;
	gGridWindow = panel->win;
	if(gGridLeftHand != Reading_LeftHandControls())
		ClearSlotChrome();
	SelectSlotChrome(frameArt);
	gGridArt = frameArt;
	if(gGridArt && gGridArt[12] == '1' && SaveTransferLoad_Ready())
		Bmp_Free(&gGridChrome);
	gSaveIdentity = NextSaveSerial(gSaveIdentity);
	gSavePage = panel->mobilePage;
	if(gChosenSlot >= 0)
	{
		gGridPointerFocus = pages + gChosenSlot % SLOT_COUNT;
		gSlotPreviewItem = gGridPointerFocus;
		if(gChosenWithPad && MobilePad_IsActive())
			gPadSaveRow = gChosenSlot;
	}
	else if(gSavePendingPage == gSavePage && gSavePendingAction == SAVE_SCROLL_PAD && gSavePendingSlot >= 0)
		gGridPointerFocus = pages + gSavePendingSlot % SLOT_COUNT;
	else if(!samePage && !gSavePendingPage && !SlotSwitchActive())
		gSaveScroll = (gSavePage - 1) * SLOT_COUNT * SAVE_SCROLL_UNIT;
	memset(gScrollDateReady, 0, sizeof gScrollDateReady);
	gTraceReady = getenv("BGI_PREVIEW_PRESENTATION") != NULL;
}

void SavePanel_TraceReady(const ButtonPanel_t* panel)
{
	if(!gTraceReady || panel != gSavePanel || !PortraitPanel_Active(panel) || !Panel_Allowed())
		return;
	fprintf(stderr, "mobile: save panel ready page=%d mode=%s\n", panel->mobilePage,
		gGridArt ? (gGridArt[12] == '1' ? "load" : "save") : "original");
	gTraceReady = 0;
}

void SavePanel_UpdateResume(ButtonPanel_t* panel)
{
	if(panel == gSavePanel)
		LaunchResume_LoadPanel(panel);
}

void SavePanel_Hide(const ButtonPanel_t* panel)
{
	if(gSavePanel != panel)
		return;
	BeginSlotDeparture();
	ClearDeletePrompt();
	ResetGridPointer();
	gSavePanel = NULL;
	gRetainedModal = gGridModal.pixels && ConfirmationPanel_Closing();
	if(!gRetainedModal)
		ReleaseSaveModal();
	Bmp_Free(&gGridDatePlate);
	gGridReady = 0;
}

int SavePanel_Visible(void)
{
	return PortraitPanel_Active(gSavePanel) && gSavePanel->win->frameVisible;
}

void SavePanel_ResetPresentation(void)
{
	SaveTransferLoad_Cancel();
	gImportRefreshPage = 0;
	if(gRetainedModal)
		ReleaseSaveModal();
	ClearSlotChrome();
	ClearDeletePrompt();
	ResetGridPointer();
	ResetTransition();
	gGridViewportRedraw = 0;
	gSaveScroll = gSavePendingPage = gSaveScrollDown = gSaveScrolling = gSaveThumbDrag = 0;
	gChosenSlot = -1;
	gPadPageDelta = 0;
	gSavePendingSlot = gSaveDownSlot = -1;
	gSaveTrackAlpha = 0;
	gSaveList = gSaveTrack = (MobileViewport_t){0};
}

static int SameViewport(MobileViewport_t a, MobileViewport_t b)
{
	return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

void SavePanel_Viewport(MobileViewport_t output, MobileViewport_t safe)
{
	if(SameViewport(output, gGridOutput) && SameViewport(safe, gGridSafe))
		return;
	/* Switching orientation changes whether the native window is masked.
	 * The current back buffer may have been composited with the old mask,
	 * so queue the redraw on the next update even if this frame is itself
	 * finishing a present. */
	if(gGridWindow && output.width > 0 && gGridOutput.width > 0 &&
		(output.width < output.height) != (gGridOutput.width < gGridOutput.height))
		gGridViewportRedraw = 1;
	gGridOutput = output;
	gGridSafe = safe;
	ResetGridPointer();
	ResetTransition();
	ClearSlotChrome();
	Bmp_Free(&gGridModal);
	gGridReady = 0;
	gSaveIdentity = NextSaveSerial(gSaveIdentity);
}

/* Decode the unlettered original from the mounted installation. */
static int LoadBackdrop(Bmp_t* art, int steam, int loading)
{
	uint32_t bytes = 16 + DESKTOP_W * DESKTOP_H * 3;
	uint8_t* raw = BGI_Alloc(bytes);
	const char* image = steam ? (loading ? "bg1015b" : "bg1015a") : (loading ? "bg1003c" : "bg1003d");
	int ok = LoadFileRangeDecoded(raw, "data02910.arc", image, 0, bytes) == 0 &&
		raw[0] == 0 && raw[1] == 5 && raw[2] == 192 && raw[3] == 3 && raw[4] == 24 && !raw[5];
	if(ok)
	{
		uint8_t* unpacked = BGI_Alloc(bytes);
		ok = RawImage_Unpack(unpacked, raw) && Bmp_Alloc(art, DESKTOP_W, DESKTOP_H, PM_RGB32);
		if(ok)
		{
			const uint8_t* line = unpacked + 16;
			for(int y = 0; y < DESKTOP_H; ++y)
			{
				uint32_t* to = (uint32_t*)(art->pixels + y * art->pitch);
				for(int x = 0; x < DESKTOP_W; ++x, line += 3)
				{
					/* Preserve the tonal grade of each original Save or Load plate. */
					static const int grade[2][2][3][2] = {
						{{{102, -28}, {104, -26}, {109, -16}}, {{68, 30}, {80, 3}, {72, 1}}},
						{{{92, 0}, {100, -20}, {113, -40}}, {{55, 31}, {67, 18}, {58, 35}}}
					};
					uint32_t ink = 0;
					for(int c = 0; c < 3; ++c)
					{
						const int* channel = grade[loading][steam][c];
						int value = line[c] * channel[0] / 100 + channel[1];
						ink |= (uint32_t)BGI_MAX(0, BGI_MIN(255, value)) << (c * 8);
					}
					to[x] = ink;
				}
			}
		}
		BGI_Free(unpacked);
	}
	BGI_Free(raw);
	return ok;
}

static int StampFit(Bmp_t* target, const Bmp_t* src, MobileViewport_t cell)
{
	MobileViewport_t fit = MobileViewport_Fit(src->w, src->h, cell);
	return fit.width > 0 && fit.height > 0 && PortraitPanel_Stamp(target, src, fit.x, fit.y, fit.width, fit.height);
}

static int PaintHeading(Bmp_t* chrome, const Bmp_t* frame, MobileViewport_t safe, int pageTop, int steam, int loading)
{
	/* The original feather extends beyond the opaque ribbon. Keep its
	 * shaded plate and pick up the pale feather outside that rectangle. */
	const Rect_t ribbon = {0, 42, 337, 115};
	Bmp_t heading;
	if(!Bmp_Alloc(&heading, ribbon.r + 1, ribbon.b - ribbon.t + 1, PM_ARGB32))
		return 0;
	for(int y = 0; y < heading.h; ++y)
	{
		int nativeY = y + ribbon.t;
		const uint8_t* line = frame->pixels + nativeY * frame->pitch;
		uint32_t* out = (uint32_t*)(heading.pixels + y * heading.pitch);
		for(int x = 0; x < heading.w; ++x)
		{
			const uint8_t* p = line + x * 4;
			int border = nativeY >= 54 && nativeY <= 105 && x < 315;
			int feather = (nativeY < 54 && x >= 199 && x <= 238) ||
				(nativeY > 101 && x >= 261 && x < (steam ? 324 : 329));
			if(steam && x >= 315 && abs(nativeY * 4 - (421 + x - 315)) > 12)
				feather = 0;
			int light = BGI_MIN(p[0], BGI_MIN(p[1], p[2]));
			int alpha = border ? 255 : feather ? BGI_MIN(255, BGI_MAX(0, (light - 153) * 4)) : 0;
			out[x] = (uint32_t)alpha << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
		}
	}
	Bmp_t localized = {0};
	Bmp_t title = heading;
	Bmp_Crop(&title, &(Rect_t){0, 0, 198, heading.h - 1});
	if(PortraitPanel_LocalizedButtonArt(&localized, &title,
		(Rect_t){18, 16, 174, 54}, loading ? "ロード" : "セーブ", PAD_UNBOUND, 0, FVHD_BUTTON_INK))
		Bmp_Blit(&heading, 0, 0, &localized, 0x80, 0);
	Bmp_Free(&localized);
	int ok = StampFit(chrome, &heading,
		(MobileViewport_t){safe.x, safe.y + 19, safe.width * 51 / 100, pageTop - safe.y - 26});
	Bmp_Free(&heading);
	return ok;
}

static MobileViewport_t PageNumberCell(MobileViewport_t cell)
{
	int inset = cell.width / 6;
	cell.x += inset;
	cell.width -= 2 * inset;
	return cell;
}

static Rect_t PageInkBounds(const Bmp_t* bitmap)
{
	Rect_t bounds = {0, 0, bitmap->w - 1, bitmap->h - 1};
	if(bitmap->mode != PM_ARGB32)
		return bounds;
	Rect_t ink = {bitmap->w, bitmap->h, -1, -1};
	for(int y = 0; y < bitmap->h; ++y)
		for(int x = 0; x < bitmap->w; ++x)
			if(bitmap->pixels[y * bitmap->pitch + x * 4 + 3] >= 32)
			{
				ink.l = BGI_MIN(ink.l, x);
				ink.t = BGI_MIN(ink.t, y);
				ink.r = BGI_MAX(ink.r, x);
				ink.b = BGI_MAX(ink.b, y);
			}
	return ink.r >= ink.l ? ink : bounds;
}

static int PaintPageLabel(Bmp_t* chrome, const Bmp_t* frame, MobileViewport_t cell, const ButtonPanel_t* panel)
{
	Bmp_t label;
	if(panel->groups[0].count == 12)
	{
		/* The FVHD lettering is flattened over a white skylight. Use the
		 * original serif, white ink and cool rim without that matte. */
		char encoded[40];
		const char* caption = MobileLabel_Text((MobileLabel_t){"PAGE:", "ページ"}, encoded, sizeof encoded);
		if(!PortraitPanel_RenderCaption(&label, gMobileJapanese ? "sans" : "Times New Roman", 1, caption, 44,
			0x00ffffffu, 0x00455872u))
			return 0;
		Bmp_t numeral;
		if(BmpMgr_GetInfo(gPanelBmpMgr, &numeral, panel->buttons[1].button->bmpNormal) && numeral.pixels)
		{
			Rect_t ink = PageInkBounds(&numeral);
			MobileViewport_t fit = MobileViewport_Fit(numeral.w, numeral.h, PageNumberCell(gGridCells[1]));
			int top = fit.y + ink.t * fit.height / numeral.h;
			int bottom = fit.y + (ink.b + 1) * fit.height / numeral.h;
			cell.y = top;
			cell.height = bottom - top;
		}
		Bmp_t visible = label;
		Rect_t ink = PageInkBounds(&label);
		Bmp_Crop(&visible, &ink);
		int ok = StampFit(chrome, &visible, cell);
		Bmp_Free(&label);
		return ok;
	}
	Rect_t area = {724, 76, 856, 114};
	if(!Bmp_Alloc(&label, area.r - area.l + 1, area.b - area.t + 1, PM_ARGB32))
		return 0;
	for(int y = 0; y < label.h; ++y)
	{
		const uint8_t* line = frame->pixels + (y + area.t) * frame->pitch + area.l * 4;
		uint32_t* out = (uint32_t*)(label.pixels + y * label.pitch);
		for(int x = 0; x < label.w; ++x)
		{
			const uint8_t* p = line + x * 4;
			int light = BGI_MIN(p[0], BGI_MIN(p[1], p[2]));
			int alpha = (light - 132) * 4;
			out[x] = (uint32_t)BGI_MAX(0, BGI_MIN(255, alpha)) << 24 | (uint32_t)p[2] << 16 |
				(uint32_t)p[1] << 8 | p[0];
		}
	}
	int ok = StampFit(chrome, &label, cell);
	Bmp_Free(&label);
	return ok;
}

static int PlaceSaveFooter(const ButtonPanel_t* panel, MobileViewport_t safe, int wide)
{
	int margin = safe.width / (wide ? 28 : 20);
	int left = safe.x + margin, right = safe.x + safe.width - margin;
	int bottom = safe.y + safe.height, width = right - left;
	int gap = wide ? 24 : 12;
	int buttonWidth = wide ? BGI_MIN(440, (width * 72 / 100 - 2 * gap) / 3) : width * 30 / 100;
	int span = 2 * buttonWidth + gap;
	int groupStart = gGridLeftHand ? left : right - span;
	int height = wide ? 136 : BGI_MIN(124, safe.height / 9);
	int y = bottom - height - (wide ? 28 : 90);
	for(int i = panel->total - panel->groups[2].count; i < panel->total; ++i)
	{
		int index = panel->buttons[i].index;
		gGridCells[i] = index == 2 ? (MobileViewport_t){0} :
			(MobileViewport_t){groupStart + (1 - index) * (buttonWidth + gap), y, buttonWidth, height};
	}
	int logoWidth = wide ? width - 3 * (buttonWidth + gap) : width - span - 16;
	int logoHeight = wide ? 164 : bottom - y - 16;
	gSaveLogoFoot = (MobileViewport_t){gGridLeftHand ? right - logoWidth : left,
		bottom - logoHeight - 14, logoWidth, logoHeight};
	int deleteX = wide ? (gGridLeftHand ? groupStart + span + gap : groupStart - buttonWidth - gap) :
		groupStart + (span - buttonWidth) / 2;
	int deleteHeight = wide ? height : BGI_MIN(82, height - 12);
	gSaveDeleteFoot = (MobileViewport_t){deleteX, wide ? y : bottom - deleteHeight - 2,
		buttonWidth, deleteHeight};
	return y;
}

static void PlaceLandscapeSlots(const ButtonPanel_t* p, MobileViewport_t safe, int slotBottom, MobileViewport_t* label)
{
	int pages = (int)p->groups[0].count;
	int margin = safe.width / 28, left = safe.x + margin, right = safe.x + safe.width - margin;
	int bottom = safe.y + safe.height, pageWidth = (right - left) * 56 / 100;
	int labelWidth = pages == 12 ? 134 : 112;
	int pageTop = safe.y + 46, tabStart = right - pageWidth + labelWidth + 8;
	*label = (MobileViewport_t){right - pageWidth, pageTop, labelWidth, 54};
	for(int i = 0; i < pages; ++i)
	{
		int x = tabStart + i * (right - tabStart) / pages;
		int end = tabStart + (i + 1) * (right - tabStart) / pages;
		gGridCells[i] = (MobileViewport_t){x, pageTop, end - x, 54};
	}
	int slotTop = safe.y + 150 + (SaveTransferLoad_Status().en ? 46 : 0);
	int contentWidth = right - left;
	int split = left + BGI_MIN(contentWidth * 61 / 100, BGI_MAX(750, contentWidth * 52 / 100));
	int slotWidth = split - left - margin;
	for(int i = 0; i < SLOT_COUNT; ++i)
	{
		int y = slotTop + i * (slotBottom - slotTop) / SLOT_COUNT;
		int end = slotTop + (i + 1) * (slotBottom - slotTop) / SLOT_COUNT;
		gGridCells[pages + i] = (MobileViewport_t){left, y, slotWidth, end - y};
	}
	int previewTop = slotTop + 26;
	gGridPreview = (MobileViewport_t){split, previewTop, right - split, bottom - 260 - previewTop};
}

static void PaintSaveFooterHalftone(Bmp_t* sheet, const Bmp_t* frame, MobileViewport_t safe)
{
	/* Isolate the coverage of the original repeating halftone from
	 * a clear section of the footer. Apply it over the widescreen
	 * rooftop, so the original 4:3 floor is never pasted over it. */
	enum { SAMPLE_X = 128, PERIOD = 128, TOP = 758, LOWER = 897 };
	const uint8_t* ink = frame->pixels + 944 * frame->pitch + SAMPLE_X * 4;
	const uint8_t* base = frame->pixels + 750 * frame->pitch + SAMPLE_X * 4;
	int inkLight = (ink[0] + ink[1] + ink[2]) / 3;
	int baseLight = (base[0] + base[1] + base[2]) / 3;
	int range = BGI_MAX(25, inkLight - baseLight);
	int start = safe.y + safe.height - 144;
	for(int y = start; y < sheet->h; ++y)
	{
		int mask[PERIOD];
		int nativeY = TOP + y - start;
		const uint8_t* source = frame->pixels + BGI_MIN(nativeY, 959) * frame->pitch + SAMPLE_X * 4;
		for(int x = 0; x < PERIOD; ++x)
		{
			const uint8_t* px = source + x * 4;
			int light = (px[0] + px[1] + px[2]) / 3;
			mask[x] = BGI_MAX(0, BGI_MIN(241, (light - baseLight) * 241 / range));
		}
		uint8_t* out = sheet->pixels + y * sheet->pitch;
		int opacity = BGI_MIN(256, (y - start) * 20);
		for(int x = 0; x < sheet->w; ++x, out += 4)
		{
			int blend = (nativeY < LOWER ? mask[x % PERIOD] : 241) * opacity / 256;
			for(int c = 0; c < 3; ++c)
				out[c] = (uint8_t)((out[c] * (256 - blend) + ink[c] * blend) / 256);
		}
	}
}

static void PaintSaveFooterLogo(Bmp_t* sheet, int steam, int shortSubtitle)
{
	Bmp_t logo;
	if(!(steam ? ActionMenu_SteamTitleLogo(&logo, shortSubtitle) : SettingsPanel_FvhdLogo(&logo)))
		return;
	MobileViewport_t fit = MobileViewport_Fit(logo.w, logo.h, gSaveLogoFoot);
	fit.x = gGridLeftHand ? gSaveLogoFoot.x + gSaveLogoFoot.width - fit.width : gSaveLogoFoot.x;
	PortraitPanel_StampEdges(sheet, &logo, fit);
	Bmp_Free(&logo);
}

static int PrepareGridChrome(const ButtonPanel_t* p, Bmp_t* chrome, const char* art)
{
	if(gGridOutput.width <= 0 || gGridOutput.height <= 0)
		return 0;
	int height = BGI_MIN(GRID_MAX_HEIGHT, (int)((int64_t)GRID_WIDTH * gGridOutput.height / gGridOutput.width));
	MobileViewport_t safe = {
		(gGridSafe.x - gGridOutput.x) * GRID_WIDTH / gGridOutput.width,
		(gGridSafe.y - gGridOutput.y) * height / gGridOutput.height,
		gGridSafe.width * GRID_WIDTH / gGridOutput.width, gGridSafe.height * height / gGridOutput.height
	};
	MobileViewport_t wideSafe, pageLabel;
	int wideWidth = MobileViewport_LandscapeCanvas(gGridOutput, gGridSafe, &wideSafe);
	if(!wideWidth && (safe.width < 360 || safe.height < 600))
		return 0;
	int pages = (int)p->groups[0].count, steam = pages == 8;
	gGridLeftHand = Reading_LeftHandControls();
	int margin = safe.width / 20;
	int footerY = PlaceSaveFooter(p, wideWidth ? wideSafe : safe, wideWidth != 0);
	int pageHeight = BGI_MIN(57, safe.height / 22);
	int pageTop = safe.y + BGI_MIN(120, safe.height / 10);
	int pageRows = steam ? 1 : 2, columns = pages / pageRows;
	int pageLabelWidth = safe.width * (steam ? 16 : 25) / 100;
	int tabsLeft = safe.x + margin + pageLabelWidth, tabsRight = safe.x + safe.width - margin;
	for(int i = 0; i < pages; ++i)
	{
		int x = tabsLeft + (i % columns) * (tabsRight - tabsLeft) / columns;
		int right = tabsLeft + (i % columns + 1) * (tabsRight - tabsLeft) / columns;
		gGridCells[i] = (MobileViewport_t){x, pageTop + (i / columns) * pageHeight, right - x, pageHeight};
	}

	if(wideWidth)
		PlaceLandscapeSlots(p, wideSafe, footerY - 24, &pageLabel);
	else
	{
		int slotTop = pageTop + pageRows * pageHeight + pageHeight / 3 +
			(SaveTransferLoad_Status().en ? 46 : 0);
		int slotBottom = footerY - 24;
		for(int i = 0; i < SLOT_COUNT; ++i)
		{
			int y = slotTop + i * (slotBottom - slotTop) / SLOT_COUNT;
			int end = slotTop + (i + 1) * (slotBottom - slotTop) / SLOT_COUNT;
			gGridCells[pages + i] = (MobileViewport_t){safe.x + margin, y, safe.width - 2 * margin, end - y};
		}
		gGridPreview = (MobileViewport_t){0};
	}
	const MobileViewport_t firstSlot = gGridCells[pages];
	const MobileViewport_t lastSlot = gGridCells[pages + SLOT_COUNT - 1];
	gSaveList = (MobileViewport_t){firstSlot.x, firstSlot.y, firstSlot.width - 16,
		lastSlot.y + lastSlot.height - firstSlot.y};
	gSaveRow = BGI_MAX(12, gSaveList.height / SLOT_COUNT);
	gSaveTrack = (MobileViewport_t){gSaveList.x + gSaveList.width + 11, gSaveList.y, 8, gSaveList.height};
	gSaveScroll = BGI_MIN(gSaveScroll, SaveScrollLimit(p));
	if(!Bmp_Alloc(chrome, wideWidth ? wideWidth : GRID_WIDTH, wideWidth ? DESKTOP_H : height, PM_RGB32))
		return 0;
	/* The script bakes the empty DATE plates into the desktop frame. Use
	 * the unmodified asset for its header, logo and decorative footer. */
	uint32_t bytes = 16 + DESKTOP_W * DESKTOP_H * 4;
	uint8_t* raw = BGI_Alloc(bytes);
	char nativeName[16];
	snprintf(nativeName, sizeof nativeName, "sgusdtwnd%s", art + 9);
	uint32_t decoded = 0;
	int loaded = Loader_CacheLookup(NULL, &decoded, "sysgrp.arc", nativeName) && decoded == bytes &&
		Loader_CacheLookup(raw, &decoded, "sysgrp.arc", nativeName);
	if(!loaded)
		loaded = LoadFileRangeDecoded(raw, "sysgrp.arc", art, 0, bytes) == 0;
	int authored = loaded &&
		raw[0] == 0 && raw[1] == 5 && raw[2] == 192 && raw[3] == 3 && raw[4] == 32 &&
		!raw[5] && !raw[6] && !raw[7];
	Bmp_t original = {raw + 16, DESKTOP_W * 4, DESKTOP_W, DESKTOP_H, PM_RGB32, 4};
	if(!authored)
	{
		BGI_Free(raw);
		Bmp_Free(chrome);
		return 0;
	}
	Bmp_t backdrop = {0};
	int hasBackdrop = LoadBackdrop(&backdrop, steam, art[12] == '1');
	Bmp_t cover = hasBackdrop ? backdrop : original;
	if(wideWidth)
	{
		MobileViewport_t crop = MobileViewport_AspectCrop(cover.w, cover.h,
			(MobileViewport_t){0, 0, chrome->w, chrome->h});
		Bmp_Crop(&cover, &(Rect_t){crop.x, crop.y, crop.x + crop.width - 1, crop.y + crop.height - 1});
		Blit_Scale(chrome, &cover, (chrome->w << 16) / cover.w, (chrome->h << 16) / cover.h);
		Bmp_Free(&backdrop);
		if(steam)
			PaintSaveFooterHalftone(chrome, &original, wideSafe);
		PaintSaveFooterLogo(chrome, steam, art[sizeof "SGUsDtWnd990000" - 2] == '1');
		MobileViewport_t heading = MobileViewport_Inset(wideSafe, wideSafe.width / 28, 0, 0, 0);
		heading.width = BGI_MIN(heading.width, 970);
		int ok = PaintHeading(chrome, &original, heading, wideSafe.y + 137, steam, art[12] == '1') &&
			PaintPageLabel(chrome, &original, pageLabel, p);
		BGI_Free(raw);
		if(!ok)
			Bmp_Free(chrome);
		return ok;
	}
	int sourceHeight = hasBackdrop ? 890 : 627;
	int sourceTop = hasBackdrop ? 9 : 122;
	int cropWidth = GRID_WIDTH * sourceHeight / height, center = DESKTOP_W / 2;
	const Rect_t crop = {center - cropWidth / 2, sourceTop, center - cropWidth / 2 + cropWidth - 1,
		sourceTop + sourceHeight - 1};
	Bmp_Crop(&cover, &crop);
	Blit_Scale(chrome, &cover, (GRID_WIDTH << 16) / cover.w, (height << 16) / cover.h);
	Bmp_Free(&backdrop);

	if(steam)
		PaintSaveFooterHalftone(chrome, &original, safe);
	PaintSaveFooterLogo(chrome, steam, art[sizeof "SGUsDtWnd990000" - 2] == '1');
	int ok = PaintHeading(chrome, &original, safe, pageTop, steam, art[12] == '1') &&
		PaintPageLabel(chrome, &original, (MobileViewport_t){safe.x + margin, pageTop, pageLabelWidth - 4, pageHeight}, p);
	BGI_Free(raw);
	if(!ok)
		Bmp_Free(chrome);
	return ok;
}

static void PaintFooterButton(Bmp_t* sheet, const Bmp_t* chrome, const Bmp_t* sprite,
	MobileViewport_t cell, int steam, int disabled, int back, int binding, const char* japanese)
{
	cell.x += 3;
	cell.width -= 6;
	MobileViewport_t fit = MobileViewport_Fit(sprite->w, sprite->h, cell);
	int extra = steam ? 0 : BGI_MIN(fit.height / 6, cell.height - fit.height);
	fit.y -= extra / 2;
	fit.height += extra;
	Bmp_t plate = {0};
	MobileViewport_t glyph = {0};
	if(PortraitPanel_LocalizedButtonArt(&plate, sprite,
		(Rect_t){21, 7, sprite->w - 21, sprite->h - 7}, japanese, binding, 1, 0x00ffffffu))
		sprite = &plate;
	else if(binding != PAD_UNBOUND && fit.width > 0 && fit.height > 0)
	{
		int size = BGI_MIN(fit.height * 2 / 3, fit.width / 7);
		if(steam)
		{
			/* The four Steam Save/Load footer atlases share this caption area. */
			if(sprite->w == 168 && sprite->h == 43 && PortraitPanel_BoundButtonArt(&plate, sprite,
				(Rect_t){39, 10, 130, 34}, binding, 0x000d2d2du))
				sprite = &plate;
		}
		else if(sprite->bpp == 4 && sprite->w >= 160 && sprite->h >= 36 &&
			Bmp_Alloc(&plate, sprite->w, sprite->h, sprite->mode))
		{
			/* Replace the authored FVHD arrow in place. The adjacent
			 * scanline samples retain the fill and press treatment. */
			Rect_t icon = back ? (Rect_t){28, 11, 56, 34} : (Rect_t){33, 9, 61, 34};
			Bmp_CopyRect(&plate, sprite);
			for(int y = icon.t; y <= icon.b; ++y)
			{
				uint32_t* row = (uint32_t*)(plate.pixels + y * plate.pitch);
				for(int x = icon.l; x <= icon.r; ++x)
					row[x] = row[icon.l - 1];
			}
			int center = fit.x + (icon.l + icon.r + 1) * fit.width / (2 * sprite->w);
			glyph = (MobileViewport_t){center - size / 2, fit.y, size, fit.height};
			sprite = &plate;
		}
	}
	if(steam && back && sprite->mode == PM_ARGB32)
	{
		/* At phone scale the very dark outermost stroke can harden into
		 * a black fringe. Blend that single native pixel with the menu
		 * while leaving the inner bevel, caption and state art intact. */
		if(!plate.pixels && Bmp_Alloc(&plate, sprite->w, sprite->h, sprite->mode))
			Bmp_CopyRect(&plate, sprite);
		if(plate.pixels)
		{
			for(int y = 0; y < plate.h; ++y)
			{
				uint8_t* edge = plate.pixels + y * plate.pitch;
				for(int x = 0; x < plate.w; ++x)
					if(y == 0 || y == plate.h - 1 || x == 0 || x == plate.w - 1)
						edge[x * 4 + 3] = (uint8_t)(edge[x * 4 + 3] * 3 / 5);
			}
			sprite = &plate;
		}
	}
	int painted = steam ? PortraitPanel_StampEdges(sheet, sprite, fit) :
		PortraitPanel_Stamp(sheet, sprite, fit.x, fit.y, fit.width, fit.height);
	Bmp_Free(&plate);
	if(!painted)
		return;
	if(glyph.width)
		PortraitPanel_PadGlyph(sheet, glyph, binding, 0x00ffffffu);
	if(disabled)
	{
		const Rect_t area = {fit.x, fit.y, fit.x + fit.width - 1, fit.y + fit.height - 1};
		Bmp_t background = *chrome;
		Bmp_Crop(&background, &area);
		Bmp_Blit(sheet, fit.x, fit.y, &background, 1, 112);
	}
}

static const Bmp_t* DatePlate(const Bmp_t* plate, int steam)
{
	if(steam || plate->mode != PM_ARGB32)
		return plate;
	if(gGridDatePlate.pixels)
		return &gGridDatePlate;
	if(!Bmp_Alloc(&gGridDatePlate, plate->w, plate->h, PM_ARGB32))
		return plate;
	Bmp_CopyRect(&gGridDatePlate, plate);
	if(gMobileJapanese && plate->w >= 200 && plate->h >= 40)
	{
		Bmp_t title = *plate, localized = {0};
		Bmp_Crop(&title, &(Rect_t){0, 0, 154, plate->h - 1});
		if(PortraitPanel_LocalizedButtonArt(&localized, &title,
			(Rect_t){13, 5, 145, plate->h - 6}, "日時", PAD_UNBOUND, 0, 0x000d2d2du))
			Bmp_Blit(&gGridDatePlate, 0, 0, &localized, 0x80, 0);
		Bmp_Free(&localized);
	}
	/* Retain the original white bevel and dark DATE lettering. Increase
	 * the pale glass coverage so dense book spines stay behind the text. */
	for(int y = 0; y < plate->h; ++y)
	{
		uint8_t* px = gGridDatePlate.pixels + y * gGridDatePlate.pitch;
		for(int x = 0; x < plate->w; ++x, px += 4)
			if(px[3] && BGI_MIN(px[0], BGI_MIN(px[1], px[2])) >= 112)
			{
				px[3] += (255 - px[3]) * px[3] * 3 / (255 * 4);
				for(int c = 0; c < 3; ++c)
					px[c] += (255 - px[c]) / 8;
			}
	}
	return &gGridDatePlate;
}

static SaveProgress_t ResolveSlotProgress(const ButtonPanel_t* panel, const PanelInfo_t* item)
{
	unsigned slot = (panel->mobilePage - 1) * SLOT_COUNT + item->index;
	return SaveProgress_Resolve(Reading_GetPrefs().saveProgress, panel->groups[0].count == 8, slot);
}

static int CurrentChapterIndex(int bitmap)
{
	int index = ChapterIndex(bitmap);
	return index >= 0 && gChapterText[index].generation == gPanelBmpMgr->slots[bitmap].generation ? index : -1;
}

static const char* SlotChapterFace(int index)
{
	const char* face = index >= 0 ? FontNameByNo(gChapterText[index].font) : NULL;
	return face ? face : FontNameByNo(0);
}

static int SaveScrollLimit(const ButtonPanel_t* panel)
{
	if(!gSaveRow)
		return 0;
	int rows = panel->groups[0].count * SLOT_COUNT;
	return BGI_MAX(0, rows * SAVE_SCROLL_UNIT - (gSaveList.height * SAVE_SCROLL_UNIT / gSaveRow));
}

static int SaveScrollPage(const ButtonPanel_t* panel)
{
	return BGI_MIN((int)panel->groups[0].count - 1, (gSaveScroll + SAVE_SCROLL_UNIT / 2) / (SAVE_SCROLL_UNIT * SLOT_COUNT));
}

static int SaveScrollSet(int position)
{
	int clamped = BGI_MAX(0, BGI_MIN(SaveScrollLimit(gSavePanel), position));
	if(clamped == gSaveScroll)
		return 0;
	gSaveScroll = clamped;
	gChosenSlot = -1;
	gSaveTrackUntil = GetTicks() + 480;
	gSaveTrackNext = 0;
	gGridPointerFocus = gGridHold = gDeleteCandidate = -1;
	Present_RequestFull();
	return 1;
}

static const char* SaveScrollDate(int steam, int slot)
{
	if(gScrollDateReady[slot])
		return gScrollDate[slot];
	gScrollDateReady[slot] = 1;
	char path[0x104];
	int n = snprintf(path, sizeof path, "%sUserData\\Subarashikihibi%s%03d.sud", gBaseDir, steam ? "ENG" : "HD", slot);
	OsFile_t* file = n > 0 && n < (int)sizeof path ? OS_FileOpenRead(path) : NULL;
	uint8_t header[16];
	int valid = file && OS_FileSize(file) > 0x38500 && OS_FileRead(file, header, sizeof header) == sizeof header;
	if(file)
		OS_FileClose(file);
	uint16_t date[8] = {0};
	if(valid)
		for(int i = 0; i < 8; ++i)
			date[i] = header[2 * i] | header[2 * i + 1] << 8;
	if(date[0] >= 1900 && date[0] < 10000 && date[1] >= 1 && date[1] <= 12 &&
		date[3] >= 1 && date[3] <= 31 && date[4] <= 23 && date[5] <= 59 && date[6] <= 59)
		snprintf(gScrollDate[slot], sizeof gScrollDate[slot], "%04d/%02d/%02d  %02d:%02d:%02d",
			date[0], date[1], date[3], date[4], date[5], date[6]);
	else
		gScrollDate[slot][0] = '\0';
	return gScrollDate[slot];
}

static int SaveScrollSlotAt(int x, int y, int pages)
{
	if(gSaveRow < 1 || x < gSaveList.x || x >= gSaveList.x + gSaveList.width ||
		y < gSaveList.y || y >= gSaveList.y + gSaveList.height)
		return -1;
	int slot = (gSaveScroll + (y - gSaveList.y) * SAVE_SCROLL_UNIT / gSaveRow) / SAVE_SCROLL_UNIT;
	return slot < pages * SLOT_COUNT ? slot : -1;
}

static MobileViewport_t SaveScrollCell(int slot)
{
	return (MobileViewport_t){gSaveList.x, gSaveList.y + (slot * SAVE_SCROLL_UNIT - gSaveScroll) * gSaveRow / SAVE_SCROLL_UNIT,
		gSaveList.width, gSaveRow};
}

static void PaintScrollCapsule(Bmp_t* sheet, MobileViewport_t box, uint32_t ink, int alpha)
{
	Bmp_t overlay;
	if(!Bmp_Alloc(&overlay, box.width, box.height, PM_ARGB32))
		return;
	int radius = BGI_MIN(box.width, box.height) * 4;
	for(int y = 0; y < box.height; ++y)
	{
		uint32_t* row = (uint32_t*)(overlay.pixels + y * overlay.pitch);
		for(int x = 0; x < box.width; ++x)
		{
			int coverage = 0;
			for(int sy = 1; sy < 8; sy += 2)
				for(int sx = 1; sx < 8; sx += 2)
				{
					int px = x * 8 + sx, py = y * 8 + sy;
					int dx = BGI_MAX(0, radius - BGI_MIN(px, box.width * 8 - px));
					int dy = BGI_MAX(0, radius - BGI_MIN(py, box.height * 8 - py));
					coverage += dx * dx + dy * dy <= radius * radius;
				}
			row[x] = ((uint32_t)(alpha * coverage / 16) << 24) | ink;
		}
	}
	Bmp_Blit(sheet, box.x, box.y, &overlay, 1, 0);
	Bmp_Free(&overlay);
}

static void PaintSaveScrollTrack(Bmp_t* sheet, const ButtonPanel_t* panel)
{
	int limit = SaveScrollLimit(panel);
	if(!limit || !gSaveTrackAlpha)
		return;
	int trackHeight = gSaveTrack.height;
	int content = panel->groups[0].count * SLOT_COUNT * gSaveRow;
	int thumbHeight = BGI_MAX(20, trackHeight * gSaveList.height / content);
	int y = gSaveTrack.y + (trackHeight - thumbHeight) * gSaveScroll / limit;
	int steam = panel->groups[0].count == 8;
	PaintScrollCapsule(sheet, gSaveTrack, steam ? 0x00233740u : 0x00463a36u, gSaveTrackAlpha / 2);
	MobileViewport_t thumb = {gSaveTrack.x, y, gSaveTrack.width, thumbHeight};
	PaintScrollCapsule(sheet, thumb, steam ? 0x00e0edf0u : 0x00efe5dcu, gSaveTrackAlpha);
}

static void PaintSteamTimestamp(Bmp_t* dst, FontRaster_t* font, Bmp_t* cell, const char* date, uint32_t ink)
{
	const int first = 160, advance = 26, top = 19;
	for(int i = 0; date[i]; ++i)
	{
		if(date[i] == ' ')
			continue;
		Glyph_t glyph;
		Font_PaintGlyph(cell, &glyph, (unsigned char)date[i], font, ink);
		if(glyph.right >= glyph.left)
		{
			Bmp_t letter = *cell;
			Bmp_Crop(&letter, &(Rect_t){glyph.left, 0, glyph.right, font->size - 1});
			int x = first + i * advance + (advance - letter.w) / 2;
			Bmp_Blit(dst, x, top, &letter, 1, 0);
		}
	}
}

static void PaintSaveScrollRows(const ButtonPanel_t* p, Bmp_t* sheet, const Bmp_t* datePlate)
{
	int pages = p->groups[0].count, steam = pages == 8;
	if(!gSaveRow || gSaveList.height <= 0)
		return;
	Bmp_t list = *sheet;
	Bmp_Crop(&list, &(Rect_t){gSaveList.x, gSaveList.y,
		gSaveList.x + gSaveList.width - 1, gSaveList.y + gSaveList.height - 1});
	int start = gSaveScroll / SAVE_SCROLL_UNIT;
	int end = BGI_MIN(pages * SLOT_COUNT, start + gSaveList.height / gSaveRow + 2);
	int font, style[5];
	Bmp_t timestamp = {0}, glyph = {0}, selectedPlate = {0};
	FontInfo_t steamFont;
	int haveSteamGlyphs = 0;
	if(steam)
	{
		/* The original uses Consolas glyphs on 26-pixel advances.
		 * Open the font at its natural width and place it in that grid. */
		haveSteamGlyphs = BmpOp_FontOpen(&font, 2, 26, 0, 0) == 0 &&
			BmpMgr_FontInfo(gBmpMgr, &steamFont, font) &&
			Bmp_Alloc(&glyph, steamFont.font->cellW, steamFont.size, PM_ARGB32);
	}
	int haveText = (haveSteamGlyphs || BmpOp_FontOpen(&font, steam ? 2 : 0, 26, 200, 0) == 0) &&
		Bmp_Alloc(&timestamp, datePlate->w, datePlate->h, PM_ARGB32);
	Text_MakeStyle(style, 0, 0, 0, 0, 0);
	int nativeFirst = (p->mobilePage - 1) * SLOT_COUNT;
	int selected = gPadSaveRow >= 0 ? gPadSaveRow : gChosenSlot;
	if(gGridPointerFocus >= 0 && gGridPointerFocus < p->total &&
		p->buttons[gGridPointerFocus].group == 1)
		selected = nativeFirst + p->buttons[gGridPointerFocus].index;
	if(selected >= start && selected < end && Bmp_Alloc(&selectedPlate, datePlate->w, datePlate->h, datePlate->mode))
	{
		/* Dim the original glass while retaining its rounded alpha edge.
		 * Paint the timestamp afterward so the plate never muddies its ink. */
		int pressed = gPadSaveRow == selected && MobilePad_ConfirmHeld() && PortraitPanel_Active(p);
		Blit_TintKeepAlpha(&selectedPlate, datePlate, 0x00000000u, pressed ? 98 : 76);
	}
	for(int slot = start; slot < end; ++slot)
	{
		MobileViewport_t cell = SaveScrollCell(slot);
		int height = BGI_MIN(cell.height - 9, cell.width * datePlate->h / datePlate->w);
		int y = cell.y - gSaveList.y + (cell.height - height) / 2 - MobileScroll_EdgeOffset(&gSaveMomentum);
		if(height <= 0 || y >= list.h || y + height <= 0)
			continue;
		const Bmp_t* plate = slot == selected && selectedPlate.pixels ? &selectedPlate : datePlate;
		PortraitPanel_Stamp(&list, plate, 0, y, cell.width, height);
		if(haveText && (gRefreshingSlot < 0 || slot - nativeFirst != gRefreshingSlot))
		{
			const uint32_t ink = slot == selected ? 0x00000000u : 0x00805000u;
			const char* date = SaveScrollDate(steam, slot);
			if(!*date)
				date = "----/--/--  --:--:--";
			int lines;
			Bmp_Clear(&timestamp, NULL);
			if(haveSteamGlyphs)
				PaintSteamTimestamp(&timestamp, steamFont.font, &glyph, date, ink);
			else
				Text_DrawToBitmap(&timestamp, &lines, 160, 19, date, 0, NULL, font, 0, 0, 0, 0,
					ink, ink, style, 0, 0, NULL);
			PortraitPanel_Stamp(&list, &timestamp, 0, y, cell.width, height);
		}
	}
	Bmp_Free(&timestamp);
	Bmp_Free(&glyph);
	Bmp_Free(&selectedPlate);
}

static void PaintSlotMetadata(Bmp_t* dst, const Bmp_t* art, MobileViewport_t area, int opacity)
{
	MobileViewport_t fit = MobileViewport_Fit(art->w, art->h, area);
	Bmp_t scaled;
	if(fit.width <= 0 || fit.height <= 0 || !Bmp_Alloc(&scaled, fit.width, fit.height, art->mode))
		return;
	Blit_Scale(&scaled, art, (scaled.w << 16) / art->w, (scaled.h << 16) / art->h);
	Bmp_Blit(dst, fit.x, fit.y, &scaled, 1, 256 - opacity);
	Bmp_Free(&scaled);
}

static int StampPreviewRows(Bmp_t* dst, const Bmp_t* source, int top, int height, MobileViewport_t cell)
{
	Bmp_t slice = *source;
	Bmp_Crop(&slice, &(Rect_t){0, top, source->w - 1, top + height - 1});
	return PortraitPanel_Stamp(dst, &slice, cell.x, cell.y, cell.width, cell.height);
}

static void PaintLandscapePreview(Bmp_t* sheet, const Bmp_t* preview, const Bmp_t* line, int steam)
{
	MobileViewport_t area = gGridPreview;
	int strip = BGI_MAX(26, BGI_MIN(43, area.width / 12));
	Bmp_t blank;
	int blankId = steam ? 1308 : 1316;
	int withProgress = line->pixels && area.height > strip * 3 &&
		BmpMgr_GetInfo(gPanelBmpMgr, &blank, blankId) && blank.pixels &&
		blank.w == preview->w && blank.h == preview->h;
	if(withProgress)
		area.height -= strip;
	MobileViewport_t fit = MobileViewport_Fit(preview->w, preview->h, area);
	if(fit.width <= 0 || fit.height <= 0)
		return;
	if(!withProgress)
	{
		PortraitPanel_Stamp(sheet, preview, fit.x, fit.y, fit.width, fit.height);
		return;
	}
	/* Leave the authored thumbnail, date and chapter together. Insert
	 * a dedicated line using the matching empty plate above the bottom bevel. */
	int cap = BGI_MAX(4, preview->h / 35);
	int body = fit.height * (preview->h - cap) / preview->h;
	int stripY = fit.y + body;
	StampPreviewRows(sheet, preview, 0, preview->h - cap,
		(MobileViewport_t){fit.x, fit.y, fit.width, body});
	StampPreviewRows(sheet, &blank, blank.h - cap - 2, 2,
		(MobileViewport_t){fit.x, stripY, fit.width, strip});
	StampPreviewRows(sheet, preview, preview->h - cap, cap,
		(MobileViewport_t){fit.x, stripY + strip, fit.width, fit.height - body});
	int inset = BGI_MAX(9, fit.width / 20);
	PaintSlotMetadata(sheet, line, (MobileViewport_t){fit.x + inset, stripY + 3, fit.width - 2 * inset, strip - 7}, 256);
}

static MobileViewport_t SaveFooterCell(const ButtonPanel_t* panel, int index)
{
	if(index == 2)
		return MobilePad_IsActive() ? gSaveDeleteFoot : (MobileViewport_t){0};
	for(int i = panel->total - panel->groups[2].count; i < panel->total; ++i)
		if(panel->buttons[i].index == index)
			return gGridCells[i];
	return (MobileViewport_t){0};
}

static void PaintDeleteCaptionArt(Bmp_t* button, int steam, int visual, uint32_t ink)
{
	/* LOAD supplies D and L. SAVE supplies E. These strips preserve the
	 * original capital height, baseline and antialiasing of the footer atlas. */
	static const Rect_t steamLetters[] = {{105, 8, 129, 35}, {103, 8, 124, 35}, {40, 8, 60, 35}};
	static const Rect_t fvhdLetters[] = {{114, 8, 132, 35}, {114, 8, 131, 35}, {65, 8, 81, 35}};
	const Rect_t* letters = steam ? steamLetters : fvhdLetters;
	int loadId = steam ? 1302 + visual : 1310;
	int saveId = loadId + 3;
	Bmp_t load, save;
	if(!BmpMgr_GetInfo(gPanelBmpMgr, &load, loadId) || !load.pixels ||
		!BmpMgr_GetInfo(gPanelBmpMgr, &save, saveId) || !save.pixels ||
		load.bpp != 4 || save.bpp != 4)
		return;
	const Bmp_t* sources[] = {&load, &save, &load};
	int width = 2;
	for(int i = 0; i < 3; ++i)
	{
		if(sources[i]->w <= letters[i].r || sources[i]->h <= letters[i].b)
			return;
		width += letters[i].r - letters[i].l + 1;
	}
	MobileViewport_t caption, glyph;
	PortraitPanel_ButtonContent((MobileViewport_t){0, 0, button->w, button->h}, width,
		button->h * 3 / 5, !steam, &caption, &glyph);
	for(int i = 0, x = caption.x; i < 3; ++i)
	{
		Bmp_t letter = *sources[i];
		Bmp_Crop(&letter, &letters[i]);
		if(steam)
			Bmp_Blit(button, x, letters[i].t, &letter, 0x80, 0);
		else
		{
			/* Recover the coverage of the white lettering from FVHD's
			 * translucent resting face, then stamp it over each state. */
			Bmp_t mask;
			if(!Bmp_Alloc(&mask, letter.w, letter.h, PM_ARGB32))
				return;
			for(int y = 0; y < mask.h; ++y)
			{
				uint32_t* to = (uint32_t*)(mask.pixels + y * mask.pitch);
				const uint8_t* from = letter.pixels + y * letter.pitch;
				for(int j = 0; j < mask.w; ++j)
				{
					int alpha = BGI_MAX(0, from[j * 4 + 3] - 153) * 255 / 102;
					to[j] = (uint32_t)alpha << 24 | ink;
				}
			}
			Bmp_Blit(button, x, letters[i].t, &mask, 1, 0);
			Bmp_Free(&mask);
		}
		x += letter.w + 1;
	}
	PortraitPanel_PadGlyphForFamily(button, glyph, MobilePad_EffectiveFamily(), MobilePad_GetBinding(PAD_DOCK), ink);
}

static void PaintDeleteFooter(const ButtonPanel_t* panel, Bmp_t* sheet, const Bmp_t* chrome, int loading)
{
	MobileViewport_t cell = SaveFooterCell(panel, 2);
	if(!cell.width)
		return;
	int steam = panel->groups[0].count == 8;
	int slot = gPadSaveRow >= 0 && gPadSaveRow / SLOT_COUNT + 1 == panel->mobilePage ?
		panel->groups[0].count + gPadSaveRow % SLOT_COUNT : -1;
	int enabled = OccupiedSlot(panel, slot);
	int held = enabled && MobilePad_ActionHeld(PAD_DOCK);
	int id = (steam ? 1302 : 1310) + 3 * loading + (held ? 2 : 0);
	Bmp_t art, button;
	if(!BmpMgr_GetInfo(gPanelBmpMgr, &art, id) || !art.pixels || art.bpp != 4 || art.w < 155 || art.h < 40 ||
		!Bmp_Alloc(&button, art.w, art.h, art.mode))
		return;
	Bmp_CopyRect(&button, &art);
	PortraitPanel_ClearCaption(&button, (Rect_t){22, 8, button.w - 20, button.h - 7});
	uint32_t ink = steam ? 0x000d2d2du : 0x00ffffffu;
	if(!gMobileJapanese)
		PaintDeleteCaptionArt(&button, steam, held ? 2 : 0, ink);
	PaintFooterButton(sheet, chrome, &button, cell, steam, !enabled, 0,
		gMobileJapanese ? MobilePad_GetBinding(PAD_DOCK) : PAD_UNBOUND, "削除");
	Bmp_Free(&button);
}

static void PaintImportGlow(Bmp_t* sheet, const Bmp_t* label, MobileViewport_t fit)
{
	enum { RADIUS = 5, DIAMETER = 2 * RADIUS + 1 };
	Bmp_t glow = {0};
	if(!Bmp_Alloc(&glow, label->w, label->h, PM_ARGB32))
		return;
	/* Blur the caption's alpha in two passes. Keep the glow behind the
	 * glyphs so the notice reads clearly over either edition's artwork. */
	for(int y = 0; y < label->h; ++y)
	{
		const uint8_t* source = label->pixels + y * label->pitch;
		uint8_t* row = glow.pixels + y * glow.pitch;
		int sum = 0;
		for(int x = -RADIUS; x < label->w; ++x)
		{
			if(x + RADIUS < label->w)
				sum += source[4 * (x + RADIUS) + 3];
			if(x > RADIUS)
				sum -= source[4 * (x - RADIUS - 1) + 3];
			if(x >= 0)
				row[4 * x] = sum / DIAMETER;
		}
	}
	for(int x = 0; x < glow.w; ++x)
	{
		uint8_t* column = glow.pixels + 4 * x;
		int sum = 0;
		for(int y = -RADIUS; y < glow.h; ++y)
		{
			if(y + RADIUS < glow.h)
				sum += column[(y + RADIUS) * glow.pitch];
			if(y > RADIUS)
				sum -= column[(y - RADIUS - 1) * glow.pitch];
			if(y >= 0)
				column[y * glow.pitch + 3] = BGI_MIN(220, sum * 3 / DIAMETER);
		}
	}
	for(int y = 0; y < glow.h; ++y)
		for(int x = 0; x < glow.w; ++x)
			memset(glow.pixels + y * glow.pitch + 4 * x, 255, 3);
	PortraitPanel_Stamp(sheet, &glow, fit.x, fit.y, fit.width, fit.height);
	Bmp_Free(&glow);
}

static void PaintImportStatus(Bmp_t* sheet)
{
	TransferLabel_t status = SaveTransferLoad_Status();
	if(!status.en || !*status.en)
		return;
	char encoded[256];
	const char* caption = MobileLabel_Text((MobileLabel_t){status.en, status.ja}, encoded, sizeof encoded);
	Bmp_t label = {0};
	if(PortraitPanel_RenderCaption(&label, gMobileJapanese ? "sans" : "Times New Roman", 1,
		caption, 32, 0x00142729u, 0x00ecf4f5u))
	{
		MobileViewport_t fit = MobileViewport_Fit(label.w, label.h,
			(MobileViewport_t){gSaveList.x, gSaveList.y - 46, gSaveList.width, 42});
		if(fit.width && fit.height)
		{
			PaintImportGlow(sheet, &label, fit);
			PortraitPanel_Stamp(sheet, &label, fit.x, fit.y, fit.width, fit.height);
		}
		Bmp_Free(&label);
	}
}

static int PaintSlotGrid(const ButtonPanel_t* p, Bmp_t* sheet, const Bmp_t* chrome,
	const int32_t* bitmaps, int loading, int alternate)
{
	/* Both recognized original scripts retain the common DATE plate in
	 * a bitmap slot. The per-slot sprite carries only the timestamp. */
	Bmp_t plate;
	int plateId = p->groups[0].count == 8 ? 1309 : 1317;
	if(!BmpMgr_GetInfo(gPanelBmpMgr, &plate, plateId) || !plate.pixels)
		return 0;
	const Bmp_t* datePlate = DatePlate(&plate, p->groups[0].count == 8);
	Bmp_CopyRect(sheet, chrome);
	PaintSaveScrollRows(p, sheet, datePlate);
	if(loading)
		PaintImportStatus(sheet);
	MobileScroll_DrawShadows(sheet, (Rect_t){gSaveList.x, gSaveList.y,
		gSaveList.x + gSaveList.width - 1, gSaveList.y + gSaveList.height - 1},
		gSaveScroll > 0, gSaveScroll < SaveScrollLimit(p));
	PaintSaveScrollTrack(sheet, p);
	if(gGridPreview.width > 0)
	{
		int slot = gGridPointerFocus >= 0 && p->buttons[gGridPointerFocus].group == 1 ?
			gGridPointerFocus : gSlotPreviewItem;
		if(slot >= 0 && p->buttons[slot].group == 1)
		{
			Bmp_t preview;
			int id = p->buttons[slot].button->ov[0][2];
			if(id >= 0 && BmpMgr_GetInfo(gPanelBmpMgr, &preview, id) && preview.pixels)
			{
				SaveProgress_t progress = ResolveSlotProgress(p, &p->buttons[slot]);
				Bmp_t line = {0};
				SaveProgressLine_Render(&line, &progress, SlotChapterFace(CurrentChapterIndex(id)), gMobileJapanese);
				PaintLandscapePreview(sheet, &preview, &line, p->groups[0].count == 8);
				Bmp_Free(&line);
			}
		}
	}
	for(int i = 0; i < p->total; ++i)
	{
		const PanelInfo_t* info = &p->buttons[i];
		if(info->group == 2 && info->index > 1)
			continue;
		int modeButton = info->group == 2 && info->index == 0;
		int disabledSwitch = modeButton && (!info->hasBitmap || (loading && SaveTransferLoad_Status().en));
		/* Use the original mode-switch artwork even when unavailable. */
		int switchArt = (p->groups[0].count == 8 ? 1302 : 1310) + (loading ? 3 : 0);
		int asset = disabledSwitch || (modeButton && alternate) ? switchArt : bitmaps[i];
		Bmp_t sprite;
		if(asset == -1 || !BmpMgr_GetInfo(gPanelBmpMgr, &sprite, asset) || !sprite.pixels)
		{
			if(modeButton && alternate)
				return 0;
			continue;
		}
		MobileViewport_t cell = info->group == 2 ? SaveFooterCell(p, info->index) : gGridCells[i];
		if(!cell.width || !cell.height)
			continue;
		if(info->group == 1)
			continue;
		if(info->group == 2)
		{
			int steam = p->groups[0].count == 8;
			int back = info->index == 1;
			int binding = MobilePad_IsActive() && (back || modeButton) ?
				MobilePad_GetBinding(back ? PAD_BACK : PAD_TITLE) : PAD_UNBOUND;
			PaintFooterButton(sheet, chrome, &sprite, cell, steam, disabledSwitch || !info->button->enabled, back, binding,
				back ? "戻る" : loading ? "セーブ" : "ロード");
		}
		else
		{
			int active = info->index == SaveScrollPage(p);
			int32_t number = active ? info->button->bmpSelected : info->button->bmpNormal;
			if(number >= 0)
				BmpMgr_GetInfo(gPanelBmpMgr, &sprite, number);
			StampFit(sheet, &sprite, PageNumberCell(cell));
		}
	}
	if(!SaveTransferLoad_Active())
		PaintDeleteFooter(p, sheet, chrome, loading);
	return 1;
}

static int PrepareSlotSwitch(ButtonPanel_t* panel)
{
	static const char* const variants[] = {"SGUsDtWnd990000", "SGUsDtWnd990001", "SGUsDtWnd990100", "SGUsDtWnd990101"};
	int loading = gSwitchFrom == '0';
	const char* art = variants[loading * 2 + (gGridArt[sizeof "SGUsDtWnd990000" - 2] == '1')];
	if(!gOtherChromeArt || strcmp(gOtherChromeArt, art) != 0)
	{
		Bmp_Free(&gOtherChrome);
		gOtherChromeArt = art;
	}
	if(!gOtherChrome.pixels && !PrepareGridChrome(panel, &gOtherChrome, art))
		return 0;
	return PaintSlotGrid(panel, &gFadeAfter, &gOtherChrome, gGridBitmaps, loading, 1);
}

static const Bmp_t* PaintGrid(ButtonPanel_t* p)
{
	int32_t bitmaps[MAX_ACTIONS];
	int acceptsPress = !gDelete.page && gFadePhase == GRID_STILL && PortraitPanel_Active(p);
	for(int i = 0; i < p->total; ++i)
	{
		const PanelInfo_t* info = &p->buttons[i];
		bitmaps[i] = -1;
		int focus = info->group == 2 ? i == gGridPointerFocus : i == p->focus;
		PANEL_VT(p)->getBitmap(p, &bitmaps[i], info->group, info->index, focus, 1);
		int press = MobilePad_ConfirmHeld() && info->group == 1 &&
			gPadSaveRow == (p->mobilePage - 1) * SLOT_COUNT + info->index;
		press |= info->group == 2 && MobilePad_ActionHeld(info->index == 1 ? PAD_BACK : PAD_TITLE);
		press &= acceptsPress;
		if((i == gGridClick || press) && info->button->bmpSelected >= 0)
			bitmaps[i] = info->button->bmpSelected;
	}
	size_t bytes = (size_t)p->total * sizeof bitmaps[0];
	int preview = gGridPointerFocus;
	int padActive = MobilePad_IsActive() | (MobilePad_ConfirmHeld() << 1) |
		(MobilePad_ActionHeld(PAD_BACK) << 2) | (MobilePad_ActionHeld(PAD_TITLE) << 3) |
		(MobilePad_ActionHeld(PAD_DOCK) << 4);
	int family = MobilePad_EffectiveFamily();
	if(gGridReady && memcmp(gGridBitmaps, bitmaps, bytes) == 0 &&
		gPaintedScroll == gSaveScroll && gPaintedEdge == MobileScroll_EdgeOffset(&gSaveMomentum) &&
		gPaintedTrackAlpha == gSaveTrackAlpha &&
		gPaintedPadActive == padActive && gPaintedPadFamily == family && gGridPaintedFocus == preview && gGridPaintedPreview == gSlotPreviewItem)
		return &gGridSheet;
	if(!gGridChrome.pixels)
	{
		TraceSlotSwitchStage("building chrome");
		if(!PrepareGridChrome(p, &gGridChrome, gGridArt))
			return NULL;
		TraceSlotSwitchStage("chrome ready");
	}
	if(gGridSheet.w != gGridChrome.w || gGridSheet.h != gGridChrome.h || !gGridSheet.pixels)
	{
		Bmp_Free(&gGridSheet);
		if(!Bmp_Alloc(&gGridSheet, gGridChrome.w, gGridChrome.h, PM_RGB32))
			return NULL;
	}
	if(!PaintSlotGrid(p, &gGridSheet, &gGridChrome, bitmaps, gGridArt[12] == '1', 0))
		return NULL;
	memcpy(gGridBitmaps, bitmaps, bytes);
	gGridPaintedFocus = preview;
	gGridPaintedPreview = gSlotPreviewItem;
	gPaintedScroll = gSaveScroll;
	gPaintedEdge = MobileScroll_EdgeOffset(&gSaveMomentum);
	gPaintedTrackAlpha = gSaveTrackAlpha;
	gPaintedPadActive = padActive;
	gPaintedPadFamily = family;
	gSavePixels = NextSaveSerial(gSavePixels);
	gGridReady = 1;
	return &gGridSheet;
}

const Bmp_t* SavePanel_Bitmap(uint32_t* serial, uint32_t* menuSerial)
{
	if(!SavePanel_Visible() || !gGfx->back.pixels)
		return NULL;
	if(gSavePage != gSavePanel->mobilePage)
	{
		ClearDeletePrompt();
		ResetGridPointer();
		gChosenSlot = -1;
		gSavePage = gSavePanel->mobilePage;
		if(gSavePendingPage == gSavePage && gSavePendingAction == SAVE_SCROLL_PAD && gSavePendingSlot >= 0)
			gGridPointerFocus = gSavePanel->groups[0].count + gSavePendingSlot % SLOT_COUNT;
		memset(gScrollDateReady, 0, sizeof gScrollDateReady);
		if(!gSavePendingPage)
			gSaveScroll = (gSavePage - 1) * SLOT_COUNT * SAVE_SCROLL_UNIT;
		gSaveIdentity = NextSaveSerial(gSaveIdentity);
		gGridReady = 0;
	}
	if(gGridArt)
	{
		const Bmp_t* layout = PaintGrid(gSavePanel);
		if(layout)
		{
			*serial = gSavePixels;
			*menuSerial = gSaveIdentity;
			if(gDelete.page)
			{
				const Bmp_t* prompt = DeletePromptBitmap(serial);
				if(prompt)
					return prompt;
			}
			return layout;
		}
	}
	/* The desktop compositor is never a portrait Save/Load destination. */
	return NULL;
}

static int ChapterIndex(int bitmap)
{
	int slot = bitmap - (1280 + 64 + 2);
	return slot >= 0 && slot < SLOT_COUNT * 3 && slot % 3 == 0 ? slot / 3 : -1;
}

void SavePanel_RecordChapter(int bitmap, int font, const char* text, int chapterLine)
{
	int index = ChapterIndex(bitmap);
	if(index < 0 || !gPanelBmpMgr || bitmap >= gPanelBmpMgr->count)
		return;
	int generation = gPanelBmpMgr->slots[bitmap].generation;
	if(gChapterText[index].generation != generation)
	{
		memset(gChapterText[index].text, 0, sizeof gChapterText[index].text);
		gChapterText[index].generation = generation;
	}
	gChapterText[index].font = font;
	snprintf(gChapterText[index].text[chapterLine], sizeof gChapterText[index].text[chapterLine], "%s", text);
}

static void ExtractSlotCaption(Bmp_t* caption, Bmp_t preview, Bmp_t base, int top, int bottom)
{
	const Rect_t rect = {16, top, preview.w - 17, BGI_MIN(bottom, preview.h - 1)};
	if(rect.b < rect.t)
		return;
	Bmp_Crop(&preview, &rect);
	Bmp_Crop(&base, &rect);
	if(!Bmp_Alloc(caption, preview.w, preview.h, PM_ARGB32))
		return;
	int hasInk = 0;
	for(int y = 0; y < preview.h; ++y)
	{
		const uint8_t* painted = preview.pixels + y * preview.pitch;
		const uint8_t* blank = base.pixels + y * base.pitch;
		uint32_t* to = (uint32_t*)(caption->pixels + y * caption->pitch);
		for(int x = 0; x < preview.w; ++x, painted += 4, blank += 4)
		{
			int delta = BGI_MAX(abs(painted[0] - blank[0]),
				BGI_MAX(abs(painted[1] - blank[1]), abs(painted[2] - blank[2])));
			int alpha = BGI_MAX(0, BGI_MIN(255, (delta - 2) * 5));
			uint32_t ink = (uint32_t)alpha << 24;
			if(alpha)
			{
				hasInk = 1;
				for(int c = 0; c < 3; ++c)
				{
					int value = blank[c] + (painted[c] - blank[c]) * 255 / alpha;
					ink |= (uint32_t)BGI_MAX(0, BGI_MIN(255, value)) << (8 * c);
				}
			}
			to[x] = ink;
		}
	}
	if(!hasInk)
		Bmp_Free(caption);
}

static void CaptureSlot(const ButtonPanel_t* p, const PanelInfo_t* item)
{
	Bmp_Free(&gSlotThumbnail);
	Bmp_Free(&gSlotDate);
	Bmp_Free(&gSlotChapter);
	Bmp_Free(&gSlotProgressLine);
	if(item->group != 1)
		return;

	/* The original focused-slot overlay contains the saved 4:3 capture
	 * and chapter art. Empty slots do not supply this overlay. */
	Bmp_t preview;
	int bitmap = item->button->ov[0][2];
	if(bitmap < 0 || !BmpMgr_GetInfo(gPanelBmpMgr, &preview, bitmap) ||
		!preview.pixels || preview.bpp != 4 || preview.w < 354 || preview.h < 328)
		return;
	Bmp_t thumb = preview;
	const Rect_t thumbRect = {34, 34, 353, 273};
	Bmp_Crop(&thumb, &thumbRect);
	if(!Bmp_Alloc(&gSlotThumbnail, thumb.w, thumb.h, PM_RGB32))
		return;
	Bmp_CopyRect(&gSlotThumbnail, &thumb);
	int index = CurrentChapterIndex(bitmap);
	const char* face = SlotChapterFace(index);
	SaveProgress_t progress = ResolveSlotProgress(p, item);
	SaveProgressLine_Render(&gSlotProgressLine, &progress, face, gMobileJapanese);

	if(index >= 0)
	{
		/* Later saves carry a passage heading and a separate chapter title.
		 * The Prologue uses only the first line. */
		const char* title = gChapterText[index].text[gChapterText[index].text[1][0] != 0];
		int size = p->groups[0].count == 8 ? 40 : 37;
		if(gChapterText[index].text[1][0] && gChapterText[index].text[0][0] && face)
			PortraitPanel_RenderCaption(&gSlotDate, face, 1, gChapterText[index].text[0], size,
				0x00121620u, 0x00f5f5f3u);
		if(title[0] && face)
			PortraitPanel_RenderCaption(&gSlotChapter, face, 1, title, size, 0x00121620u, 0x00f5f5f3u);
	}

	Bmp_t base;
	int plate = p->groups[0].count == 8 ? 1308 : 1316;
	if(!BmpMgr_GetInfo(gPanelBmpMgr, &base, plate) || !base.pixels ||
		base.bpp != 4 || base.w != preview.w || base.h != preview.h)
		return;
	/* Some authored captions are only available in the preview image.
	 * Its two lines start at y=293 and y=331 in both editions. */
	if(!gSlotDate.pixels && (index < 0 || gChapterText[index].text[1][0]))
		ExtractSlotCaption(&gSlotDate, preview, base, 288, 329);
	if(!gSlotChapter.pixels)
		ExtractSlotCaption(&gSlotChapter, preview, base, 330, 374);
	if(!gSlotChapter.pixels && gSlotDate.pixels)
	{
		gSlotChapter = gSlotDate;
		gSlotDate = (Bmp_t){0};
	}
}

static void StampModalSlice(const Bmp_t* plate, int top, int bottom, MobileViewport_t box)
{
	Bmp_t crop = *plate;
	Bmp_Crop(&crop, &(Rect_t){0, top, plate->w - 1, bottom});
	PortraitPanel_StampEdges(&gGridModal, &crop, box);
}

static void PaintSlotConfirmation(const Bmp_t* plate, MobileViewport_t safe, int opacity)
{
	const int trim = 30;
	int width = BGI_MIN(safe.width * 18 / 25, safe.height * 18 / 25);
	int promptH = width * plate->h / plate->w;
	int thumbW = width * 2 / 3, thumbH = thumbW * 3 / 4;
	int dateH = gSlotDate.pixels ? BGI_MIN(38, width / 13) : 0;
	int chapterH = gSlotChapter.pixels ? BGI_MIN(54, width / 10) : 0;
	int progressH = gSlotProgressLine.pixels ? BGI_MIN(44, width / 10) : 0;
	int metadataGap = progressH ? 5 : 0;
	int extend = thumbH + dateH + chapterH + progressH + metadataGap + 26;
	int left = safe.x + (safe.width - width) / 2;
	int top = safe.y + (safe.height - extend - promptH) / 2;
	int cap = promptH * trim / plate->h;
	gModalCell = (MobileViewport_t){left, top + extend, width, promptH};

	/* Extend the quiet area between the original top bevel and the
	 * authored prompt. The outside edge stays one continuous plate. */
	StampModalSlice(plate, 0, trim - 1, (MobileViewport_t){left, top, width, cap});
	StampModalSlice(plate, trim, trim + 1, (MobileViewport_t){left, top + cap, width, extend});
	StampModalSlice(plate, trim, plate->h - 1,
		(MobileViewport_t){left, top + cap + extend, width, promptH - cap});
	PaintSlotMetadata(&gGridModal, &gSlotThumbnail,
		(MobileViewport_t){left + (width - thumbW) / 2, top + cap + 9, thumbW, thumbH}, opacity);
	int metaY = top + cap + thumbH + 16;
	if(dateH)
		PaintSlotMetadata(&gGridModal, &gSlotDate,
			(MobileViewport_t){left + 19, metaY, width - 38, dateH}, opacity);
	if(chapterH)
		PaintSlotMetadata(&gGridModal, &gSlotChapter,
			(MobileViewport_t){left + 19, metaY + dateH, width - 38, chapterH}, opacity);
	if(progressH)
		PaintSlotMetadata(&gGridModal, &gSlotProgressLine,
			(MobileViewport_t){left + width / 16, metaY + dateH + chapterH + metadataGap,
				width - 2 * (width / 16), progressH}, opacity);
}

static const Bmp_t* ComposeSlotConfirmation(const Bmp_t* plate, int opacity, uint32_t serial)
{
	int width = gGridSheet.w, height = gGridSheet.h;
	if(!gGridModal.pixels)
	{
		if(!Bmp_Alloc(&gGridModal, width, height, PM_RGB32))
			return NULL;
		gModalSerial = 0;
	}
	if(gModalSerial != serial)
	{
		int safeWidth = gGridSafe.width * width / gGridOutput.width;
		int safeHeight = gGridSafe.height * height / gGridOutput.height;
		int safeX = (gGridSafe.x - gGridOutput.x) * width / gGridOutput.width;
		int safeY = (gGridSafe.y - gGridOutput.y) * height / gGridOutput.height;
		MobileViewport_t safe = {safeX, safeY, safeWidth, safeHeight};
		Blit_Dim(&gGridModal, &gGridSheet, opacity * 110 / 256);
		if(gSlotThumbnail.pixels && SettingsPanel_InPortrait())
			PaintSlotConfirmation(plate, safe, opacity);
		else
		{
			int inset = safeWidth / PORTRAIT_CONFIRMATION_INSET_DIVISOR;
			gModalCell = SettingsPanel_InPortrait() ?
				MobileViewport_Fit(plate->w, plate->h, MobileViewport_Inset(safe, inset, 0, inset, 0)) :
				MobileViewport_LandscapeConfirmation(plate->w, plate->h, safe);
			PortraitPanel_StampEdges(&gGridModal, plate, gModalCell);
		}
		for(int y = 0; y < height; ++y)
			for(int x = 0; x < width; ++x)
				gGridModal.pixels[y * gGridModal.pitch + x * 4 + 3] = 255;
		gModalSerial = serial;
	}
	return &gGridModal;
}

const Bmp_t* SavePanel_Confirmation(const Bmp_t* plate, int opacity, uint32_t* serial)
{
	if(!gGridArt || gGridOutput.width <= 0 || gGridOutput.height <= 0)
		return NULL;
	/* Keep the save card in its existing viewport after the native script
	 * releases the slot panel and while the confirmation is still fading. */
	if(gSavePanel ? !gGridReady && !PaintGrid(gSavePanel) : !gRetainedModal || !gGridSheet.pixels)
		return NULL;
	const Bmp_t* composed = ComposeSlotConfirmation(plate, opacity, *serial);
	if(composed)
		*serial |= CONFIRMATION_SAVE_GRID_FLAG;
	return composed;
}

MobileViewport_t SavePanel_ConfirmationRegion(MobileViewport_t panel)
{
	if(!gGridModal.pixels)
		return (MobileViewport_t){0};
	return (MobileViewport_t){
		panel.x + gModalCell.x * panel.width / gGridModal.w,
		panel.y + gModalCell.y * panel.height / gGridModal.h,
		gModalCell.width * panel.width / gGridModal.w,
		gModalCell.height * panel.height / gGridModal.h
	};
}

int SavePanel_ConfirmationPoint(int* x, int* y)
{
	if(!gGridModal.pixels || (unsigned)*x >= 65536u || (unsigned)*y >= 65536u)
		return 0;
	int px = *x * gGridModal.w / 65536 - gModalCell.x;
	int py = *y * gGridModal.h / 65536 - gModalCell.y;
	if(px < 0 || px >= gModalCell.width || py < 0 || py >= gModalCell.height)
		return 0;
	*x = px * 65536 / gModalCell.width;
	*y = py * 65536 / gModalCell.height;
	return 1;
}

static int OccupiedSlot(const ButtonPanel_t* panel, int button)
{
	return button >= 0 && button < panel->total && panel->buttons[button].group == 1 &&
		panel->buttons[button].button->ov[0][2] >= 0;
}

static int ReadSlotIdentity(const char* path, uint8_t header[16], uint32_t* size, uint32_t modified[2])
{
	OsFile_t* file = OS_FileOpenRead(path);
	if(!file)
		return 0;
	*size = OS_FileSize(file);
	int ok = *size > sizeof gDelete.header &&
		OS_FileRead(file, header, sizeof gDelete.header) == sizeof gDelete.header &&
		OS_FileGetTime(file, &modified[0], &modified[1]);
	OS_FileClose(file);
	return ok;
}

static int PaintDeleteCaption(int failed)
{
	char sjis[96];
	MobileLabel_t label;
	if(gDelete.overwrite)
		label = failed ? (MobileLabel_t){"Slot changed. Select it again.", "スロットが変更されました。選び直してください。"} :
			(MobileLabel_t){"Overwrite this save file?", "このセーブデータを上書きしますか？"};
	else
		label = failed ? (MobileLabel_t){"Could not delete save file.", "セーブデータを削除できませんでした。"} :
			(MobileLabel_t){"Delete this save file?", "セーブデータを削除しますか？"};
	const char* message = MobileLabel_Text(label, sjis, sizeof sjis);
	Bmp_Free(&gDelete.caption);
	return PortraitPanel_RenderCaption(&gDelete.caption, gMobileJapanese ? "serif" : "Times New Roman", 1, message, 36,
		0x00121620u, 0x00f5f5f3u);
}

static int OpenSlotPrompt(int button, int overwrite)
{
	const ButtonPanel_t* panel = gSavePanel;
	if(gDelete.page || !SavePanel_Visible() || !gGridReady || gFadePhase != GRID_STILL ||
		gSavePage != panel->mobilePage || (!overwrite && !OccupiedSlot(panel, button)))
		return 0;
	const PanelInfo_t* item = &panel->buttons[button];
	int slot = (gSavePage - 1) * SLOT_COUNT + item->index;
	int n = snprintf(gDelete.path, sizeof gDelete.path, "%sUserData\\Subarashikihibi%s%03d.sud",
		gBaseDir, panel->groups[0].count == 8 ? "ENG" : "HD", slot);
	if(n < 0 || n >= (int)sizeof gDelete.path ||
		!ReadSlotIdentity(gDelete.path, gDelete.header, &gDelete.size, gDelete.modified))
		return 0;

	/* Keep the original translucent frame and Yes/No skins. The caption
	 * is baked into the original Exit plate; copy the matching clear glass
	 * from below it before drawing the new localized description. */
	Bmp_t original, yes, no;
	gDelete.overwrite = overwrite;
	if(!BmpMgr_GetInfo(gPanelBmpMgr, &original, 1062) || original.w != 480 || original.h != 250 ||
		original.bpp != 4 || !BmpMgr_GetInfo(gPanelBmpMgr, &yes, 1056) ||
		!BmpMgr_GetInfo(gPanelBmpMgr, &no, 1059) ||
		!Bmp_Alloc(&gDelete.plate, original.w, original.h, original.mode) ||
		!Bmp_Alloc(&gDelete.painted, original.w, original.h, original.mode) || !PaintDeleteCaption(0))
	{
		ClearDeletePrompt();
		return 0;
	}
	Bmp_CopyRect(&gDelete.plate, &original);
	for(int y = 30; y < 116; ++y)
		memcpy(gDelete.plate.pixels + y * gDelete.plate.pitch + 48,
			original.pixels + (original.h - 1 - y) * original.pitch + 48, (original.w - 24) * 4);
	CaptureSlot(panel, item);
	ResetGridPointer();
	gGridPointerFocus = button;
	gDelete.page = gSavePage;
	gDelete.slot = slot;
	MobilePad_CancelPending();
	if(getenv("BGI_PREVIEW_PRESENTATION"))
		fprintf(stderr, "mobile: %s save confirmation slot=%d\n", overwrite ? "overwrite" : "delete", slot);
	Present_RequestFull();
	return 1;
}

static const Bmp_t* DeletePromptBitmap(uint32_t* serial)
{
	static int wasActive;
	static MobilePadFamily_t family;
	int active = MobilePad_IsActive();
	MobilePadFamily_t current = MobilePad_EffectiveFamily();
	int press = MobilePad_ConfirmHeld() ? DELETE_YES : MobilePad_ActionHeld(PAD_BACK) ? DELETE_NO : 0;
	static int paintedPress;
	if(gDelete.dirty || wasActive != active || family != current || paintedPress != press)
	{
		Bmp_CopyRect(&gDelete.painted, &gDelete.plate);
		const Bmp_t* label = &gDelete.caption;
		MobileViewport_t fit = MobileViewport_Fit(label->w, label->h,
			(MobileViewport_t){21, 40, 438, 57});
		PortraitPanel_Stamp(&gDelete.painted, label, fit.x, fit.y, fit.width, fit.height);
		for(int i = 0; i < 2; ++i)
		{
			Bmp_t art;
			int button = i + 1;
			int visual = gDelete.clicked == button || press == button ? 2 :
				!active && gDelete.focus == button;
			if((!gDelete.failed || button == DELETE_NO) &&
				BmpMgr_GetInfo(gPanelBmpMgr, &art, 1056 + i * 3 + visual))
			{
				int x = i ? 256 : 48;
				Bmp_t labelArt;
				int hasLabel = BmpMgr_GetInfo(gPanelBmpMgr, &labelArt, 1056 + i * 3) && labelArt.pixels;
				ConfirmationPanel_PaintButton(&gDelete.painted, x, 142, &art,
					hasLabel ? &labelArt : NULL, i ? PAD_BACK : PAD_CONFIRM,
					gSavePanel->groups[0].count == 8 ? 0x000d2d2du : FVHD_BUTTON_INK);
			}
		}
		gDelete.pixels = gSavePixels = NextSaveSerial(gSavePixels);
		paintedPress = press;
		gDelete.dirty = 0;
		wasActive = active;
		family = current;
	}
	const Bmp_t* frame = ComposeSlotConfirmation(&gDelete.painted, 256, gDelete.pixels);
	if(frame)
		*serial = gDelete.pixels;
	return frame;
}

static void FinishDeletePrompt(int choice)
{
	ButtonPanel_t* panel = gSavePanel;
	if(!gDelete.page || !SavePanel_Visible() || gSavePage != gDelete.page ||
		panel->mobilePage != gDelete.page)
	{
		ClearDeletePrompt();
		Present_RequestFull();
		return;
	}
	if(choice == DELETE_YES && !gDelete.failed)
	{
		uint8_t header[16];
		uint32_t size, modified[2];
		int same = ReadSlotIdentity(gDelete.path, header, &size, modified) && size == gDelete.size &&
			memcmp(header, gDelete.header, sizeof header) == 0 &&
			memcmp(modified, gDelete.modified, sizeof modified) == 0;
		for(const PanelEvent_t* event = panel->evHead.next; event; event = event->next)
			if(event->msg == 0x10000006u)
				same = 0;
		int overwrite = gDelete.overwrite;
		if(!same || !Panel_Allowed() || (!overwrite && (!TransitionSurfaces() || !OS_FileDelete(gDelete.path))))
		{
			ResetTransition();
			gDelete.clicked = gDelete.pressed = gDelete.hover = gDelete.focus = 0;
			gDelete.failed = gDelete.dirty = 1;
			if(!PaintDeleteCaption(1))
			{
				ClearDeletePrompt();
				ResetGridPointer();
			}
			Present_RequestFull();
			return;
		}
		if(overwrite)
		{
			SaveTransferLoad_Choose(gDelete.slot, 1);
			SavePanel_ImportChanged();
		}
		else
		{
			if(getenv("BGI_PREVIEW_PRESENTATION"))
				fprintf(stderr, "mobile: deleted save slot=%d\n", gDelete.slot);
			Bmp_CopyRect(&gFadeBefore, &gGridSheet);
			gFadePhase = GRID_REFRESH_WAIT;
			gRefreshingSlot = gDelete.slot % SLOT_COUNT;
			gRefreshIdentity = gSaveIdentity;
			gFadeTime = gFadeNext = GetTicks();
			/* The script accepts the page event even for the selected page. */
			ButtonPanel_PushEvent(panel, 0x10000006u, (uint32_t)(gDelete.page - 1), 1);
		}
	}
	ClearDeletePrompt();
	ResetGridPointer();
	Bmp_Free(&gSlotThumbnail);
	Bmp_Free(&gSlotDate);
	Bmp_Free(&gSlotChapter);
	Bmp_Free(&gSlotProgressLine);
	Present_RequestFull();
}

static int DeleteButtonAt(int x, int y)
{
	if(!SavePanel_ConfirmationPoint(&x, &y))
		return 0;
	x = x * 480 / 65536;
	y = y * 250 / 65536;
	if(y < 128 || y > 205)
		return 0;
	if(!gDelete.failed && x >= 34 && x < 235)
		return DELETE_YES;
	return x >= 243 && x < 446 ? DELETE_NO : 0;
}

static void DeletePromptPointer(int phase, int x, int y)
{
	if(gDelete.clicked)
		return;
	int button = phase == CONFIG_POINTER_CANCEL ? 0 : DeleteButtonAt(x, y);
	uint32_t now = GetTicks();
	if(phase == CONFIG_POINTER_DOWN)
	{
		gDelete.pressed = button;
		gDelete.holdHaptic = 0;
		gDelete.pointerAt = now;
	}
	if(phase == CONFIG_POINTER_UP && button && button == gDelete.pressed)
	{
		gDelete.clicked = button;
		gDelete.pointerAt = now;
	}
	gDelete.hover = button == gDelete.pressed ? button : 0;
	int focus = phase == CONFIG_POINTER_HOVER ||
		(gDelete.hover && now - gDelete.pointerAt >= PANEL_TOUCH_HOVER_MS) ? button : 0;
	if(phase == CONFIG_POINTER_CANCEL || phase == CONFIG_POINTER_UP)
		gDelete.pressed = gDelete.hover = focus = 0;
	if(focus != gDelete.focus || gDelete.clicked)
	{
		gDelete.focus = focus;
		gDelete.dirty = 1;
		Present_RequestFull();
	}
}

static int IsBackButton(const ButtonPanel_t* p, int index)
{
	const PanelInfo_t* info = &p->buttons[index];
	if(info->group != 2)
		return 0;
	for(int i = p->total - (int)p->groups[2].count; i < p->total; ++i)
		if(p->buttons[i].hasBitmap && p->buttons[i].button->x < info->button->x)
			return 0;
	return 1;
}

void SavePanel_ClearPadFocus(void)
{
	if(gPadSaveRow >= 0)
	{
		gGridPointerFocus = gPadSaveRow = -1;
		gGridReady = 0;
		if(SavePanel_Visible())
			PANEL_VT(gSavePanel)->setFocus(gSavePanel, -1, 0);
		Present_RequestFull();
	}
}

static int PadLoadSlotAvailable(const ButtonPanel_t* panel, int slot)
{
	if(SaveTransferLoad_Active())
		return SaveTransferLoad_CanChoose();
	int pages = panel->groups[0].count;
	/* The visible page already has the edition's authored occupancy and
	 * enabled state. Disk dates are only needed to find an off-page save. */
	if(slot / SLOT_COUNT + 1 == panel->mobilePage)
	{
		int button = pages + slot % SLOT_COUNT;
		return OccupiedSlot(panel, button) && panel->buttons[button].button->enabled;
	}
	return *SaveScrollDate(pages == 8, slot) != 0;
}

static void SetPadSaveRow(ButtonPanel_t* panel, int slot, int page)
{
	gChosenSlot = -1;
	gPadSaveRow = slot;
	gSlotPreviewItem = -1;
	int first = (page - 1) * SLOT_COUNT;
	int scroll = first * SAVE_SCROLL_UNIT;
	if(slot >= 0)
	{
		int top = slot * SAVE_SCROLL_UNIT;
		int bottom = (slot + 1) * SAVE_SCROLL_UNIT - gSaveList.height * SAVE_SCROLL_UNIT / gSaveRow;
		scroll = top < gSaveScroll ? top : BGI_MAX(gSaveScroll, bottom);
		if(page != panel->mobilePage)
			scroll = BGI_MAX(first * SAVE_SCROLL_UNIT, scroll);
		if(getenv("BGI_PREVIEW_PRESENTATION"))
			fprintf(stderr, "mobile: save pad focus slot=%d\n", slot);
	}
	SaveScrollSet(scroll);
	gGridPointerFocus = slot >= 0 && page == panel->mobilePage ?
		panel->groups[0].count + slot % SLOT_COUNT : -1;
	/* Keep the current sheet valid until it has been repainted into the
	 * transition buffer or presented normally. */
	Present_RequestFull();
}

static void PagePadSaveRow(ButtonPanel_t* panel, int direction)
{
	int page = panel->mobilePage + direction;
	gSaveTrackUntil = GetTicks() + 520;
	Present_RequestFull();
	if(page < 1 || page > panel->groups[0].count)
		return;
	int first = (page - 1) * SLOT_COUNT;
	int slot = first + (gPadSaveRow < 0 ? 0 : gPadSaveRow % SLOT_COUNT);
	if(gGridArt && gGridArt[12] == '1' && !PadLoadSlotAvailable(panel, slot))
	{
		slot = first;
		while(slot < first + SLOT_COUNT && !PadLoadSlotAvailable(panel, slot))
			++slot;
		if(slot == first + SLOT_COUNT)
			slot = -1;
	}
	RequestSaveScrollPage(page, slot, SAVE_SCROLL_PAD);
}

static void MovePadSaveRow(ButtonPanel_t* panel, MobilePadAction_t action)
{
	if(action == PAD_MOVE_UP || action == PAD_MOVE_DOWN)
		gSaveTrackUntil = GetTicks() + 520;
	int pages = panel->groups[0].count;
	int count = pages * SLOT_COUNT;
	int loading = gGridArt && gGridArt[12] == '1';
	int row = gPadSaveRow;
	int direction = row >= 0 && action == PAD_MOVE_UP ? -1 : 1;
	int start = row < 0 ? gSaveScroll / SAVE_SCROLL_UNIT : row + direction;
	int next = start;
	for(; (unsigned)next < (unsigned)count; next += direction)
		if(!loading || PadLoadSlotAvailable(panel, next))
			break;
	if(row < 0 && next == count)
		for(next = start - 1; next >= 0; --next)
			if(!loading || PadLoadSlotAvailable(panel, next))
				break;
	if((unsigned)next >= (unsigned)count)
		return;

	int page = next / SLOT_COUNT + 1;
	if(page != panel->mobilePage)
		RequestSaveScrollPage(page, next, SAVE_SCROLL_PAD);
	else
		SetPadSaveRow(panel, next, page);
}

static int PadSaveFooter(const ButtonPanel_t* panel, int back)
{
	for(int i = panel->total - (int)panel->groups[2].count; i < panel->total; ++i)
	{
		const PanelInfo_t* info = &panel->buttons[i];
		if(info->index == (back ? 1 : 0) && info->hasBitmap && info->button->enabled && gGridCells[i].width)
			return i;
	}
	return -1;
}

static void ChooseImportSlot(const ButtonPanel_t* panel, int slot)
{
	if(SaveTransferLoad_Occupied(slot))
	{
		int page = slot / SLOT_COUNT + 1;
		if(page != panel->mobilePage)
			RequestSaveScrollPage(page, slot, SAVE_SCROLL_SELECT);
		else
			OpenSlotPrompt(panel->groups[0].count + slot % SLOT_COUNT, 1);
		return;
	}
	SaveTransferLoad_Choose(slot, 0);
	SavePanel_ImportChanged();
}

int SavePanel_Pad(MobilePadAction_t action, uint32_t scope)
{
	gSaveMomentum.active = 0;
	ButtonPanel_t* panel = gSavePanel;
	if(!gGridReady || scope != VisibleSaveIdentity() || !SavePanel_Visible() || gFadePhase != GRID_STILL)
	{
		/* A page rebuild or a declined confirmation can briefly own the
		 * view serial. Carry shoulder input through that same grid. */
		if((action == PAD_PREVIOUS_PAGE || action == PAD_NEXT_PAGE) && !gRestoringStory &&
			(gSavePendingPage || gFadePhase == GRID_REFRESH_WAIT || gChosenSlot >= 0))
		{
			gPadPageDelta = BGI_MAX(-12, BGI_MIN(12, gPadPageDelta + (action == PAD_NEXT_PAGE ? 1 : -1)));
			return 1;
		}
		return 0;
	}
	if(gDelete.page)
	{
		if(!gDelete.clicked && (action == PAD_BACK || (action == PAD_CONFIRM && !gDelete.failed)))
		{
			gDelete.clicked = action == PAD_CONFIRM ? DELETE_YES : DELETE_NO;
			gDelete.pointerAt = GetTicks();
			gDelete.dirty = 1;
			Present_RequestFull();
		}
		return 1;
	}
	if(gImportRefreshPage || (SaveTransferLoad_Active() && !SaveTransferLoad_CanChoose()) ||
		(SaveTransferLoad_Active() && action == PAD_DOCK) ||
		(SaveTransferLoad_Status().en && action == PAD_TITLE))
		return 1;
	if(action == PAD_PREVIOUS_PAGE || action == PAD_NEXT_PAGE)
	{
		PagePadSaveRow(panel, action == PAD_NEXT_PAGE ? 1 : -1);
		return 1;
	}
	if(action == PAD_MOVE_UP || action == PAD_MOVE_DOWN ||
		(action == PAD_CONFIRM && gPadSaveRow < 0))
	{
		MovePadSaveRow(panel, action);
		return 1;
	}
	if(action == PAD_CONFIRM && SaveTransferLoad_CanChoose() && gPadSaveRow >= 0)
	{
		ChooseImportSlot(panel, gPadSaveRow);
		return 1;
	}
	int item = -1;
	if(action == PAD_BACK || action == PAD_TITLE)
		item = PadSaveFooter(panel, action == PAD_BACK);
	else if(gPadSaveRow >= 0 && (action == PAD_CONFIRM || action == PAD_DOCK))
	{
		int page = gPadSaveRow / SLOT_COUNT + 1;
		if(page != panel->mobilePage)
		{
			RequestSaveScrollPage(page, gPadSaveRow, action == PAD_DOCK ? SAVE_SCROLL_DELETE : SAVE_SCROLL_SELECT);
			return 1;
		}
		item = panel->groups[0].count + gPadSaveRow % SLOT_COUNT;
		if(action == PAD_DOCK)
		{
			OpenSlotPrompt(item, 0);
			return 1;
		}
	}
	if(item >= 0)
	{
		MobileViewport_t cell = NativeSaveCell(panel, item);
		if(cell.width > 0 && cell.height > 0)
		{
			int x = (cell.x + cell.width / 2) * 65536 / gGridSheet.w;
			int y = (cell.y + cell.height / 2) * 65536 / gGridSheet.h;
			if(panel->buttons[item].group == 1)
				SavePanel_Tap(scope, x, y);
			else
			{
				SavePanel_Pointer(scope, CONFIG_POINTER_DOWN, x, y);
				SavePanel_Pointer(scope, CONFIG_POINTER_UP, x, y);
			}
		}
	}
	return 1;
}

static MobileViewport_t NativeSaveCell(const ButtonPanel_t* panel, int i)
{
	const PanelInfo_t* item = &panel->buttons[i];
	if(item->group == 2)
		return item->index < 2 ? SaveFooterCell(panel, item->index) : (MobileViewport_t){0};
	if(item->group != 1)
		return gGridCells[i];
	MobileViewport_t slot = SaveScrollCell((panel->mobilePage - 1) * SLOT_COUNT + item->index);
	int bottom = BGI_MIN(slot.y + slot.height, gSaveList.y + gSaveList.height);
	slot.y = BGI_MAX(slot.y, gSaveList.y);
	slot.height = BGI_MAX(0, bottom - slot.y);
	return slot;
}

static int RequestSaveScrollPage(int page, int slot, int action)
{
	ButtonPanel_t* panel = gSavePanel;
	if(!SavePanel_Visible() || !gGridReady || gFadePhase != GRID_STILL || gSavePendingPage ||
		page < 1 || page > panel->groups[0].count || (page == panel->mobilePage && action != SAVE_SCROLL_REFRESH) ||
		!TransitionSurfaces())
		return 0;
	if(action == SAVE_SCROLL_DELETE)
	{
		char path[0x104];
		int n = snprintf(path, sizeof path, "%sUserData\\Subarashikihibi%s%03d.sud", gBaseDir,
			panel->groups[0].count == 8 ? "ENG" : "HD", slot);
		if(slot < 0 || n < 0 || n >= (int)sizeof path || !ReadSlotIdentity(path, gScrollDeleteIdentity.header,
			&gScrollDeleteIdentity.size, gScrollDeleteIdentity.modified))
			return 0;
	}
	/* The original VM still decides all loads, overwrites and deletions.
	 * Move the grid immediately using disk-backed rows, then retain that
	 * view while the script loads the new page's original preview assets. */
	if(action == SAVE_SCROLL_PAD)
	{
		SetPadSaveRow(panel, slot, page);
		gGridReady = 0;
		PaintGrid(panel);
	}
	Bmp_CopyRect(&gFadeBefore, &gGridSheet);
	gSavePendingPage = page;
	gSavePendingSlot = slot;
	gSavePendingAction = action;
	gSavePendingAt = GetTicks();
	gFadePhase = GRID_REFRESH_WAIT;
	gRefreshingSlot = -1;
	gRefreshIdentity = gSaveIdentity;
	gFadeTime = gFadeNext = gSavePendingAt;
	ButtonPanel_PushEvent(panel, 0x10000006u, (uint32_t)(page - 1), 1);
	Present_RequestFull();
	return 1;
}

static void UpdateSaveScroll(uint32_t now)
{
	if(gSavePendingPage && now - gSavePendingAt > GRID_WAIT_MS + 300)
	{
		gSavePendingPage = 0;
		gSavePendingSlot = -1;
	}
	if(!gSavePanel || !gGridReady || !SavePanel_Visible() || gFadePhase != GRID_STILL || gDelete.page)
		return;
	if(gSavePendingPage && gSavePendingPage == gSavePage)
	{
		int slot = gSavePendingSlot, action = gSavePendingAction;
		gSavePendingPage = 0;
		gSavePendingSlot = -1;
		if(slot >= 0 && slot / SLOT_COUNT == gSavePage - 1)
		{
			int button = gSavePanel->groups[0].count + slot % SLOT_COUNT;
			if(action == SAVE_SCROLL_DELETE)
			{
				if(OpenSlotPrompt(button, 0) && (gDelete.size != gScrollDeleteIdentity.size ||
					memcmp(gDelete.header, gScrollDeleteIdentity.header, sizeof gDelete.header) ||
					memcmp(gDelete.modified, gScrollDeleteIdentity.modified, sizeof gDelete.modified)))
					ClearDeletePrompt();
			}
			else if(action == SAVE_SCROLL_PAD ||
				(action == SAVE_SCROLL_PREVIEW && OccupiedSlot(gSavePanel, button)))
			{
				gGridPointerFocus = button;
				gGridReady = 0;
			}
			else if(action == SAVE_SCROLL_SELECT)
			{
				MobileViewport_t cell = NativeSaveCell(gSavePanel, button);
				if(cell.height > 0)
					SavePanel_Tap(VisibleSaveIdentity(), (cell.x + cell.width / 2) * 65536 / gGridSheet.w,
						(cell.y + cell.height / 2) * 65536 / gGridSheet.h);
			}
		}
		Present_RequestFull();
	}
	if((int32_t)(now - gSaveTrackNext) >= 0)
	{
		int remaining = (int32_t)(gSaveTrackUntil - now);
		int target = gSaveScrolling || remaining > 270 ? 210 : remaining > 0 ? 104 : 0;
		int alpha = gSaveTrackAlpha + BGI_MAX(-18, BGI_MIN(24, target - gSaveTrackAlpha));
		if(gSaveTrackAlpha != alpha)
		{
			gSaveTrackAlpha = alpha;
			Present_RequestFull();
		}
		gSaveTrackNext = now + 16;
	}
	if(gPadPageDelta && !gSavePendingPage)
	{
		int step = gPadPageDelta > 0 ? 1 : -1;
		gPadPageDelta -= step;
		PagePadSaveRow(gSavePanel, step);
	}
}

int SavePanel_Wheel(uint32_t serial, int delta)
{
	if(!delta || !gGridReady || serial != VisibleSaveIdentity() || !SavePanel_Visible() ||
		gFadePhase != GRID_STILL || gImportRefreshPage ||
		(SaveTransferLoad_Active() && !SaveTransferLoad_CanChoose()))
		return 0;
	if(!gDelete.page)
	{
		gSaveMomentum.active = 0;
		SaveScrollSet(gSaveScroll - delta * SAVE_SCROLL_UNIT);
	}
	return 1;
}

static int SaveListPointer(const ButtonPanel_t* panel, int phase, int x, int y)
{
	int px = x * gGridSheet.w / 65536, py = y * gGridSheet.h / 65536;
	int pages = panel->groups[0].count;
	int slot = SaveScrollSlotAt(px, py, pages);
	if(phase == CONFIG_POINTER_DOWN)
	{
		MobileScroll_Begin(&gSaveMomentum, GetTicks());
		gSaveThumbDrag = px >= gSaveTrack.x - 4 && px <= gSaveTrack.x + gSaveTrack.width + 5 &&
			py >= gSaveTrack.y && py < gSaveTrack.y + gSaveTrack.height;
		gSaveScrollDown = slot >= 0 || gSaveThumbDrag;
		gSaveScrolling = 0;
		gSaveScrollAt = gSaveScrollLast = py;
		gSaveDownSlot = slot;
		gSaveDownAt = GetTicks();
		if(gSaveThumbDrag)
		{
			gSaveScrolling = 1;
			SaveScrollSet((py - gSaveTrack.y) * SaveScrollLimit(panel) / gSaveTrack.height);
			return 1;
		}
	}
	if(!gSaveScrollDown)
		return 0;
	if((phase == CONFIG_POINTER_MOVE || phase == CONFIG_POINTER_UP) &&
		(gSaveScrolling || abs(py - gSaveScrollAt) > BGI_MAX(5, gSaveRow / 7)))
	{
		gSaveScrolling = 1;
		gGridPressed = gGridHold = gDeleteCandidate = gGridPointerFocus = -1;
		if(gSaveThumbDrag)
		{
			int range = SaveScrollLimit(panel);
			int next = (py - gSaveTrack.y) * range / gSaveTrack.height;
			int previous = (gSaveScrollLast - gSaveTrack.y) * range / gSaveTrack.height;
			MobileScroll_Drag(&gSaveMomentum, (next - previous) * gSaveRow / SAVE_SCROLL_UNIT, GetTicks());
			SaveScrollSet(next);
		}
		else
		{
			int delta = gSaveScrollLast - py;
			MobileScroll_Drag(&gSaveMomentum, delta, GetTicks());
			SaveScrollSet(gSaveScroll + delta * SAVE_SCROLL_UNIT / gSaveRow);
		}
		gSaveScrollLast = py;
		if(phase != CONFIG_POINTER_UP)
			return 1;
	}
	if(phase == CONFIG_POINTER_UP)
	{
		int wasScrolling = gSaveScrolling;
		if(wasScrolling)
		{
			gSaveMomentumScope = gSaveIdentity;
			MobileScroll_Release(&gSaveMomentum, GetTicks(), gSaveList.height);
		}
		gSaveScrollDown = gSaveThumbDrag = gSaveScrolling = 0;
		if(wasScrolling)
			return 1;
		if(slot >= 0 && slot == gSaveDownSlot && slot / SLOT_COUNT != panel->mobilePage - 1)
		{
			uint32_t held = GetTicks() - gSaveDownAt;
			int action = SaveTransferLoad_Active() ? SAVE_SCROLL_SELECT : held >= DELETE_HOLD_MS ? SAVE_SCROLL_DELETE :
				held >= PANEL_TOUCH_HOVER_MS ? SAVE_SCROLL_PREVIEW : SAVE_SCROLL_SELECT;
			RequestSaveScrollPage(slot / SLOT_COUNT + 1, slot, action);
			return 1;
		}
	}
	return gSaveScrolling;
}

static int GridHit(const ButtonPanel_t* p, int x, int y, int32_t offset[2])
{
	x = x * gGridSheet.w / 65536;
	y = y * gGridSheet.h / 65536;
	for(int i = 0; i < p->total; ++i)
	{
		const PanelInfo_t* info = &p->buttons[i];
		MobileViewport_t cell = NativeSaveCell(p, i);
		if(x < cell.x || x >= cell.x + cell.width || y < cell.y || y >= cell.y + cell.height)
			continue;
		if(info->group == 1 && SaveTransferLoad_Active())
		{
			if(!SaveTransferLoad_CanChoose())
				continue;
			offset[0] = offset[1] = 0;
			return i;
		}
		if(!info->hasBitmap || !info->button->enabled || info->button->hitMaskBmp == -2 ||
			(info->group == 1 && info->index == gRefreshingSlot))
			continue;
		Rect_t bounds;
		info->virt->vt->screenRect(info->virt, &bounds);
		offset[0] = (bounds.r - bounds.l) / 2;
		offset[1] = (bounds.b - bounds.t) / 2;
		return i;
	}
	return -1;
}

int SavePanel_Pointer(uint32_t serial, int phase, int x, int y)
{
	ButtonPanel_t* panel = gSavePanel;
	if(gDelete.page)
	{
		if(serial == VisibleSaveIdentity() && SavePanel_Visible())
			DeletePromptPointer(phase, x, y);
		return 1;
	}
	if(phase == CONFIG_POINTER_CANCEL)
	{
		gSaveScrollDown = gSaveScrolling = gSaveThumbDrag = 0;
		ResetGridPointer();
		Present_RequestFull();
		return 1;
	}
	if(!gGridReady || serial != VisibleSaveIdentity() || !SavePanel_Visible() || gImportRefreshPage ||
		(SaveTransferLoad_Active() && !SaveTransferLoad_CanChoose()) || gFadePhase != GRID_STILL || gGridTapSerial)
	{
		if(phase == CONFIG_POINTER_UP)
			gGridPressed = gGridHold = gDeleteCandidate = -1;
		return 1;
	}

	if(phase == CONFIG_POINTER_DOWN && gSaveMomentumScope == gSaveIdentity && MobileScroll_Stop(&gSaveMomentum))
	{
		gSaveScrollDown = gSaveScrolling = gSaveThumbDrag = 0;
		ResetGridPointer();
		Present_RequestFull();
		return 1;
	}
	if(SaveListPointer(panel, phase, x, y))
		return 1;
	int32_t offset[2];
	int button = (unsigned)x < 65536u && (unsigned)y < 65536u ? GridHit(panel, x, y, offset) : -1;
	if(phase == CONFIG_POINTER_DOWN)
	{
		gChosenSlot = -1;
		gSlotPreviewItem = -1;
		gGridPressed = button;
		gGridHoldHaptic = 0;
		gGridHoldAt = GetTicks();
		gDeleteCandidate = !SaveTransferLoad_Active() && OccupiedSlot(panel, button) ? button : -1;
		gDeleteX = x;
		gDeleteY = y;
	}
	if((phase == CONFIG_POINTER_MOVE || phase == CONFIG_POINTER_UP) && gGridPressed >= 0 &&
		(button != gGridPressed || abs(x - gDeleteX) > 1100 || abs(y - gDeleteY) > 1100))
		gGridPressed = gDeleteCandidate = -1;
	if(phase == CONFIG_POINTER_UP && gDeleteCandidate >= 0 && GetTicks() - gGridHoldAt >= DELETE_HOLD_MS)
	{
		int held = gDeleteCandidate;
		gDeleteCandidate = -1;
		OpenSlotPrompt(held, 0);
		gGridPressed = gGridHold = -1;
		return 1;
	}
	int footer = button >= 0 && panel->buttons[button].group == 2;
	int slot = button >= 0 && panel->buttons[button].group == 1;
	int preview = slot && gGridPreview.width > 0;
	int activate = phase == CONFIG_POINTER_UP && button >= 0 && button == gGridPressed;
	if(preview && GetTicks() - gGridHoldAt >= PANEL_TOUCH_HOVER_MS)
		activate = 0;
	int defer = activate && footer;
	if(defer)
	{
		gGridTapAt = GetTicks() + PANEL_TOUCH_CLICK_MS;
		gGridTapX = x;
		gGridTapY = y;
		gGridTapSerial = serial;
		gGridClick = button;
	}
	gGridHold = (footer || slot) && button == gGridPressed ? button : -1;
	int focus = (footer || slot) && (phase == CONFIG_POINTER_HOVER ||
		(gGridHold >= 0 && GetTicks() - gGridHoldAt >= PANEL_TOUCH_HOVER_MS)) ? button : -1;
	if(phase == CONFIG_POINTER_UP)
	{
		gGridPressed = gGridHold = gDeleteCandidate = -1;
		focus = -1;
	}
	if(focus != gGridPointerFocus || defer)
	{
		gGridPointerFocus = focus;
		Present_RequestFull();
	}
	if(activate && !defer)
		SavePanel_Tap(serial, x, y);
	return 1;
}

void SavePanel_Tap(uint32_t serial, int x, int y)
{
	ButtonPanel_t* p = gSavePanel;
	if(gDelete.page || gImportRefreshPage || gFadePhase != GRID_STILL || serial != VisibleSaveIdentity() ||
		(unsigned)x >= 65536 || (unsigned)y >= 65536 || !SavePanel_Visible() || gSavePage != p->mobilePage)
		return;
	if(gSaveMomentumScope == gSaveIdentity && MobileScroll_Stop(&gSaveMomentum))
	{
		Present_RequestFull();
		return;
	}
	int32_t point[2] = {x * gGfx->back.w / 65536, y * gGfx->back.h / 65536};
	int32_t offset[2];
	int hit = gGridArt && gGridReady ? GridHit(p, x, y, offset) : ButtonPanel_HitTestAt(p, point, offset, 1);
	if(hit < 0)
		return;
	const PanelInfo_t* info = &p->buttons[hit];
	if(SaveTransferLoad_Active() && info->group == 1)
	{
		ChooseImportSlot(p, (p->mobilePage - 1) * SLOT_COUNT + info->index);
		return;
	}
	if(SaveTransferLoad_Status().en && info->group == 2 && info->index == 0)
		return;
	if(info->group == 0)
	{
		gChosenSlot = -1;
		SaveScrollSet(info->index * SLOT_COUNT * SAVE_SCROLL_UNIT);
		RequestSaveScrollPage(info->index + 1, -1, SAVE_SCROLL_VIEW);
		return;
	}
	p->clickX = offset[0];
	p->clickY = offset[1];
	int back = IsBackButton(p, hit);
	int decided;
	if(back && SaveTransferLoad_Status().en)
		decided = Reading_SaveTransferTransition(p, hit, 1);
	else if(back && Reading_TitleOwns(PORTRAIT_SAVE_SERIAL))
		decided = Reading_TitleTransition(p, hit, PORTRAIT_SAVE_SERIAL, PORTRAIT_COVER_TITLE_SERIAL, NULL);
	else
		decided = PortraitPanel_Decide(p, hit);
	if(decided)
	{
		if(info->group != 1)
		{
			gChosenSlot = -1;
			gPadPageDelta = 0;
		}
		if(info->group == 2 && info->index == 0)
			BeginSlotSwitch();
		else if(back)
		{
			if(SaveTransferLoad_Status().en)
				Bmp_Free(&gGridChrome);
			SaveTransferLoad_Back();
			BeginSlotDeparture();
		}
		if(gGridReady)
			CaptureSlot(p, info);
		if(info->group == 1)
		{
			gChosenSlot = (gSavePage - 1) * SLOT_COUNT + info->index;
			gChosenWithPad = MobilePad_IsActive() && gPadSaveRow == gChosenSlot;
			gScrollDateReady[gChosenSlot] = 0;
			gSlotPreviewItem = hit;
			gGridPointerFocus = hit;
			PANEL_VT(p)->setFocus(p, hit, 0);
			PANEL_VT(p)->setSelection(p, info->group, info->index);
			if(gGridReady)
				PaintGrid(p);
		}
		Present_RequestFull();
	}
}

void SavePanel_ImportChanged(void)
{
	int slot = SaveTransferLoad_TakeRefresh();
	if(slot >= 0)
	{
		gScrollDateReady[slot] = 0;
		gImportRefreshPage = slot / SLOT_COUNT + 1;
		gImportRefreshUntil = GetTicks() + 4000;
		gChosenSlot = gGridPointerFocus = gSlotPreviewItem = -1;
	}
	if(gSavePanel)
		gGridReady = 0;
	Present_RequestFull();
}

int SavePanel_HitMap(uint32_t serial, int fields[SAVE_PANEL_HIT_MAP])
{
	const ButtonPanel_t* p = gSavePanel;
	if(!SavePanel_Visible() || serial != VisibleSaveIdentity() || gSavePage != p->mobilePage)
		return 0;
	int pages = (int)p->groups[0].count;
	int width = gGfx->back.w, height = gGfx->back.h;
	fields[0] = pages;
	fields[1] = p->mobilePage;
	int count = 2;
	for(int i = 0; i < pages + SLOT_COUNT; ++i)
	{
		if(gGridArt && gGridReady)
		{
			MobileViewport_t cell = NativeSaveCell(p, i);
			fields[count++] = (cell.x + cell.width / 2) * 65536 / gGridSheet.w;
			fields[count++] = (cell.y + cell.height / 2) * 65536 / gGridSheet.h;
			continue;
		}
		DispObj_t* button = p->buttons[i].virt;
		if(!button)
			return 0;
		Rect_t bounds;
		button->vt->screenRect(button, &bounds);
		fields[count++] = BGI_MAX(0, BGI_MIN(width - 1, (bounds.l + bounds.r + 1) / 2)) * 65536 / width;
		fields[count++] = BGI_MAX(0, BGI_MIN(height - 1, (bounds.t + bounds.b + 1) / 2)) * 65536 / height;
	}
	return count;
}
