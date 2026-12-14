/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/engine.h"
#include "bgi/display.h"
#include "bgi/gfx/bmpmgr.h"
#include "bgi/gfx/bmpops.h"
#include "bgi/gfx/reading.h"
#include "bgi/gfx/gfxmgr.h"
#include "bgi/gfx/portrait_panel.h"
#include "bgi/gfx/touch_feedback.h"
#include "bgi/gfx/window.h"
#include "bgi/mobile_viewport.h"
#include "bgi/input.h"
#include "bgi/panel.h"
#include "bgi/sys.h"
#include "bgi/vm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { NO = 0, YES = 1, LEFT = 400, TOP = 355, WIDTH = 480, HEIGHT = 250 };
enum { LOAD_SLOT_PROMPT = 5, FIRST_RECEIPT = 7, PLATE_CORNER = 18 };
static const Rect_t dialog = {LEFT, TOP, LEFT + WIDTH - 1, TOP + HEIGHT - 1};
static Window_t* gDialog;
static ButtonPanel_t* gConfirmation;
static Bmp_t gPlate, gQuickScene, gQuickFrame;
static uint32_t gPlateCorners[2][2][PLATE_CORNER][PLATE_CORNER];
static int gPlateHasCorners;
static MobileViewport_t gOutput, gSafe, gQuickCell;
static uint32_t gQuickSerial;
static const Thread_t* gQuickThread;
static int gQuickLoad, gReceipt, gFvhdButtons, gAuthoredAction = -1;
static Rect_t gTarget[2];
static int gPainted, gClosing, gFocus, gSelection, gOpacity, gPadStyle;
static uint32_t gSerial = CONFIRMATION_SERIAL, gIdentity = CONFIRMATION_SERIAL;
static int gPressed = -1, gPointerFocus = -1, gPaintedPointer = -1;
static int gHoldTarget = -1, gClickTarget = -1, gPaintedClick = -1;
static uint32_t gPointerTime;
static int gHoldHaptic;
static const Thread_t* gAutoThread;
static uint32_t gAutoAction;
static int gAutoWindow, gAutoDecided;

void ConfirmationPanel_RequestAuto(const Thread_t* thread, uint32_t action)
{
	gAutoThread = thread;
	gAutoAction = action;
}

static void TraceAutoConfirmation(uint32_t action)
{
	if(getenv("BGI_PREVIEW_PRESENTATION"))
		fprintf(stderr, "mobile: confirmation accepted action=%u\n", action);
}

int ConfirmationPanel_AcceptFallback(const Thread_t* thread, uint32_t action)
{
	if(gAutoThread != thread || gAutoAction != action)
		return 0;
	gAutoThread = NULL;
	TraceAutoConfirmation(action);
	return 1;
}

int ConfirmationPanel_Suppress(const Window_t* window)
{
	return gDialog == window && (gAutoWindow || (gOutput.width > 0 && gPlate.pixels));
}

void ConfirmationPanel_UpdateAuto(ButtonPanel_t* panel)
{
	if(gAutoWindow && !gAutoDecided && gConfirmation == panel && PortraitPanel_Decide(panel, YES))
	{
		gAutoDecided = 1;
		if(gAuthoredAction == LOAD_SLOT_PROMPT)
			SavePanel_BeginStoryLoad();
		TraceAutoConfirmation(gAutoAction);
	}
}

void ConfirmationPanel_Viewport(MobileViewport_t output, MobileViewport_t safe)
{
	if(memcmp(&gOutput, &output, sizeof output) || memcmp(&gSafe, &safe, sizeof safe))
	{
		gPressed = gPointerFocus = gHoldTarget = -1;
		if(!gClosing)
			gPainted = 0;
		gQuickSerial = 0;
	}
	gOutput = output;
	gSafe = safe;
}

static void CapturePortraitUnderlay(void)
{
	uint32_t serial, menu;
	DispObj_t* owner;
	MobileViewport_t source;
	const Bmp_t* previous = Reading_Panel(&serial, &owner, &menu, &source);
	int height = BGI_MIN(2340, (int)((int64_t)720 * gOutput.height / gOutput.width));
	if(!Bmp_Alloc(&gQuickScene, 720, height, PM_RGB32) ||
		!Bmp_Alloc(&gQuickFrame, 720, height, PM_RGB32))
	{
		Bmp_Free(&gQuickScene);
		Bmp_Free(&gQuickFrame);
		return;
	}
	PortraitPanel_ComposeUnderlay(&gQuickScene, previous, owner, menu, source);
	gQuickSerial = 0;
}

const Bmp_t* ConfirmationPanel_Compose(const Bmp_t* plate, int opacity, uint32_t serial)
{
	if(!gQuickScene.pixels || !SettingsPanel_InPortrait())
		return NULL;
	if(serial != gQuickSerial)
	{
		MobileViewport_t safe = {
			gSafe.x * gQuickFrame.w / gOutput.width, gSafe.y * gQuickFrame.h / gOutput.height,
			gSafe.width * gQuickFrame.w / gOutput.width, gSafe.height * gQuickFrame.h / gOutput.height};
		int inset = safe.width / PORTRAIT_CONFIRMATION_INSET_DIVISOR;
		gQuickCell = MobileViewport_Fit(plate->w, plate->h, MobileViewport_Inset(safe, inset, 0, inset, 0));
		Blit_Dim(&gQuickFrame, &gQuickScene, opacity * 110 / 256);
		PortraitPanel_StampEdges(&gQuickFrame, plate, gQuickCell);
		for(int y = 0; y < gQuickFrame.h; ++y)
			for(int x = 0; x < gQuickFrame.w; ++x)
				gQuickFrame.pixels[y * gQuickFrame.pitch + x * 4 + 3] = 255;
		gQuickSerial = serial;
	}
	return &gQuickFrame;
}

MobileViewport_t ConfirmationPanel_Region(MobileViewport_t panel)
{
	if(!gQuickFrame.pixels)
		return (MobileViewport_t){0};
	return (MobileViewport_t){
		panel.x + gQuickCell.x * panel.width / gQuickFrame.w,
		panel.y + gQuickCell.y * panel.height / gQuickFrame.h,
		gQuickCell.width * panel.width / gQuickFrame.w,
		gQuickCell.height * panel.height / gQuickFrame.h};
}

int ConfirmationPanel_FadeDuration(const Thread_t* thread, uint32_t handle, int level, int duration)
{
	if(gDialog && gQuickLoad && gQuickThread == thread && duration > 100 && level == 256 &&
		Gfx_FindObject(gGfx, handle) == &gDialog->obj)
		return 100;
	return duration;
}

static void CapturePlateCorners(int bitmap)
{
	Bmp_t art;
	gPlateHasCorners = BmpMgr_GetInfo(gGfxBmpMgr, &art, bitmap) && art.pixels &&
		art.mode == PM_ARGB32 && art.w == WIDTH && art.h == HEIGHT;
	if(!gPlateHasCorners)
		return;
	for(int v = 0; v < 2; ++v)
		for(int h = 0; h < 2; ++h)
			for(int y = 0; y < PLATE_CORNER; ++y)
			{
				const uint32_t* row = (const uint32_t*)(art.pixels + (v ? HEIGHT - 1 - y : y) * art.pitch);
				for(int x = 0; x < PLATE_CORNER; ++x)
					gPlateCorners[v][h][y][x] = row[h ? WIDTH - 1 - x : x];
			}
}

void ConfirmationPanel_FrameDrawn(const Thread_t* t, uint32_t handle, int x, int y, int bitmap)
{
	if((!gMobileReading && !gMobileJapanese) || (!gDialog && (x != LEFT || y != TOP)))
		return;
	const ModuleNode_t* module = Thread_OpcodeModule(t);
	if(!module || strcmp(module->name, "yesnownd._bp") != 0)
		return;
	Window_t* window = (Window_t*)Gfx_FindWindow(gGfx, handle);
	if(window && window == gDialog && !gClosing)
		gPainted = 0;
	else if(!gDialog && window && window->w == 1280 && window->h == 960 &&
		x == LEFT && y == TOP && Bmp_Alloc(&gPlate, WIDTH, HEIGHT, PM_ARGB32))
	{
		int action = bitmap - 1062;
		int authored = Thread_SubahibiConfirmation(t, module);
		CapturePlateCorners(bitmap);
		gAuthoredAction = authored ? action : -1;
		gFvhdButtons = authored && module->size == 2288;
		if(authored && SettingsPanel_InPortrait() && gOutput.width > 0)
		{
			/* FVHD's Yes/No window also draws its timed save receipt. */
			gQuickLoad = module->size == 2288 && action == 4;
			gReceipt = module->size == 2288 && action == 7;
			if(gQuickLoad || gReceipt || (action == 1 && ActionMenu_NativeGameplay()))
			{
				gQuickThread = t;
				CapturePortraitUnderlay();
			}
		}
		gDialog = window;
		gClosing = 0;
		gIdentity = CONFIRMATION_SERIAL | ((gIdentity + 1) & 0x00ffffffu);
		gPressed = gPointerFocus = gPaintedPointer = -1;
		gPainted = 0;
		gAutoWindow = gAutoThread == t;
		gAutoDecided = 0;
	}
}

void ConfirmationPanel_Start(const Thread_t* thread, ButtonPanel_t* p, const PanelDesc_t* desc)
{
	if(!gDialog || p->win != gDialog)
		return;
	gPainted = 0;
	if(gConfirmation || !desc->modal || desc->groupCount != 1 || desc->groups[0].count != 2 || p->total != 2)
		return;
	for(int i = 0; i < 2; ++i)
	{
		Bmp_t button;
		const PanelButton_t* info = p->buttons[i].button;
		if(!p->buttons[i].hasBitmap || !info->enabled ||
			!BmpMgr_GetInfo(gPanelBmpMgr, &button, info->bmpNormal) || button.w <= 0 || button.h <= 0)
			return;
		int x = info->x - LEFT, y = info->y - TOP;
		/* Expand each button within its own half of the authored plate. */
		Rect_t target = {x - 14, y - 14, x + button.w + 13, y + button.h + 13};
		const Rect_t half = {i == YES ? 0 : WIDTH / 2 + 5, 0,
			i == YES ? WIDTH / 2 - 6 : WIDTH - 1, HEIGHT - 1};
		if(!Rect_Clip(&target, &half) || x < half.l || x + button.w - 1 > half.r ||
			y < 0 || y + button.h > HEIGHT)
			return;
		gTarget[i] = target;
	}
	gConfirmation = p;
	gPressed = gPointerFocus = gHoldTarget = gClickTarget = -1;
	if(gAutoWindow && gAutoThread == thread)
		gAutoThread = NULL;
}

void ConfirmationPanel_Hide(const ButtonPanel_t* p)
{
	if(gConfirmation == p)
	{
		gConfirmation = NULL;
		if(!gClosing)
			gPainted = 0;
		gPressed = gPointerFocus = gHoldTarget = gClickTarget = -1;
	}
}

void ConfirmationPanel_Release(const Window_t* window)
{
	if(gDialog != window)
		return;
	gDialog = NULL;
	gConfirmation = NULL;
	gAutoWindow = gAutoDecided = gClosing = 0;
	Bmp_Free(&gPlate);
	Bmp_Free(&gQuickScene);
	Bmp_Free(&gQuickFrame);
	gQuickThread = NULL;
	gQuickLoad = gReceipt = 0;
	gAuthoredAction = -1;
}

int ConfirmationPanel_Opacity(const DispObj_t* window)
{
	if(!gDialog || gAutoWindow || window != &gDialog->obj)
		return 0;
	return (256 - DispObj_EffectiveLevel(window)) * (256 - gWindowsLevel) / 256;
}

static int ConfirmationButtonTone(uint32_t color, int alpha)
{
	int brightness = ((color & 255) + (color >> 8 & 255) * 2 + (color >> 16 & 255)) / 4;
	int opacity = alpha ? color >> 24 : 255;
	return (brightness * opacity + 188 * (255 - opacity)) / 255;
}

void ConfirmationPanel_PaintButton(Bmp_t* dst, int x, int y, const Bmp_t* art, const Bmp_t* labelArt, MobilePadAction_t action,
	uint32_t glyphInk)
{
	int button = MobilePad_GetBinding(action);
	Bmp_t localized = {0};
	if(PortraitPanel_LocalizedButtonArt(&localized, art,
		(Rect_t){art->w / 4, art->h / 6, art->w * 3 / 4, art->h * 5 / 6},
		action == PAD_CONFIRM ? "はい" : "いいえ", button, 0, glyphInk))
	{
		Bmp_Blit(dst, x, y, &localized, 1, 0);
		Bmp_Free(&localized);
		return;
	}
	int size = BGI_MIN(art->h * 3 / 5, art->w / 5);
	int brown = glyphInk == FVHD_BUTTON_INK;
	int showGlyph = MobilePad_IsActive() && button != PAD_UNBOUND && size >= 10;
	if((!brown && !showGlyph) || art->bpp != 4)
	{
		Bmp_Blit(dst, x, y, art, 1, 0);
		return;
	}
	/* The authored labels are drawn into the middle of a level button
	 * plate. Keep the glyph pixels, including their original antialiasing,
	 * and move them as one block to make room for the controller symbol. */
	if(!labelArt || labelArt->w != art->w || labelArt->h != art->h || labelArt->bpp != 4)
		labelArt = art;
	int left = art->w / 4, right = art->w - left - 1;
	int alpha = labelArt->mode == PM_ARGB32;
	Rect_t ink = {right, art->h, left - 1, -1};
	for(int py = art->h / 5; py < art->h * 4 / 5; ++py)
	{
		const uint32_t* row = (const uint32_t*)(labelArt->pixels + py * labelArt->pitch);
		int base = BGI_MIN(ConfirmationButtonTone(row[left - 1], alpha),
			ConfirmationButtonTone(row[right + 1], alpha));
		for(int px = left; px <= right; ++px)
			if(ConfirmationButtonTone(row[px], alpha) < base - 24)
			{
				ink.l = BGI_MIN(ink.l, px);
				ink.r = BGI_MAX(ink.r, px);
				ink.t = BGI_MIN(ink.t, py);
				ink.b = py;
			}
	}
	if(ink.b < ink.t)
		ink = (Rect_t){art->w * 3 / 8, art->h / 4, art->w * 5 / 8, art->h * 3 / 4};
	ink.l = BGI_MAX(left, ink.l - 1);
	ink.r = BGI_MIN(right, ink.r + 1);
	ink.t = BGI_MAX(0, ink.t - 1);
	ink.b = BGI_MIN(art->h - 1, ink.b + 1);
	Bmp_t tinted = {0}, arranged = {0};
	if(brown && Bmp_Alloc(&tinted, art->w, art->h, art->mode))
	{
		Bmp_CopyRect(&tinted, art);
		for(int py = ink.t; py <= ink.b; ++py)
		{
			uint8_t* row = tinted.pixels + py * tinted.pitch;
			const uint32_t* reference = (const uint32_t*)(labelArt->pixels + py * labelArt->pitch);
			int base = BGI_MIN(ConfirmationButtonTone(reference[left - 1], alpha),
				ConfirmationButtonTone(reference[right + 1], alpha));
			for(int px = ink.l; px <= ink.r; ++px)
			{
				int mix = BGI_MAX(0, base - ConfirmationButtonTone(reference[px], alpha));
				mix = BGI_MIN(1 + base / 2, mix);
				for(int channel = 0; channel < 3; ++channel)
				{
					int target = glyphInk >> (8 * channel) & 255;
					uint8_t* value = row + px * 4 + channel;
					if(*value < target)
						*value += (target - *value) * mix / (1 + base / 2);
				}
			}
		}
		art = &tinted;
	}
	int placed = showGlyph && PortraitPanel_BoundButtonArt(&arranged, art, ink, button, glyphInk);
	Bmp_Blit(dst, x, y, placed ? &arranged : art, 1, 0);
	Bmp_Free(&arranged);
	Bmp_Free(&tinted);
}

static void SetPlateOpacity(int opacity)
{
	unsigned visible = BGI_MIN(opacity, 255);
	uint32_t alpha = (uint32_t)visible << 24;
	for(int y = 0; y < gPlate.h; ++y)
	{
		uint32_t* row = (uint32_t*)(gPlate.pixels + y * gPlate.pitch);
		for(int x = 0; x < gPlate.w; ++x)
			row[x] = (row[x] & 0x00ffffffu) | alpha;
	}
	/* The menu dimmer and the plate fade are independent. Restore the
	 * authored corner silhouette after setting the body's fade opacity. */
	if(gPlateHasCorners)
		for(int v = 0; v < 2; ++v)
			for(int h = 0; h < 2; ++h)
				for(int y = 0; y < PLATE_CORNER; ++y)
				{
					uint32_t* row = (uint32_t*)(gPlate.pixels + (v ? HEIGHT - 1 - y : y) * gPlate.pitch);
					for(int x = 0; x < PLATE_CORNER; ++x)
					{
						uint32_t pixel = gPlateCorners[v][h][y][x];
						unsigned coverage = pixel >> 24;
						if(coverage >= 224)
							break;
						row[h ? WIDTH - 1 - x : x] = coverage <= 4 ? 0x00ffffffu :
							((visible * coverage / 224) << 24) | (pixel & 0x00ffffffu);
					}
				}
	gOpacity = opacity;
	gPainted = 1;
	gSerial = CONFIRMATION_SERIAL | ((gSerial + 1) & 0x00ffffffu);
}

int ConfirmationPanel_Closing(void)
{
	return gDialog && gClosing;
}

const Bmp_t* ConfirmationPanel_Bitmap(uint32_t* serial, DispObj_t** window)
{
	if(!gDialog || gAutoWindow || !gWindowsShown || !gDialog->obj.visible || !gDialog->obj.enabled || (!gClosing && !gDialog->frameVisible))
		return NULL;
	int opacity = ConfirmationPanel_Opacity(&gDialog->obj);
	if(gClosing)
	{
		/* The native script dismantles the button panel before starting its
		 * fade. Fade the last complete pressed plate, including both icons. */
		if(opacity <= 0)
			return NULL;
		if(gOpacity != opacity)
			SetPlateOpacity(opacity);
		*serial = gSerial;
		*window = &gDialog->obj;
		return &gPlate;
	}
	ButtonPanel_t* p = gConfirmation;
	int focus = p ? p->focus : -1, selected = p ? p->groups[0].selected : -1;
	/* The original panel is drawn before its fade and registered afterward.
	 * Paint the authored button sprites with prompts during that first fade. */
	int authoredButtons = (unsigned)gAuthoredAction < FIRST_RECEIPT;
	int pad = (p || authoredButtons) && MobilePad_IsActive() ? (1 + MobilePad_GetBinding(PAD_CONFIRM)) |
		((1 + MobilePad_GetBinding(PAD_BACK)) << 5) | (MobilePad_EffectiveFamily() << 10) : 0;
	int click = gClickTarget;
	if(pad && click < 0 && opacity == 256 && PortraitPanel_Active(p))
		click = MobilePad_ConfirmHeld() ? YES : MobilePad_ActionHeld(PAD_BACK) ? NO : -1;
	if(!gPainted || gFocus != focus || gSelection != selected || gOpacity != opacity || gPadStyle != pad ||
		gPointerFocus != gPaintedPointer || click != gPaintedClick)
	{
		int paintButtons = pad || (gFvhdButtons && authoredButtons);
		Bmp_t plate = paintButtons ? gDialog->frame : gDialog->comp;
		Bmp_Crop(&plate, &dialog);
		Bmp_Fill(&gPlate, NULL, 0xff384652u);
		if(Bmp_Blit(&gPlate, 0, 0, &plate, 1, 0) != 0)
			return NULL;
		int item = click >= 0 ? click : gPointerFocus;
		if(paintButtons)
		{
			for(int i = 0; i < 2; ++i)
			{
				const PanelButton_t* target = p ? p->buttons[i].button : NULL;
				int x = target ? target->x : i == YES ? 448 : 656;
				int y = target ? target->y : gFvhdButtons ? 497 : 493;
				int normal = target ? target->bmpNormal : i == YES ? 1056 : 1059;
				int sprite = target && click == i && target->bmpSelected >= 0 ? target->bmpSelected :
					target && !pad && item == i && target->bmpFocus >= 0 ? target->bmpFocus : normal;
				Bmp_t art, label;
				if(BmpMgr_GetInfo(gPanelBmpMgr, &art, sprite) && art.pixels)
				{
					int hasLabel = BmpMgr_GetInfo(gPanelBmpMgr, &label, normal) && label.pixels;
					ConfirmationPanel_PaintButton(&gPlate, x - LEFT, y - TOP, &art,
						hasLabel ? &label : NULL, i == YES ? PAD_CONFIRM : PAD_BACK,
						gFvhdButtons ? FVHD_BUTTON_INK : 0x000d2d2du);
				}
			}
		}
		else if(p && item >= 0)
		{
			const PanelInfo_t* selectedInfo = &p->buttons[item];
			Bmp_t button;
			int32_t sprite = click >= 0 ? selectedInfo->button->bmpSelected : selectedInfo->button->bmpFocus;
			if(sprite >= 0 && BmpMgr_GetInfo(gPanelBmpMgr, &button, sprite) && button.pixels)
				Bmp_Blit(&gPlate, selectedInfo->button->x - LEFT, selectedInfo->button->y - TOP, &button, 1, 0);
		}
		gPadStyle = pad;
		gPaintedPointer = gPointerFocus;
		gPaintedClick = click;
		gFocus = focus;
		gSelection = selected;
		SetPlateOpacity(opacity);
	}
	*serial = gSerial;
	*window = &gDialog->obj;
	return &gPlate;
}

int ConfirmationPanel_Ready(void)
{
	return !gClosing && gPainted && gOpacity == 256 && (gReceipt || PortraitPanel_Active(gConfirmation));
}

int ConfirmationPanel_Button(uint32_t serial, int x, int y)
{
	if(PortraitPanel_IsSaveGridConfirmation(serial))
	{
		if(!SavePanel_ConfirmationPoint(&x, &y))
			return -1;
		serial &= ~CONFIRMATION_SAVE_GRID_FLAG;
	}
	if(serial & CONFIRMATION_GAMEPLAY_FLAG)
	{
		if(!gQuickFrame.pixels || gQuickCell.width <= 0 || gQuickCell.height <= 0 ||
			(unsigned)x >= 65536u || (unsigned)y >= 65536u)
			return -1;
		x = (x * gQuickFrame.w / 65536 - gQuickCell.x) * 65536 / gQuickCell.width;
		y = (y * gQuickFrame.h / 65536 - gQuickCell.y) * 65536 / gQuickCell.height;
		serial &= ~CONFIRMATION_GAMEPLAY_FLAG;
	}
	if(gReceipt || serial != gIdentity || (unsigned)x >= 65536 || (unsigned)y >= 65536 || !ConfirmationPanel_Ready())
		return -1;
	x = x * WIDTH / 65536;
	y = y * HEIGHT / 65536;
	for(int i = 0; i < 2; ++i)
	{
		const Rect_t* target = &gTarget[i];
		if(x >= target->l && x <= target->r && y >= target->t && y <= target->b)
			return i;
	}
	return -1;
}

uint32_t ConfirmationPanel_Identity(void)
{
	return gIdentity;
}

int ConfirmationPanel_Pointer(uint32_t serial, int phase, int x, int y)
{
	if((serial & ~(CONFIRMATION_SAVE_GRID_FLAG | CONFIRMATION_GAMEPLAY_FLAG)) != gIdentity || !gDialog)
		return 0;
	if(gReceipt)
	{
		if(phase == CONFIG_POINTER_UP && ConfirmationPanel_Ready())
		{
			Input_OnKeyDown(1, 0);
			Input_OnKeyUp(1);
		}
		return 1;
	}
	if(gClickTarget >= 0)
		return 1;
	int button = phase == CONFIG_POINTER_CANCEL ? -1 : ConfirmationPanel_Button(serial, x, y);
	if(phase == CONFIG_POINTER_DOWN)
	{
		gPressed = button;
		gHoldHaptic = 0;
		gPointerTime = GetTicks();
	}
	int activate = phase == CONFIG_POINTER_UP && button >= 0 && button == gPressed;
	gHoldTarget = button == gPressed ? button : -1;
	int focus = phase == CONFIG_POINTER_HOVER ||
		(gHoldTarget >= 0 && GetTicks() - gPointerTime >= PANEL_TOUCH_HOVER_MS) ? button : -1;
	if(phase == CONFIG_POINTER_CANCEL || phase == CONFIG_POINTER_UP)
	{
		gPressed = gHoldTarget = -1;
		focus = -1;
	}
	if(gPointerFocus != focus)
	{
		gPointerFocus = focus;
		Present_RequestFull();
	}
	if(activate)
	{
		gClickTarget = button;
		gPointerTime = GetTicks();
		Present_RequestFull();
	}
	return 1;
}

static int ChooseConfirmation(int button)
{
	if(button < 0 || !PortraitPanel_Active(gConfirmation) || !Panel_Allowed())
		return 0;
	uint32_t message[3] = {0x10000000u, (uint32_t)button, 1};
	int decided = ButtonPanel_OnMessage(&gConfirmation->p, 3, message);
	if(decided && button == YES && gAuthoredAction == LOAD_SLOT_PROMPT)
		SavePanel_BeginStoryLoad();
	return decided;
}

void ConfirmationPanel_UpdatePointer(uint32_t now)
{
	if(gHoldTarget >= 0 && !gHoldHaptic && now - gPointerTime >= PANEL_TOUCH_HOVER_MS)
	{
		gHoldHaptic = 1;
		TouchFeedback_Haptic(TOUCH_HAPTIC_HOLD);
	}
	if(gHoldTarget >= 0 && gPointerFocus != gHoldTarget && now - gPointerTime >= PANEL_TOUCH_HOVER_MS)
	{
		gPointerFocus = gHoldTarget;
		Present_RequestFull();
	}
	if(gClickTarget >= 0 && now - gPointerTime >= PANEL_TOUCH_CLICK_MS)
	{
		uint32_t serial;
		DispObj_t* window;
		/* A low frame rate can skip the pressed paint before this tick. */
		const Bmp_t* pressed = ConfirmationPanel_Bitmap(&serial, &window);
		if(ChooseConfirmation(gClickTarget))
		{
			gClosing = pressed != NULL;
			gClickTarget = -1;
		}
		else if(now - gPointerTime >= 2 * PANEL_TOUCH_HOVER_MS)
			gClickTarget = -1;
		Present_RequestFull();
	}
}

void ConfirmationPanel_Tap(uint32_t serial, int x, int y)
{
	int button = ConfirmationPanel_Button(serial, x, y);
	if(button >= 0 && gClickTarget < 0)
	{
		gClickTarget = button;
		gPointerTime = GetTicks();
		Present_RequestFull();
	}
}

void ConfirmationPanel_ClearPadFocus(void)
{
	if(gDialog && gPointerFocus >= 0)
	{
		gPointerFocus = -1;
		Present_RequestFull();
	}
}

void ConfirmationPanel_Pad(MobilePadAction_t action)
{
	if(!ConfirmationPanel_Ready() || gClickTarget >= 0)
		return;
	if(gReceipt)
	{
		if(action == PAD_BACK || action == PAD_CONFIRM)
		{
			Input_OnKeyDown(1, 0);
			Input_OnKeyUp(1);
		}
		return;
	}
	if(action != PAD_CONFIRM && action != PAD_BACK)
		return;
	gClickTarget = action == PAD_CONFIRM ? YES : NO;
	gPointerTime = GetTicks();
	Present_RequestFull();
}
