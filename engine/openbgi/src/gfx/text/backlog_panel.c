/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/display.h"
#include "bgi/engine.h"
#include "bgi/gfx.h"
#include "bgi/gfx/backlog_panel.h"
#include "bgi/gfx/compositor.h"
#include "bgi/gfx/gfxmgr.h"
#include "bgi/gfx/hud_layout.h"
#include "bgi/gfx/objects.h"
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

/* The original logwnd owns the ring, voice targets, knob and close animation.
 * These tables only increase its portrait geometry. Match exact revisions,
 * since other language patches can use different constants or bytecode. */
static const struct BacklogScript {
	uint32_t size, fingerprint, japaneseFingerprint;
	uint16_t frame, knob, nameLineSize;
	uint16_t rows[7], height[2], travel[3], lowerArrow, footer[3];
	int rowCount, rowPitch, track, arrowY, footerY;
} scripts[] = {
	{
		7536, 0xd069ae99u, 0, 0x01cd, 0x0247, 0x0f6c,
		{0x006a, 0x1123, 0x113a, 0x1231, 0x16fb, 0x1758, 0x17a7},
		{0x0197, 0x01ee}, {0x0087, 0x0277, 0x0790}, 0x1537,
		{0x196c, 0x1a1d, 0x1ace}, 20, 40, 770, 850, 915
	},
	{
		7664, 0xe2815194u, 0xb5978c24u, 0x01c7, 0x0241, 0x0f74,
		{0x0067, 0x122d, 0x1241, 0x12b6, 0x177d, 0x17d7, 0x1823},
		{0x0191, 0x01e8}, {0x0081, 0x0271, 0x078a}, 0x15b9,
		{0x19e5, 0x1a96, 0x1b47}, 14, 45, 732, 852, 913
	},
};

static const struct BacklogScript* gScript;
static const Thread_t* gThread;
static uint32_t gModuleBase, gKnobHandle, gIdentity, gPixelSerial, gRowsGeneration, gRasterGeneration;
static int gExtraRows, gDelta;
static Window_t* gWindow;
static ButtonPanel_t* gPanel;
static Bmp_t gPortrait, gScene, gBackdrop, gPaperRaster, gTrack, gFooterPlate, gFooterBand;
static MobileViewport_t gOutput, gSafe, gPaper, gFooter[3], gScrollbar, gScrollArrows[2];
static MobileViewport_t gGameplaySource;
static int gFocus = -1, gPressed = -1, gDownY, gLastY, gDragging, gDown, gDownOnPaper,
	gBarGrab, gThumbHeight, gThumbOffset;
static int gFooterAction[3], gHoldHaptic;
static int gFooterShift;
static MobileScroll_t gBacklogMomentum;
static int gBacklogCarry, gBacklogStep, gBacklogBounce, gDownX;
static uint32_t gPressAt;
static Rect_t gPaperSource;
enum { BACKLOG_LAYOUT_WIDTH = 720 };
enum { BAR_REST = 100, BAR_BRIGHT = 240, BAR_RISE_MS = 95,
	BAR_DIM_MS = 180, BAR_IDLE_MS = 1000, BAR_HIDE_MS = 170, BAR_WHEEL_MS = 140 };
static struct {
	uint32_t changedAt, nextFrame, wheelUntil;
	int opacity, from, active, knobY;
} gBarFade;

static int IsSteam(void) { return gScript == scripts; }
static int BacklogPixels(int units)
{
	return (units * gPortrait.w + BACKLOG_LAYOUT_WIDTH / 2) / BACKLOG_LAYOUT_WIDTH;
}

static int InTable(uint32_t offset, const uint16_t* offsets, size_t count)
{
	for(size_t i = 0; i < count; i++)
		if(offset == offsets[i])
			return 1;
	return 0;
}

int BacklogPanel_Immediate(const Thread_t* t, int value)
{
	if((!gMobileReading && !gMobileJapanese) || (value != 14 && value != 20 && value != 32 && value != 34 && value != 960 &&
		value != 770 && value != 732 && value != 850 && value != 852 &&
		value != 915 && value != 913))
		return value;
	if(!gWindow && (value == 14 || value == 20))
	{
		const ModuleNode_t* m = Thread_OpcodeModule(t);
		if(m && strcmp(m->name, "logwnd._bp") == 0)
		{
			for(size_t i = 0; i < sizeof scripts / sizeof *scripts; i++)
			{
				const struct BacklogScript* s = &scripts[i];
				if(m->size != s->size || t->opIP - m->base != s->rows[0])
					continue;
				if(Thread_ModuleFingerprint(t, m) != (gMobileJapanese ? s->japaneseFingerprint : s->fingerprint))
					continue;
				gScript = s;
				gThread = t;
				gModuleBase = m->base;
				gExtraRows = gDelta = 0;
				if(SettingsPanel_InPortrait() && gOutput.width > 0)
				{
					int paperWidth = IsSteam() ? 1254 : 1198;
					int paperHeight = IsSteam() ? 890 : 839;
					int availableWidth = BGI_MAX(1, gSafe.width * BACKLOG_LAYOUT_WIDTH / gOutput.width - 18);
					int availableHeight = gSafe.height * BACKLOG_LAYOUT_WIDTH / gOutput.width - 106;
					int rows = (availableHeight * paperWidth / availableWidth - paperHeight) / s->rowPitch;
					gExtraRows = BGI_MIN(43, BGI_MAX(12, rows));
					gDelta = gExtraRows * s->rowPitch;
				}
				break;
			}
		}
	}
	if(!gDelta || !gScript || t != gThread || t->opIP < gModuleBase)
		return value;
	uint32_t offset = t->opIP - gModuleBase;
	/* Let the authored row budget a full-size line for the enlarged name. */
	if(offset == gScript->nameLineSize && value == (IsSteam() ? 32 : 34))
		return BACKLOG_PORTRAIT_FONT_SIZE;
	if(value == gScript->rowCount && InTable(offset, gScript->rows, 7))
		return value + gExtraRows;
	if((value == 960 && InTable(offset, gScript->height, 2)) ||
		(value == gScript->track && InTable(offset, gScript->travel, 3)) ||
		(value == gScript->arrowY && offset == gScript->lowerArrow) ||
		(value == gScript->footerY && InTable(offset, gScript->footer, 3)))
		return value + gDelta;
	return value;
}

/* The authored frame includes a black drop shadow for the desktop
 * placement. Keep the pale bevel and corner alpha in the portrait copy. */
static void ClearPaperShadow(Bmp_t* paper)
{
	if(paper->mode != PM_ARGB32)
		return;
	enum { EDGE = 32 };
	for(int y = 0; y < paper->h; ++y)
	{
		uint8_t* row = paper->pixels + y * paper->pitch;
		for(int x = 0; x < paper->w; ++x)
		{
			if(y >= EDGE && y < paper->h - EDGE && x >= EDGE && x < paper->w - EDGE)
				continue;
			uint8_t* pixel = row + x * 4;
			int lightest = BGI_MAX(pixel[0], BGI_MAX(pixel[1], pixel[2]));
			if(lightest < 128)
				pixel[3] = pixel[3] * BGI_MAX(0, lightest - 72) / 56;
		}
	}
}

static void CopyFrameSlice(Bmp_t* out, const Bmp_t* frame, Rect_t rect)
{
	Bmp_t part = *frame;
	Bmp_Crop(&part, &rect);
	if(Bmp_Alloc(out, part.w, part.h, PM_ARGB32))
		Bmp_Blit(out, 0, 0, &part, 0x80, 0);
}

static Rect_t FooterPlateRect(void)
{
	int left = IsSteam() ? 56 : 70;
	return (Rect_t){left, 903 + gDelta, left + 547, 959 + gDelta};
}

static void CopyFooterPlate(const Bmp_t* frame)
{
	CopyFrameSlice(&gFooterPlate, frame, FooterPlateRect());
	if(IsSteam() || !gFooterPlate.pixels)
		return;
	/* Take the lower corner coverage from the authored upper corners. */
	int cap = BGI_MIN(14, gFooterPlate.h / 2);
	for(int y = 0; y < cap; ++y)
	{
		const uint8_t* top = gFooterPlate.pixels + y * gFooterPlate.pitch;
		uint8_t* bottom = gFooterPlate.pixels + (gFooterPlate.h - 1 - y) * gFooterPlate.pitch;
		for(int x = 0; x < gFooterPlate.w; ++x)
			bottom[x * 4 + 3] = BGI_MIN(top[x * 4 + 3], bottom[x * 4 + 3]);
	}
}

/* Continue the adjacent frame through a cutout, including its alpha. */
static void RestoreFrameSpan(Bmp_t* frame, MobileViewport_t fit)
{
	if(fit.x <= 0 || fit.y < 0 || fit.width <= 0 || fit.height <= 0 ||
		fit.x + fit.width >= frame->w || fit.y + fit.height > frame->h)
		return;
	int span = fit.width + 1;
	for(int y = fit.y; y < fit.y + fit.height; ++y)
	{
		uint8_t* start = frame->pixels + (size_t)y * frame->pitch + fit.x * 4;
		const uint8_t* left = start - 4;
		const uint8_t* right = start + fit.width * 4;
		for(int x = 0; x < fit.width; ++x)
			for(int channel = 0; channel < 4; ++channel)
				start[x * 4 + channel] = (left[channel] * (span - x - 1) + right[channel] * (x + 1)) / span;
	}
}

static void SeparateScrollbar(Bmp_t* frame)
{
	int left = IsSteam() ? 1227 : 1212, right = IsSteam() ? 1257 : 1241;
	int top = IsSteam() ? 72 : 113, bottom = (IsSteam() ? 849 : 850) + gDelta;
	int span = right - left + 2;
	/* The track is part of the imported frame. Keep a cross-section of it,
	 * then interpolate the paper between the adjacent strips for idle fade. */
	CopyFrameSlice(&gTrack, frame, (Rect_t){left, 135, right, 136});
	for(int y = top; y <= bottom; ++y)
	{
		uint8_t* row = frame->pixels + (size_t)y * frame->pitch;
		const uint8_t* a = row + (left - 1) * 4;
		const uint8_t* b = row + (right + 1) * 4;
		for(int x = left; x <= right; ++x)
			for(int channel = 0; channel < 4; ++channel)
			{
				int distance = x - left + 1;
				row[x * 4 + channel] = (a[channel] * (span - distance) + b[channel] * distance) / span;
			}
	}
}

static void ExtendFrame(Window_t* w)
{
	Bmp_t expanded;
	if(!Bmp_Alloc(&expanded, w->w, w->h, w->frame.mode))
		return;
	Bmp_Clear(&expanded, NULL);
	/* Keep the authored edges and the Steam feather at their original size.
	 * Extend only the unobstructed part of the original translucent paper. */
	enum { TOP = 104, MOTIF = 360, HEIGHT = 960 };
	Bmp_t top = w->frame, middle = top, bottom = top;
	Bmp_Crop(&top, &(Rect_t){0, 0, w->w - 1, TOP - 1});
	Bmp_Crop(&middle, &(Rect_t){0, TOP, w->w - 1, MOTIF - 1});
	Bmp_Crop(&bottom, &(Rect_t){0, MOTIF, w->w - 1, HEIGHT - 1});
	Bmp_Blit(&expanded, 0, 0, &top, 0x80, 0);
	PortraitPanel_StampEdges(&expanded, &middle, (MobileViewport_t){0, TOP, w->w, middle.h + gDelta});
	Bmp_Blit(&expanded, 0, MOTIF + gDelta, &bottom, 0x80, 0);
	ClearPaperShadow(&expanded);
	if(expanded.mode == PM_ARGB32)
	{
		CopyFooterPlate(&expanded);
		SeparateScrollbar(&expanded);
	}
	Bmp_Blit(&w->frame, 0, 0, &expanded, 0x80, 0);
	Bmp_Free(&expanded);
	Window_RecompositeAll(w);
}

void BacklogPanel_Frame(const Thread_t* t, Window_t* window)
{
	if(!window || !gScript || t != gThread || t->opIP - gModuleBase != gScript->frame ||
		window->h != 960 + gDelta)
		return;
	gWindow = window;
	gIdentity = PORTRAIT_BACKLOG_SERIAL | (window->obj.slotId & 0x7fffu);
	gBarFade.changedAt = gBarFade.nextFrame = GetTicks();
	gBarFade.from = gBarFade.opacity = BAR_REST;
	gBarFade.knobY = -1;
	Bmp_Free(&gFooterPlate);
	Bmp_Free(&gFooterBand);
	gFooterShift = 0;
	if(gDelta)
		ExtendFrame(window);
	else if(window->frame.mode == PM_ARGB32)
	{
		Rect_t plate = FooterPlateRect();
		CopyFooterPlate(&window->frame);
		CopyFrameSlice(&gFooterBand, &window->frame, (Rect_t){0, plate.t, window->frame.w - 1, plate.b});
		/* Sample beyond the plate's shadow. Edge pixels still carry a
		 * little of the plate color even outside the authored crop. */
		enum { SHADOW_MARGIN = 8 };
		if(gFooterBand.pixels)
			RestoreFrameSpan(&gFooterBand, (MobileViewport_t){
				plate.l - SHADOW_MARGIN, 0, plate.r - plate.l + 1 + 2 * SHADOW_MARGIN, gFooterBand.h});
		if(!IsSteam() && gFooterPlate.pixels)
		{
			Bmp_Blit(&window->frame, plate.l, plate.t, &gFooterPlate, 0x80, 0);
			Window_RecompositeAll(window);
		}
	}
}

void BacklogPanel_Knob(const Thread_t* t, uint32_t handle)
{
	if(gWindow && gScript && t == gThread && t->opIP - gModuleBase == gScript->knob)
		gKnobHandle = handle;
}

int BacklogPanel_TextStyle(const Thread_t* t)
{
	if(!gDelta || !gScript || t != gThread || t->opIP - gModuleBase >= gScript->size)
		return BACKLOG_NATIVE;
	return IsSteam() ? BACKLOG_STEAM_PORTRAIT : BACKLOG_FVHD_PORTRAIT;
}

int BacklogPanel_FooterAnchor(const ButtonPanel_t* panel, int group)
{
	if(panel != gPanel || gDelta || group != 2)
		return 0;
	int inset = IsSteam() ? 13 : Reading_LeftHandControls() ? 61 : 21;
	return Reading_LeftHandControls() ? -inset : panel->win->w - inset;
}

int BacklogPanel_PlaceFooter(const ButtonPanel_t* panel, int shift)
{
	if(panel != gPanel || gDelta)
		return shift;
	if(!gFooterPlate.pixels || !gFooterBand.pixels)
		return 0;
	Rect_t plate = FooterPlateRect();
	Bmp_t* frame = &panel->win->frame;
	/* Keep the authored padding on screen and use this same translation
	 * for the backing, button sprites, and their native hit objects. */
	shift = BGI_MAX(-plate.l, BGI_MIN(shift, frame->w - 1 - plate.r));
	if(shift != gFooterShift)
	{
		Bmp_Blit(frame, 0, plate.t, &gFooterBand, 0x80, 0);
		Bmp_Blit(frame, plate.l + shift, plate.t, &gFooterPlate, 0x80, 0);
		Window_RecompositeAll(panel->win);
		gFooterShift = shift;
	}
	return shift;
}

void BacklogPanel_Attach(ButtonPanel_t* panel)
{
	if(gWindow && panel->win == gWindow)
	{
		gPanel = panel;
		gPressed = gFocus = -1;
		gRowsGeneration++;
	}
}

static int VoicedButton(int button)
{
	return button >= 0 && button < gPanel->total && gPanel->buttons[button].group == 1 &&
		gPanel->buttons[button].button->enabled && gPanel->buttons[button].button->bmpFocus >= 0;
}

int BacklogPanel_Focus(const ButtonPanel_t* panel, int nativeFocus)
{
	if(!gPanel || panel != gPanel || (!MobilePad_IsActive() && (!gPortrait.pixels || !SettingsPanel_InPortrait())))
		return nativeFocus;
	return VoicedButton(gFocus) ? gFocus : -1;
}

static void SetFocus(int focus)
{
	if(gFocus == focus)
		return;
	gFocus = focus;
	ButtonPanel_t* p = gPanel;
	if(p && p->started && PANEL_VT(p)->setFocus(p, BacklogPanel_Focus(p, -1), 0))
		++gRowsGeneration;
	Present_RequestFull();
}

void BacklogPanel_Detach(const ButtonPanel_t* panel)
{
	if(panel == gPanel)
	{
		gPanel = NULL;
		gBacklogMomentum.active = 0;
	}
}

void BacklogPanel_Release(const Window_t* window)
{
	if(window != gWindow)
		return;
	gWindow = NULL;
	gPanel = NULL;
	gThread = NULL;
	gScript = NULL;
	gKnobHandle = gIdentity = 0;
	gBacklogBounce = 0;
	gDown = gDragging = gBarGrab = 0;
	gBacklogMomentum.active = 0;
	gPressed = -1;
	SetFocus(-1);
	Bmp_Free(&gPaperRaster);
	Bmp_Free(&gPortrait);
	Bmp_Free(&gScene);
	Bmp_Free(&gBackdrop);
	Bmp_Free(&gTrack);
	Bmp_Free(&gFooterPlate);
	Bmp_Free(&gFooterBand);
	memset(&gBarFade, 0, sizeof gBarFade);
}

void BacklogPanel_Viewport(MobileViewport_t output, MobileViewport_t safe)
{
	if(gOutput.width == output.width && gOutput.height == output.height &&
		gSafe.x == safe.x && gSafe.y == safe.y && gSafe.width == safe.width && gSafe.height == safe.height)
		return;
	gOutput = output;
	gSafe = safe;
	Bmp_Free(&gBackdrop);
	gDown = gDragging = gBarGrab = 0;
	gBacklogMomentum.active = 0;
	gPressed = -1;
	SetFocus(-1);
}

void BacklogPanel_RememberScene(MobileViewport_t source)
{
	if(HudLayout_Source(source))
		gGameplaySource = source;
}

static int MakeBackdrop(int width, int height)
{
	if(gBackdrop.pixels && gBackdrop.w == width && gBackdrop.h == height)
		return 1;
	Bmp_Free(&gBackdrop);
	if(!gScene.pixels)
	{
		if(!gGfx || !Bmp_Alloc(&gScene, gGfx->back.w, gGfx->back.h, PM_RGB32))
			return 0;
		Reading_SceneSnapshot(&gScene, 137);
	}
	if(!Bmp_Alloc(&gBackdrop, width, height, PM_RGB32))
		return 0;
	Bmp_Clear(&gBackdrop, NULL);

	/* Resolve the camera in the real phone coordinates, like gameplay.
	 * Project it once into the backlog sheet so opening it never rounds
	 * the scene anchor through a different portrait canvas. */
	MobileViewport_t screen = {0, 0, width, height};
	MobileViewport_t canvas = HudLayout_Canvas(gSafe, 1);
	MobileViewport_t source = {IsSteam() ? -2 : -1,
		(HudLayout_Source(gGameplaySource) ? gGameplaySource.y <= -3 : Reading_GetPrefs().readerMode) ? -3 : -1,
		canvas.width, canvas.height};
	if(HudLayout_PortraitSource(gGameplaySource) && gGameplaySource.width == canvas.width &&
		gGameplaySource.height == canvas.height)
		source = gGameplaySource;
	ReadingLayout_t reading;
	MobileViewport_t scene = MobileViewport_Fit(gScene.w, gScene.h, gSafe);
	if(HudLayout_GameLayout(&reading, gSafe, source, 0))
		scene = reading.picture;
	scene = (MobileViewport_t){
		scene.x * width / gOutput.width, scene.y * height / gOutput.height,
		(scene.x + scene.width) * width / gOutput.width - scene.x * width / gOutput.width,
		(scene.y + scene.height) * height / gOutput.height - scene.y * height / gOutput.height
	};
	const Bmp_t* sceneArt = Reading_SceneArtwork(&gScene);
	const Bmp_t* backdrop = Reading_SceneBackdrop(sceneArt, screen, scene);
	if(backdrop)
		PortraitPanel_Stamp(&gBackdrop, backdrop, 0, 0, width, height);
	sceneArt = Reading_FeatherLandscapeEdges(sceneArt, backdrop, screen, scene);
	PortraitPanel_Stamp(&gBackdrop, sceneArt, scene.x, scene.y, scene.width, scene.height);
	return 1;
}

static void DrawArt(const Bmp_t* art, MobileViewport_t fit, int level)
{
	Bmp_t scaled;
	if(!art->pixels || level >= 256 || !Bmp_Alloc(&scaled, fit.width, fit.height, PM_ARGB32))
		return;
	Bmp_Clear(&scaled, NULL);
	PortraitPanel_StampEdges(&scaled, art, (MobileViewport_t){0, 0, fit.width, fit.height});
	Bmp_Blit(&gPortrait, fit.x, fit.y, &scaled, 1, level);
	Bmp_Free(&scaled);
}

static MobileViewport_t PaperArea(Rect_t rect, MobileViewport_t target)
{
	int w = gPaperSource.r - gPaperSource.l + 1, h = gPaperSource.b - gPaperSource.t + 1;
	int left = (rect.l - gPaperSource.l) * target.width / w;
	int top = (rect.t - gPaperSource.t) * target.height / h;
	int right = (rect.r + 1 - gPaperSource.l) * target.width / w;
	int bottom = (rect.b + 1 - gPaperSource.t) * target.height / h;
	return (MobileViewport_t){target.x + left, target.y + top, right - left, bottom - top};
}

static void DrawPaper(int level)
{
	if(gPaperRaster.pixels && (gPaperRaster.w != gPaper.width || gPaperRaster.h != gPaper.height))
		Bmp_Free(&gPaperRaster);
	if(!gPaperRaster.pixels || gRasterGeneration != gRowsGeneration)
	{
		if(!gPaperRaster.pixels && !Bmp_Alloc(&gPaperRaster, gPaper.width, gPaper.height, PM_ARGB32))
			return;
		Bmp_Clear(&gPaperRaster, NULL);
		Bmp_t raw = gWindow->comp;
		Bmp_Crop(&raw, &gPaperSource);
		PortraitPanel_StampEdges(&gPaperRaster, &raw, (MobileViewport_t){0, 0, gPaper.width, gPaper.height});
		/* Remove the script's two arrows from the paper layer. DrawScrollbar
		 * draws their authored sprites separately at the current opacity. */
		if(gPanel)
			for(int i = 0; i < 2 && i < gPanel->total; ++i)
			{
				const PanelInfo_t* info = &gPanel->buttons[i];
				Bmp_t source;
				if(info->group != 0 || !BmpMgr_GetInfo(gPanelBmpMgr, &source, info->button->bmpNormal))
					continue;
				int x = info->button->x, y = info->button->y;
				Rect_t area = {x - 2, y - 2, x + source.w + 1, y + source.h + 1};
				MobileViewport_t fit = PaperArea(area, (MobileViewport_t){0, 0, gPaper.width, gPaper.height});
				if(IsSteam())
				{
					RestoreFrameSpan(&gPaperRaster, fit);
					continue;
				}
				Bmp_Clear(&gPaperRaster, &(Rect_t){fit.x, fit.y, fit.x + fit.width - 1, fit.y + fit.height - 1});
				Bmp_t paper = gWindow->frame;
				Bmp_Crop(&paper, &area);
				PortraitPanel_StampEdges(&gPaperRaster, &paper, fit);
			}
		gRasterGeneration = gRowsGeneration;
	}
	Bmp_Blit(&gPortrait, gPaper.x, gPaper.y, &gPaperRaster, 1, level);
}

static Knob_t* BacklogKnob(void)
{
	return gKnobHandle && gGfx ? (Knob_t*)Gfx_FindKnob(gGfx, gKnobHandle) : NULL;
}

static Rect_t BacklogTextBounds(void)
{
	return IsSteam() ? (Rect_t){32, 32, 1224, 851 + gDelta} :
		(Rect_t){85, 87, 1208, 852 + gDelta};
}

int BacklogPanel_TextOffset(const Window_t* window, Rect_t* bounds)
{
	if(window != gWindow || !gBacklogBounce)
		return 0;
	*bounds = BacklogTextBounds();
	return -gBacklogBounce;
}

static void DrawBacklogShadows(Bmp_t* dst, Rect_t viewport)
{
	Knob_t* knob = BacklogKnob();
	if(knob)
	{
		int32_t cur[2], max[2];
		Knob_GetValue(knob, cur);
		Knob_MaxValue(knob, max);
		MobileScroll_DrawShadows(dst, viewport, cur[1] > 0, cur[1] < max[1]);
	}
}

void BacklogPanel_DrawNativeShadows(const Window_t* window, Bmp_t* dst, const Rect_t* local)
{
	if(window != gWindow || !BacklogPanel_NativeTouchReady())
		return;
	Rect_t viewport = BacklogTextBounds();
	Rect_Offset(&viewport, -local->l, -local->t);
	DrawBacklogShadows(dst, viewport);
}

static int ScrollBacklog(Knob_t* knob, int pixels)
{
	if(!knob || !pixels || gBacklogStep <= 0)
		return 0;
	int32_t cur[2], max[2];
	Knob_GetValue(knob, cur);
	Knob_MaxValue(knob, max);
	gBacklogCarry += pixels;
	int rows = gBacklogCarry / gBacklogStep;
	int next = BGI_MAX(0, BGI_MIN(max[1], cur[1] + rows));
	gBacklogCarry -= rows * gBacklogStep;
	if(next != cur[1])
	{
		Knob_SetValue(knob, cur[0], next);
		Present_RequestFull();
	}
	if((pixels < 0 && next == 0) || (pixels > 0 && next == max[1]))
	{
		gBacklogCarry = 0;
		return max[1] > 0 ? (pixels < 0 ? -1 : 1) : 0;
	}
	return 0;
}

void BacklogPanel_Update(uint32_t now)
{
	if(!PortraitPanel_Active(gPanel))
		gBacklogMomentum.active = 0;
	int carried = MobileScroll_Step(&gBacklogMomentum, now);
	if(carried)
	{
		gBarFade.wheelUntil = now + BAR_WHEEL_MS;
		int direction = ScrollBacklog(BacklogKnob(), carried);
		if(direction)
			MobileScroll_HitEdge(&gBacklogMomentum, now,
				SettingsPanel_InPortrait() && gDelta ? gPaper.height : (IsSteam() ? 890 : 839),
				direction, Reading_MenuAnimationsEnabled());
	}
	int offset = MobileScroll_EdgeOffset(&gBacklogMomentum);
	if(offset && SettingsPanel_InPortrait() && gDelta && gPaper.height > 0)
		offset = offset * (gPaperSource.b - gPaperSource.t + 1) / gPaper.height;
	if(gBacklogBounce != offset)
	{
		gBacklogBounce = offset;
		if(gWindow)
		{
			const Rect_t viewport = BacklogTextBounds();
			Window_Recomposite(gWindow, &viewport);
			++gRowsGeneration;
			Present_RequestFull();
		}
	}
	if(gDown && !gDragging && gPressed >= 0 && gFocus == gPressed && !gHoldHaptic &&
		PortraitPanel_Active(gPanel) && now - gPressAt >= PANEL_TOUCH_HOVER_MS)
	{
		gHoldHaptic = 1;
		TouchFeedback_Haptic(TOUCH_HAPTIC_HOLD);
	}
	Knob_t* knob = BacklogKnob();
	if(BacklogPanel_NativePadReady() && gBarFade.wheelUntil && (int32_t)(now - gBarFade.wheelUntil) >= 0)
	{
		gBarFade.wheelUntil = 0;
		Present_RequestFull();
	}
	if(!gDelta || !gWindow || !gPanel || !knob || !SettingsPanel_InPortrait())
		return;
	int32_t value[2], max[2];
	Knob_GetValue(knob, value);
	Knob_MaxValue(knob, max);
	if(gBarFade.knobY != value[1])
	{
		if(gBarFade.knobY >= 0)
			gBarFade.wheelUntil = now + BAR_WHEEL_MS;
		gBarFade.knobY = value[1];
	}
	int active = max[1] > 0 && (gDragging || (int32_t)(gBarFade.wheelUntil - now) > 0);
	if(active != gBarFade.active)
	{
		gBarFade.active = active;
		gBarFade.from = gBarFade.opacity;
		gBarFade.changedAt = gBarFade.nextFrame = now;
	}
	if((!active && !gBarFade.opacity) || (int32_t)(now - gBarFade.nextFrame) < 0)
		return;
	uint32_t elapsed = now - gBarFade.changedAt;
	int duration = active ? BAR_RISE_MS : BAR_DIM_MS;
	int goal = active ? BAR_BRIGHT : BAR_REST;
	int opacity = gBarFade.from + (goal - gBarFade.from) * (int)BGI_MIN(elapsed, (uint32_t)duration) / duration;
	if(!active && elapsed >= BAR_IDLE_MS)
		opacity = BAR_REST * (BAR_HIDE_MS - (int)BGI_MIN(elapsed - BAR_IDLE_MS, (uint32_t)BAR_HIDE_MS)) / BAR_HIDE_MS;
	if(!Reading_MenuAnimationsEnabled())
		opacity = goal;
	gBarFade.nextFrame = now + 16;
	if(opacity != gBarFade.opacity)
	{
		gBarFade.opacity = opacity;
		Present_RequestFull();
	}
}

static int BacklogButtonBitmap(ButtonPanel_t* panel, int item, int focus, int draw, int32_t* id)
{
	const PanelInfo_t* info = &panel->buttons[item];
	MobilePadAction_t action = info->group == 2 ?
		(info->index == 2 ? PAD_BACK : info->index == 0 ? PAD_MOVE_UP : PAD_MOVE_DOWN) :
		info->index == 0 ? PAD_MOVE_UP : PAD_MOVE_DOWN;
	if(MobilePad_ActionHeld(action) && info->button->bmpSelected >= 0)
	{
		*id = info->button->bmpSelected;
		return 1;
	}
	return PANEL_VT(panel)->getBitmap(panel, id, info->group, info->index, focus, draw);
}

static int BacklogControllerArt(Bmp_t* out, const Bmp_t* art, int group, int index)
{
	int steam = IsSteam();
	uint32_t ink = steam ? 0x000d2d2du : FVHD_BUTTON_INK;
	if(group == 2 && index == 2)
		return PortraitPanel_BackButtonArt(out, art, steam, ink);
	if(!MobilePad_IsActive() || art->bpp != 4 ||
		(group == 0 && (index > 1 || art->w != (steam ? 29 : 30) || art->h != (steam ? 29 : 30))) ||
		(group == 2 && (index > 1 || art->w != (steam ? 160 : 162) || art->h != (steam ? 35 : 36))) ||
		!Bmp_Alloc(out, art->w, art->h, art->mode))
		return 0;
	Bmp_CopyRect(out, art);
	int size = art->h * 3 / 5;
	int half = art->w / 2;
	PortraitPanel_ClearCaption(out, (Rect_t){half - 11, 7, half + 11, art->h - 7});
	PortraitPanel_PadGlyph(out, (MobileViewport_t){(art->w - size) / 2, (art->h - size) / 2, size, size},
		index ? PAD_DOWN : PAD_UP, ink);
	return 1;
}

static void DrawScrollbar(int level)
{
	Knob_t* knob = BacklogKnob();
	if(!knob || !gPanel)
		return;
	int32_t value[2], max[2];
	Knob_GetValue(knob, value);
	Knob_MaxValue(knob, max);
	int fade = 256 - (256 - level) * gBarFade.opacity / 256;
	int x = IsSteam() ? 1229 : 1212, top = IsSteam() ? 41 : 82;
	int bottom = gScript->arrowY + gDelta;
	int nativeWidth = IsSteam() ? 29 : 30;
	gScrollbar = PaperArea((Rect_t){x - 2, top + 29, x + nativeWidth, bottom - 1}, gPaper);
	for(int i = 0; i < 2; ++i)
	{
		int y = i ? bottom : top;
		gScrollArrows[i] = PaperArea((Rect_t){x, y, x + nativeWidth - 1, y + 29}, gPaper);
	}
	if(!max[1] || fade >= 256)
		return;
	DrawArt(&gTrack, gScrollbar, fade);
	for(int i = 0; i < 2 && i < gPanel->total; ++i)
	{
		const PanelInfo_t* info = &gPanel->buttons[i];
		Bmp_t art;
		int32_t id;
		ButtonPanel_t* p = gPanel;
		if(info->group == 0 && BacklogButtonBitmap(p, i, i == gFocus, 0, &id) &&
			BmpMgr_GetInfo(gPanelBmpMgr, &art, id))
		{
			Bmp_t hint = {0};
			const Bmp_t* shown = BacklogControllerArt(&hint, &art, 0, i) ? &hint : &art;
			DrawArt(shown, MobileViewport_Fit(art.w, art.h, gScrollArrows[i]), fade);
			Bmp_Free(&hint);
		}
	}
	Bmp_t thumb;
	if(BmpMgr_GetInfo(gDispBmpMgr, &thumb, 1408 + 15 + (gBarFade.active != 0)))
	{
		MobileViewport_t fit = gScrollbar;
		fit.width = gScrollArrows[0].width;
		fit.x = gScrollArrows[0].x;
		fit.height = BGI_MIN(gScrollbar.height, thumb.h * fit.width / thumb.w);
		gThumbHeight = fit.height;
		fit.y += (int)((int64_t)(gScrollbar.height - fit.height) * value[1] / max[1]);
		DrawArt(&thumb, fit, fade);
	}
}

static void DrawFooter(int y, int level)
{
	ButtonPanel_t* p = gPanel;
	if(!p)
		return;
	MobileViewport_t plate = {gPaper.x, y, gPaper.width, BacklogPixels(82)};
	/* Steam cuts sockets into the plate. Scale the button faces and their
	 * sockets on the same grid so the socket edges cannot show through. */
	int steamPlate = IsSteam() && gFooterPlate.pixels;
	Rect_t plateSource = FooterPlateRect();
	if(steamPlate)
		plate.height = (gFooterPlate.h * plate.width + gFooterPlate.w / 2) / gFooterPlate.w;
	DrawArt(&gFooterPlate, plate, level);
	int gap = BacklogPixels(8);
	int box = (plate.width - BacklogPixels(48)) / 3, slot = 0, count = 0;
	for(int i = 0; i < p->total && count < 3; ++i)
		if(p->buttons[i].group == 2 && p->buttons[i].hasBitmap)
			++count;
	memset(gFooter, 0, sizeof gFooter);
	int left = Reading_LeftHandControls() ? plate.x + BacklogPixels(16) :
		plate.x + plate.width - BacklogPixels(16) - count * box - BGI_MAX(0, count - 1) * gap;
	for(int i = 0; i < p->total && slot < 3; i++)
	{
		const PanelInfo_t* info = &p->buttons[i];
		if(info->group != 2 || !info->hasBitmap)
			continue;
		int32_t id;
		Bmp_t art;
		gFooter[slot] = (MobileViewport_t){left + slot * (box + gap),
			y + BacklogPixels(4), box, BacklogPixels(74)};
		gFooterAction[slot++] = i;
		if(BacklogButtonBitmap(p, i, i == gFocus, 1, &id) &&
			BmpMgr_GetInfo(gPanelBmpMgr, &art, id))
		{
			MobileViewport_t button = MobileViewport_Fit(art.w, art.h, gFooter[slot - 1]);
			DispObj_t* sprite = i < p->win->subCount ? p->win->sub[i] : NULL;
			if(steamPlate && sprite)
			{
				Rect_t face;
				sprite->vt->screenRect(sprite, &face);
				int left = (face.l - plateSource.l) * plate.width / gFooterPlate.w;
				int top = (face.t - plateSource.t) * plate.height / gFooterPlate.h;
				int right = (face.r + 1 - plateSource.l) * plate.width / gFooterPlate.w;
				int bottom = (face.b + 1 - plateSource.t) * plate.height / gFooterPlate.h;
				button = (MobileViewport_t){plate.x + left, plate.y + top, right - left, bottom - top};
			}
			Bmp_t hint = {0};
			DrawArt(BacklogControllerArt(&hint, &art, 2, info->index) ? &hint : &art, button, level);
			Bmp_Free(&hint);
		}
	}
}

static void DrawVoiceFocus(void)
{
	if(!gPanel || !MobilePad_IsActive() || !VoicedButton(gFocus))
		return;
	const PanelInfo_t* info = &gPanel->buttons[gFocus];
	Rect_t row;
	info->virt->vt->screenRect(info->virt, &row);
	if(!Rect_Clip(&row, &gPaperSource))
		return;
	int w = gPaperSource.r - gPaperSource.l + 1, h = gPaperSource.b - gPaperSource.t + 1;
	MobileViewport_t cell = {
		gPaper.x + (row.l - gPaperSource.l) * gPaper.width / w,
		gPaper.y + (row.t - gPaperSource.t) * gPaper.height / h,
		(row.r - row.l + 1) * gPaper.width / w,
		(row.b - row.t + 1) * gPaper.height / h};
	PortraitPanel_PadAura(&gPortrait, cell, IsSteam());
}

const Bmp_t* BacklogPanel_Bitmap(uint32_t* serial, uint32_t* menuSerial)
{
	if(!gDelta || !gWindow || !gGfx || !gWindowsShown || !gWindow->obj.visible || !gWindow->obj.enabled ||
		!gWindow->ready || gWindow->obj.vt->sortKey(&gWindow->obj) < Gfx_GetDrawLimit(gGfx) ||
		gOutput.width <= 0 || gOutput.height <= gOutput.width)
		return NULL;
	int width = BGI_MIN(1440, gOutput.width);
	int height = BGI_MIN(width * 13 / 4, (int)((int64_t)width * gOutput.height / gOutput.width));
	if(gPortrait.pixels && (gPortrait.w != width || gPortrait.h != height))
		Bmp_Free(&gPortrait);
	if(!gPortrait.pixels && !Bmp_Alloc(&gPortrait, width, height, PM_RGB32))
		return NULL;

	MobileViewport_t safe = {
		gSafe.x * width / gOutput.width, gSafe.y * height / gOutput.height,
		gSafe.width * width / gOutput.width, gSafe.height * height / gOutput.height
	};
	if(!MakeBackdrop(width, height))
		return NULL;
	int level = BGI_MIN(256, DispObj_EffectiveLevel(&gWindow->obj) + gWindowsLevel);
	Blit_Dim(&gPortrait, &gBackdrop, (256 - level) * 110 / 256);
	int steam = IsSteam(), footerY = safe.y + safe.height - BacklogPixels(88);
	gPaperSource = (Rect_t){steam ? 13 : 61, steam ? 9 : 61,
		steam ? 1266 : 1258, (steam ? 898 : 899) + gDelta};
	int margin = BacklogPixels(9);
	MobileViewport_t available = {safe.x + margin, safe.y + margin, safe.width - 2 * margin, footerY - safe.y - 2 * margin};
	gPaper = MobileViewport_Fit(gPaperSource.r - gPaperSource.l + 1,
		gPaperSource.b - gPaperSource.t + 1, available);
	gPaper.y = available.y;
	if(gPaper.width <= 0 || gPaper.height <= 0)
		return NULL;
	DrawPaper(level);
	if(level == 0)
	{
		DrawVoiceFocus();
		MobileViewport_t text = PaperArea(BacklogTextBounds(), gPaper);
		DrawBacklogShadows(&gPortrait, (Rect_t){text.x, text.y, text.x + text.width - 1, text.y + text.height - 1});
	}
	DrawScrollbar(level);
	DrawFooter(footerY, level);
	*serial = ++gPixelSerial;
	*menuSerial = gIdentity;
	return &gPortrait;
}

static int Contains(MobileViewport_t area, int x, int y)
{
	return x >= area.x && x < area.x + area.width && y >= area.y && y < area.y + area.height;
}

static int Hit(int x, int y)
{
	for(int i = 0; i < 2 && i < gPanel->total; ++i)
	{
		MobileViewport_t arrow = gScrollArrows[i];
		if(gBarFade.opacity && gPanel->buttons[i].group == 0 &&
			MobileScroll_HitDistance(arrow, x, y, BacklogPixels(16), BacklogPixels(5)) >= 0)
			return i;
	}
	int footer = -1, nearest = BacklogPixels(24);
	for(int i = 0; i < 3; ++i)
	{
		int distance = MobileScroll_HitDistance(gFooter[i], x, y, BacklogPixels(9), BacklogPixels(14));
		if(distance >= 0 && distance < nearest)
		{
			footer = i;
			nearest = distance;
		}
	}
	if(footer >= 0)
		return gFooterAction[footer];
	if(!Contains(gPaper, x, y))
		return -1;
	int32_t p[2] = {gPaperSource.l + (x - gPaper.x) * (gPaperSource.r - gPaperSource.l + 1) / gPaper.width,
		gPaperSource.t + (y - gPaper.y) * (gPaperSource.b - gPaperSource.t + 1) / gPaper.height};
	int hit = ButtonPanel_HitTestAt(gPanel, p, NULL, 1);
	return VoicedButton(hit) ? hit : -1;
}

int BacklogPanel_NativePadReady(void)
{
	return MobilePad_IsActive() && BacklogPanel_NativeTouchReady();
}

int BacklogPanel_NativeTouchReady(void)
{
	if((SettingsPanel_InPortrait() && gDelta) || !gPanel || !gWindow || !gWindow->ready || !gWindowsShown)
		return 0;
	/* Button art follows the window through its fade. Input readiness
	 * changes later on entry and earlier on exit. */
	DispObj_t* window = &gWindow->obj;
	return window->visible && window->enabled && window->vt->sortKey(window) >= Gfx_GetDrawLimit(gGfx);
}

static int NativeFooterHit(int x, int y)
{
	int hit = -1, nearest = 41;
	if(!PortraitPanel_Active(gPanel) || !Panel_Allowed())
		return -1;
	for(int i = 0; i < gPanel->total; ++i)
	{
		const PanelInfo_t* info = &gPanel->buttons[i];
		if(info->group != 2 || !info->hasBitmap || !info->button->enabled || info->button->hitMaskBmp == -2)
			continue;
		Rect_t rect;
		DispObj_ScreenRect(info->virt, &rect);
		MobileViewport_t cell = {rect.l, rect.t, rect.r - rect.l + 1, rect.b - rect.t + 1};
		int distance = MobileScroll_HitDistance(cell, x, y, 16, 38);
		if(distance >= 0 && distance < nearest)
		{
			hit = i;
			nearest = distance;
		}
	}
	return hit;
}

void BacklogPanel_DrawNativePad(Bmp_t* dst)
{
	ButtonPanel_t* p = gPanel;
	Window_t* window = p->win;
	int32_t origin[2];
	window->obj.vt->getDrawPos(&window->obj, origin);
	ScreenBmp_t target = {.bmp = *dst};
	Rect_FromBmp(&target.screen, dst);
	ReadingPrefs_t prefs = Reading_GetPrefs();
	Knob_t* knob = BacklogKnob();
	if(knob && (int32_t)(gBarFade.wheelUntil - GetTicks()) > 0)
	{
		int32_t max[2];
		Knob_MaxValue(knob, max);
		Rect_t rect;
		DispObj_ScreenRect(&knob->obj, &rect);
		if(max[1] > 0 && Rect_Clip(&rect, &target.screen))
		{
			Bmp_t thumb = *dst;
			Bmp_Crop(&thumb, &rect);
			Blit_Tint(&thumb, &thumb, 0x00ecf0f8u, 106);
		}
	}
	for(int i = 0; i < p->total; ++i)
	{
		const PanelInfo_t* info = &p->buttons[i];
		if((info->group != 0 && info->group != 2) || !info->hasBitmap)
			continue;
		Bmp_t art, hint = {0};
		int32_t id;
		if(!BacklogButtonBitmap(p, i, p->focus == i, 1, &id) ||
			!BmpMgr_GetInfo(gPanelBmpMgr, &art, id) ||
			!BacklogControllerArt(&hint, &art, info->group, info->index))
			continue;
		int left = info->button->x, top = info->button->y;
		Rect_t patch = {left + origin[0], top + origin[1],
			left + origin[0] + hint.w - 1, top + origin[1] + hint.h - 1};
		if(patch.l >= 0 && patch.t >= 0 && patch.r < dst->w && patch.b < dst->h &&
			left >= 0 && top >= 0 && left + hint.w <= window->frame.w && top + hint.h <= window->frame.h)
		{
			/* Repaint the original scene and paper below the button before
			 * drawing its replacement. The authored arrow never shows through. */
			if(prefs.sceneDim || prefs.characterSpritesOff)
				Compositor_PaintReading(gGfx->comp, &target, &patch, &window->obj, NULL,
					prefs.sceneDim * 160 / (READING_VISUAL_STEPS - 1), prefs.characterSpritesOff, UINT32_MAX);
			else
			{
				Bmp_Clear(dst, &patch);
				Compositor_PaintWithout(gGfx->comp, &target, &patch, &window->obj, NULL);
			}
			Bmp_t paper = window->frame;
			Bmp_Crop(&paper, &(Rect_t){left, top, left + hint.w - 1, top + hint.h - 1});
			int effect = DispObj_GetEffect(&window->obj);
			if(window->frameVisible)
				Bmp_Blit(dst, patch.l, patch.t, &paper, effect, 0);
			Bmp_Blit(dst, patch.l, patch.t, &hint, effect, 0);
		}
		Bmp_Free(&hint);
	}
}

void BacklogPanel_ClearPadFocus(void)
{
	if(gPanel)
	{
		SetFocus(-1);
		Present_RequestFull();
	}
}

int BacklogPanel_Pad(MobilePadAction_t action)
{
	gBacklogMomentum.active = 0;
	ButtonPanel_t* p = gPanel;
	if(!p || !PortraitPanel_Active(p))
		return 0;
	if(action == PAD_BACK || action == PAD_PAUSE)
	{
		for(int i = p->total - 1; i >= 0; --i)
			if(p->buttons[i].group == 2 && p->buttons[i].button->enabled)
				return PortraitPanel_Decide(p, i);
		return 0;
	}
	if(action == PAD_CONFIRM && VoicedButton(gFocus))
		return PortraitPanel_Decide(p, gFocus);
	if(action == PAD_MOVE_UP || action == PAD_MOVE_DOWN)
	{
		gBarFade.wheelUntil = GetTicks() + BAR_WHEEL_MS;
		Present_RequestFull();
		int step = action == PAD_MOVE_DOWN ? 1 : -1;
		int first = gFocus >= 0 ? gFocus + step : (step == 1 ? 0 : p->total - 1);
		for(int i = first; i >= 0 && i < p->total; i += step)
			if(VoicedButton(i))
			{
				SetFocus(i);
				if(!SettingsPanel_InPortrait())
					PANEL_VT(p)->setFocus(p, i, 0);
				return 1;
			}
	}
	Knob_t* knob = BacklogKnob();
	if(knob && (action == PAD_PREVIOUS_PAGE || action == PAD_NEXT_PAGE ||
		action == PAD_MOVE_UP || action == PAD_MOVE_DOWN))
	{
		int32_t value[2], max[2];
		Knob_GetValue(knob, value);
		Knob_MaxValue(knob, max);
		int delta = action == PAD_PREVIOUS_PAGE || action == PAD_NEXT_PAGE ? 8 : 1;
		int step = action == PAD_MOVE_DOWN || action == PAD_NEXT_PAGE ? delta : -delta;
		int next = BGI_MAX(0, BGI_MIN(max[1], value[1] + step));
		if(next != value[1])
		{
			if(action == PAD_PREVIOUS_PAGE || action == PAD_NEXT_PAGE)
			{
				SetFocus(-1);
				if(!SettingsPanel_InPortrait())
					PANEL_VT(p)->setFocus(p, -1, 0);
			}
			Knob_SetValue(knob, value[0], next);
			Present_RequestFull();
		}
		return 1;
	}
	return action != PAD_BACK;
}

int BacklogPanel_Pointer(uint32_t serial, int phase, int x, int y)
{
	int native = serial == BACKLOG_NATIVE_POINTER_SERIAL;
	if(!gPanel || (!native && (serial != gIdentity || !gPortrait.pixels)))
		return 0;
	if(phase == CONFIG_POINTER_CANCEL)
	{
		gBacklogMomentum.active = 0;
		gDown = gDragging = gBarGrab = 0;
		SetFocus(-1);
		gPressed = -1;
		return 1;
	}
	if(native ? !BacklogPanel_NativeTouchReady() : !PortraitPanel_Active(gPanel))
		return 0;
	MobileViewport_t paper = gPaper, scrollbar = gScrollbar;
	int thumbHeight = gThumbHeight, slop = BacklogPixels(11), hit;
	if(native)
	{
		int32_t origin[2];
		gWindow->obj.vt->getDrawPos(&gWindow->obj, origin);
		x = (int)((int64_t)x * gGfx->back.w / 65536) - origin[0];
		y = (int)((int64_t)y * gGfx->back.h / 65536) - origin[1];
		paper = IsSteam() ? (MobileViewport_t){13, 9, 1254, 890} :
			(MobileViewport_t){61, 61, 1198, 839};
		scrollbar = IsSteam() ? (MobileViewport_t){1227, 72, 31, 778} :
			(MobileViewport_t){1212, 113, 30, 738};
		Bmp_t thumb;
		thumbHeight = BmpMgr_GetInfo(gDispBmpMgr, &thumb, 1408 + 15) ? thumb.h : 0;
		slop = 14;
		hit = ButtonPanel_HitTestAt(gPanel, (int32_t[]){x, y}, NULL, 1);
		if(hit < 0 && y >= paper.y + paper.height)
			hit = NativeFooterHit(x, y);
	}
	else
	{
		x = (int)((int64_t)x * gPortrait.w / 65536);
		y = (int)((int64_t)y * gPortrait.h / 65536);
		hit = Hit(x, y);
	}
	if(phase == CONFIG_POINTER_DOWN)
	{
		int stopping = MobileScroll_Stop(&gBacklogMomentum);
		MobileScroll_Begin(&gBacklogMomentum, GetTicks());
		if(stopping)
		{
			gDown = gDragging = gBarGrab = 0;
			gPressed = -1;
			SetFocus(-1);
			if(native)
				PANEL_VT(gPanel)->setFocus(gPanel, -1, 0);
			Present_RequestFull();
			return 1;
		}
		gBacklogCarry = 0;
		gBacklogStep = native ? gScript->rowPitch : BGI_MAX(1, BacklogPixels(34));
		gDown = 1;
		gDownX = x;
		gDownY = gLastY = y;
		gDownOnPaper = Contains(paper, x, y);
		gBarGrab = Contains((MobileViewport_t){scrollbar.x - slop, scrollbar.y, scrollbar.width + 2 * slop,
			scrollbar.height}, x, y);
		gDragging = gBarGrab;
		gPressed = hit;
		gPressAt = GetTicks();
		gHoldHaptic = 0;
		gThumbOffset = thumbHeight / 2;
		Knob_t* knob = gBarGrab ? BacklogKnob() : NULL;
		if(knob)
		{
			int32_t value[2], max[2];
			Knob_GetValue(knob, value);
			Knob_MaxValue(knob, max);
			int top = scrollbar.y + (max[1] ? (scrollbar.height - thumbHeight) * value[1] / max[1] : 0);
			if(y >= top && y < top + thumbHeight)
				gThumbOffset = y - top;
		}
	}
	if(gDown && (phase == CONFIG_POINTER_MOVE || phase == CONFIG_POINTER_UP))
	{
		int delta = y - gLastY;
		if(!gDragging && gDownOnPaper && abs(y - gDownY) > slop && abs(y - gDownY) > abs(x - gDownX))
			gDragging = 1;
		Knob_t* knob = gDragging ? BacklogKnob() : NULL;
		if(knob && gBarGrab)
		{
			int32_t cur[2], max[2];
			Knob_GetValue(knob, cur);
			Knob_MaxValue(knob, max);
			int travel = BGI_MAX(1, scrollbar.height - thumbHeight);
			int next = (int)((int64_t)(y - scrollbar.y - gThumbOffset) * max[1] / travel);
			MobileScroll_Drag(&gBacklogMomentum, (int)((int64_t)delta * max[1] * gBacklogStep / travel), GetTicks());
			if(phase == CONFIG_POINTER_UP)
				MobileScroll_Release(&gBacklogMomentum, GetTicks(), paper.height);
			next = BGI_MIN(max[1], BGI_MAX(0, next));
			if(next != cur[1])
			{
				Knob_SetValue(knob, cur[0], next);
				Present_RequestFull();
			}
		}
		else if(knob)
		{
			MobileScroll_Drag(&gBacklogMomentum, -delta, GetTicks());
			ScrollBacklog(knob, -delta);
			if(phase == CONFIG_POINTER_UP)
				MobileScroll_Release(&gBacklogMomentum, GetTicks(), paper.height);
		}
		if(gDragging)
			gLastY = y;
	}
	int focus = (phase == CONFIG_POINTER_HOVER || (gDown && !gDragging && hit == gPressed)) &&
		phase != CONFIG_POINTER_UP ? hit : -1;
	SetFocus(focus);
	if(native)
		PANEL_VT(gPanel)->setFocus(gPanel, focus, 0);
	if(phase == CONFIG_POINTER_UP)
	{
		if(gDown && !gDragging && hit >= 0 && hit == gPressed &&
			abs(x - gDownX) <= slop && abs(y - gDownY) <= slop)
		{
			int voice = VoicedButton(hit);
			int replay = PortraitPanel_Decide(gPanel, hit);
			if(voice && replay && getenv("BGI_PREVIEW_PRESENTATION"))
				fprintf(stderr, "mobile: backlog voice replay row=%d\n", hit);
		}
		gDown = gDragging = gBarGrab = 0;
		gPressed = -1;
	}
	return 1;
}
