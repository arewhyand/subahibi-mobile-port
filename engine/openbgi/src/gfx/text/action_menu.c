/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/engine.h"
#include "bgi/display.h"
#include "bgi/file.h"
#include "bgi/gfx/bmpmgr.h"
#include "bgi/gfx/gfxmgr.h"
#include "bgi/gfx/launch_resume.h"
#include "bgi/gfx/portrait_panel.h"
#include "bgi/gfx/save_transfer_page.h"
#include "bgi/gfx/sprite.h"
#include "bgi/gfx/touch_feedback.h"
#include "bgi/gfx/window.h"
#include "bgi/mobile_viewport.h"
#include "bgi/panel.h"
#include "bgi/sys.h"
#include "bgi/vm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum MenuKind { MENU_NONE, MENU_TITLE, MENU_GAMEPLAY };
enum { MENU_WIDTH = 760, ROW_HEIGHT = 106, BUTTON_INSET = 14 };
enum { TITLE_HOLD_MS = 200, TITLE_ACTIVATION_MS = 84, GAMEPLAY_HOLD_MS = 250 };
enum { TITLE_START = 0, TITLE_EXIT = 4, TITLE_RETURN = 9 };
/* Both pause scripts use slot 7 for Hide Window, then Title and Exit. */
enum { GAMEPLAY_TITLE = 8, GAMEPLAY_EXIT = 9 };

static ButtonPanel_t* gMenuPanel;
static enum MenuKind gMenuKind;
static Bmp_t gMenuButtons;
static int gMenuActions[ACTION_MENU_MAX_ITEMS], gMenuCount, gMenuPainted, gTitlePadStyle;
static int32_t gMenuBitmaps[ACTION_MENU_MAX_ITEMS];
static uint32_t gMenuSerial;
static uint32_t gGameplayWindow;
static int gGameplaySlot;
static int gGameplayFvhd;
static int gGameplayDetails = 1, gGameplayHoldRow = -1;
static int gGameplayActivation = -1, gGameplayPadItem = -1;
static uint32_t gGameplayHoldTime, gGameplayActivationTime;
static int32_t gGameplayClickOffset[2];
static Bmp_t gGameplaySheet;
static Bmp_t gGameplayDismissComposite;
static int gGameplayDismissRequested;
static uint32_t gGameplaySerial;
static Bmp_t gCoverSheet, gCoverLogo, gSteamCoverLogo, gCoverCredit, gCoverCreditHalo;
static MobileViewport_t gCoverOutput, gCoverSafe, gCoverMenu;
static uint32_t gCoverIdentity, gCoverPixels;
static uint32_t gCoverPressTime, gCoverActivationTime;
static int gCoverHoldHaptic;
static int gSteamTitle, gCoverReady, gCoverPressed = -1, gCoverFocus = -1;
static int gCoverActivation = -1, gCoverPointerRow = -1;
static int gPadTitleReturn = -1, gPadExtrasReturn = -1;
static uint32_t gPadTitleUntil;
static const uint8_t* gCoverFrame;

void ActionMenu_Viewport(MobileViewport_t output, MobileViewport_t safe)
{
	if(memcmp(&gCoverOutput, &output, sizeof output) || memcmp(&gCoverSafe, &safe, sizeof safe))
		gCoverReady = 0;
	gCoverOutput = output;
	gCoverSafe = safe;
}

void ActionMenu_Reset(void)
{
	gMenuPanel = NULL;
	gGameplayWindow = 0;
	gGameplayDetails = 1;
	gGameplayHoldRow = -1;
	gGameplayActivation = gGameplayPadItem = -1;
	gGameplayDismissRequested = 0;
	gCoverReady = 0;
	gPadTitleReturn = gPadExtrasReturn = -1;
	gPadTitleUntil = 0;
	gCoverPressed = gCoverFocus = gCoverActivation = -1;
	Bmp_Free(&gMenuButtons);
	Bmp_Free(&gGameplaySheet);
	Bmp_Free(&gGameplayDismissComposite);
	Bmp_Free(&gCoverSheet);
	Bmp_Free(&gCoverLogo);
	Bmp_Free(&gSteamCoverLogo);
	Bmp_Free(&gCoverCredit);
	Bmp_Free(&gCoverCreditHalo);
}

static int TitleEdition(const Thread_t* t, const ModuleNode_t* module, uint32_t fvhd, uint32_t steam)
{
	if(!module || strcmp(module->name, "title._bp") != 0)
		return 0;
	uint32_t offset = t->opIP - module->base;
	if(module->size == 6544 && offset == fvhd && Thread_ModuleFingerprint(t, module) == 0xa47c85d9u)
		return 1;
	if(module->size == 5968 && offset == steam && Thread_ModuleFingerprint(t, module) == 0xb9730c13u)
		return 2;
	return 0;
}

void ActionMenu_BeforeTitleShow(const Thread_t* thread)
{
	if((gMobileReading || gMobileJapanese) && TitleEdition(thread, Thread_OpcodeModule(thread), 0x4be, 0x459))
		Reading_TitleOpening();
}

static int FvhdGameplayModule(const Thread_t* thread, const ModuleNode_t* module)
{
	if(gMobileJapanese)
		return module->size == 17712 && Thread_ModuleFingerprint(thread, module) == 0x2253ef9du;
	return module->size == 17696 && Thread_ModuleFingerprint(thread, module) == 0xc6ff46feu;
}

int ActionMenu_TrackFade(const Thread_t* thread, uint32_t handle, int duration)
{
	if(!gMobileReading && !gMobileJapanese)
		return duration;
	const ModuleNode_t* module = Thread_OpcodeModule(thread);
	if(!module || strcmp(module->name, "iconmngr._bp") != 0)
		return duration;
	uint32_t offset = thread->opIP - module->base;
	int steam = module->size == 17424 && (offset == 0x1b8d || offset == 0x1d1c) &&
		Thread_ModuleFingerprint(thread, module) == 0xcfc2fbceu;
	int fvhd = (offset == 0x1b4e || offset == 0x1cca) && FvhdGameplayModule(thread, module);
	if(steam || fvhd)
	{
		const DispObj_t* window = Gfx_FindWindow(gGfx, handle);
		if(window && offset == (steam ? 0x1b8d : 0x1b4e))
		{
			gGameplayWindow = handle;
			gGameplaySlot = window->slotId;
			gGameplayFvhd = fvhd;
			gGameplayDismissRequested = 0;
			Bmp_Free(&gGameplayDismissComposite);
		}
		else if(window && gGameplayDismissRequested && handle == gGameplayWindow && window->slotId == gGameplaySlot)
		{
			/* Keep the original 150 ms close fade for the portrait background tap
			 * even when the script would skip effects. */
			gGameplayDismissRequested = 0;
			duration = BGI_MAX(duration, 150);
		}
	}
	return duration;
}

DispObj_t* ActionMenu_GameplayWindow(void)
{
	if(!gGameplayWindow || !gGfx || gCoverOutput.width <= 0)
		return NULL;
	DispObj_t* window = Gfx_FindWindow(gGfx, gGameplayWindow);
	if(!window || window->slotId != gGameplaySlot || !window->vt->isVisible(window))
		return NULL;
	return window->vt->sortKey(window) >= Gfx_GetDrawLimit(gGfx) ? window : NULL;
}

static DispObj_t* GameplayWindow(void)
{
	return gCoverOutput.width < gCoverOutput.height ? ActionMenu_GameplayWindow() : NULL;
}

int ActionMenu_NativeGameplay(void)
{
	return ActionMenu_GameplayWindow() != NULL;
}

int ActionMenu_ShowFocusDetails(const ButtonPanel_t* panel)
{
	return gMenuKind != MENU_GAMEPLAY || panel != gMenuPanel || !ActionMenu_NativeGameplay() || gGameplayDetails;
}

static void SetGameplayDetails(int visible)
{
	if(gGameplayDetails != visible)
	{
		gGameplayDetails = visible;
		ButtonPanel_t* p = gMenuPanel;
		if(p && gMenuKind == MENU_GAMEPLAY && p->focus >= 0)
		{
			PANEL_VT(p)->setFocus(p, p->focus, 1);
			Present_RequestFull();
		}
	}
}

void ActionMenu_GameplayPointerDetails(int phase, int x, int y)
{
	if(!ActionMenu_NativeGameplay() || !gMenuPanel || gMenuKind != MENU_GAMEPLAY)
		return;
	if(phase == CONFIG_POINTER_HOVER || phase == CONFIG_POINTER_UP || phase == CONFIG_POINTER_CANCEL)
	{
		gGameplayHoldRow = -1;
		SetGameplayDetails(phase == CONFIG_POINTER_HOVER);
		return;
	}
	const int32_t point[2] = {x, y};
	int row = ButtonPanel_HitTestAt(gMenuPanel, point, NULL, 1);
	if(phase == CONFIG_POINTER_DOWN || (gGameplayHoldRow >= 0 && row != gGameplayHoldRow))
	{
		gGameplayHoldRow = row;
		gGameplayHoldTime = GetTicks();
		SetGameplayDetails(0);
	}
}

static int MenuItemEnabled(ButtonPanel_t* panel, int item)
{
	if(item < 0 || item >= panel->total)
		return 0;
	const PanelInfo_t* info = &panel->buttons[item];
	return info->hasBitmap && info->virt && info->button->enabled && info->button->hitMaskBmp != -2 &&
		PANEL_VT(panel)->canDecide(panel, info->group, info->index);
}

static void StyleGameplayRow(Window_t* window, int row, DispObj_t* hit, int enabled)
{
	DispObj_t* sprite = row < window->subCount ? window->sub[row] : NULL;
	if(!sprite)
		return;
	int level = enabled ? 0 : 188;
	int zoom = gCoverOutput.width > gCoverOutput.height ? 81920 : 65536;
	Sprite_t* art = (Sprite_t*)sprite;
	if(art->zoomX == zoom && sprite->vt->getLevel(sprite) == level)
		return;
	int oldZoom = art->zoomX;
	if(oldZoom != zoom)
	{
		Sprite_SetZoom(art, zoom, zoom);
		if(hit && oldZoom > 0)
		{
			int width = hit->bmp.w * zoom / oldZoom;
			int height = BGI_MIN(hit->bmp.h * zoom / oldZoom, 72);
			DispObj_BuildHitMask(hit, NULL);
			DispObj_SetVirtualSize(hit, width, height);
		}
	}
	sprite->vt->setLevel(sprite, level);
	Window_RecompositeAll(window);
}

static void PaintUnavailableGameplayActions(ButtonPanel_t* panel)
{
	for(int i = 0; i < gMenuCount; ++i)
	{
		int item = gMenuActions[i];
		StyleGameplayRow(panel->win, item, panel->buttons[item].virt, MenuItemEnabled(panel, item));
	}
}

static int ActivateGameplayItem(ButtonPanel_t* panel, int item)
{
	if(!MenuItemEnabled(panel, item))
		return 0;
	gGameplayActivation = item;
	gGameplayActivationTime = GetTicks();
	gGameplayHoldRow = -1;
	gGameplayDetails = 0;
	PANEL_VT(panel)->setFocus(panel, item, 1);
	Present_RequestFull();
	return 1;
}

int ActionMenu_GameplayActivate(int x, int y)
{
	ButtonPanel_t* panel = gMenuPanel;
	if(!ActionMenu_NativeGameplay() || gMenuKind != MENU_GAMEPLAY || !PortraitPanel_Active(panel))
		return 0;
	if(gGameplayActivation >= 0)
		return 1;
	if(ActionMenu_GameplayBlank(x, y))
		return 0;
	const int32_t point[2] = {x, y};
	int item = ButtonPanel_HitTestAt(panel, point, gGameplayClickOffset, 1);
	return ActivateGameplayItem(panel, item);
}

int ActionMenu_GameplayClickArt(const ButtonPanel_t* panel, int group, int index)
{
	if(panel != gMenuPanel || gMenuKind != MENU_GAMEPLAY || gGameplayActivation < 0)
		return -1;
	const PanelInfo_t* info = &panel->buttons[gGameplayActivation];
	return info->group == group && info->index == index ? info->button->bmpSelected : -1;
}

int ActionMenu_GameplayBlank(int x, int y)
{
	const DispObj_t* window = ActionMenu_GameplayWindow();
	if(!window || !gMenuPanel || window != &gMenuPanel->win->obj ||
		!PortraitPanel_Active(gMenuPanel) || !Panel_Allowed())
		return 0;
	const Window_t* menu = gMenuPanel->win;
	if((unsigned)x >= (unsigned)menu->w || (unsigned)y >= (unsigned)menu->h)
		return 1;
	const int32_t point[2] = {x, y};
	if(gGameplayFvhd)
		return ButtonPanel_HitTestAt(gMenuPanel, point, NULL, 1) < 0;
	/* Some authored hit rectangles include the transparent gaps between
	 * buttons. Compare the drawn pixel against the original dim layer. */
	if(menu->comp.pixels && menu->frame.pixels && menu->comp.bpp == menu->frame.bpp)
	{
		const uint8_t* drawn = menu->comp.pixels + y * menu->comp.pitch + x * menu->comp.bpp;
		const uint8_t* backing = menu->frame.pixels + y * menu->frame.pitch + x * menu->frame.bpp;
		return memcmp(drawn, backing, menu->comp.bpp) == 0;
	}
	return ButtonPanel_HitTestAt(gMenuPanel, point, NULL, 1) < 0;
}

void ActionMenu_DismissGameplay(void)
{
	if(!PortraitPanel_Decide(gMenuPanel, -1))
		return;
	gGameplayDismissRequested = 1;
	const Bmp_t* composite = &gMenuPanel->win->comp;
	Bmp_Free(&gGameplayDismissComposite);
	/* Preserve the same buttons and dim layer while the script tears down
	 * the interactive panel. The window tween fades this snapshot as one layer. */
	if(composite->pixels && Bmp_Alloc(&gGameplayDismissComposite, composite->w, composite->h, composite->mode))
		Bmp_CopyRect(&gGameplayDismissComposite, composite);
	Present_RequestFull();
}

/* The visual row list also includes authored disabled buttons. Leave their
 * art in place and give pointer and pad input the same eligibility check. */
static int MenuRowEnabled(ButtonPanel_t* panel, int row)
{
	return (unsigned)row < (unsigned)gMenuCount && MenuItemEnabled(panel, gMenuActions[row]);
}

static int NextMenuPadRow(ButtonPanel_t* panel, int current, int direction)
{
	int selected = MenuRowEnabled(panel, current);
	int row = selected ? current + direction : 0;
	if(!selected)
		direction = 1;
	for(; (unsigned)row < (unsigned)gMenuCount; row += direction)
		if(MenuRowEnabled(panel, row))
			return row;
	return selected ? current : -1;
}

static int NextGameplayPadItem(ButtonPanel_t* panel, int current, int direction)
{
	int row = -1;
	for(int i = 0; i < gMenuCount; ++i)
		if(gMenuActions[i] == current)
		{
			row = i;
			break;
		}
	row = NextMenuPadRow(panel, row, direction);
	return row >= 0 ? gMenuActions[row] : -1;
}

int ActionMenu_GameplayFocus(ButtonPanel_t* panel, int pointerFocus)
{
	if(panel != gMenuPanel || gMenuKind != MENU_GAMEPLAY || !PortraitPanel_Active(panel) ||
		ActionMenu_GameplayWindow() != &panel->win->obj)
		return pointerFocus;
	if(gGameplayActivation >= 0)
		return gGameplayActivation;
	if(!MobilePad_IsActive() || gGameplayDismissRequested || !Panel_Allowed())
		return pointerFocus;
	if(!MenuItemEnabled(panel, gGameplayPadItem))
	{
		if(MobilePad_ConfirmHeld())
			return -1;
		gGameplayPadItem = NextGameplayPadItem(panel, -1, 1);
	}
	SetGameplayDetails(1);
	return gGameplayPadItem;
}

const Bmp_t* ActionMenu_GameplayPortrait(uint32_t* serial, DispObj_t** window, MobileViewport_t* source)
{
	DispObj_t* object = GameplayWindow();
	if(!object || gCoverSafe.width <= 0 || gCoverSafe.height <= 0)
	{
		if(gGameplayDismissComposite.pixels)
			Bmp_Free(&gGameplayDismissComposite);
		return NULL;
	}
	const Window_t* menu = (const Window_t*)object;
	if(!menu->comp.pixels)
		return NULL;
	/* Keep the scale of the original column and use the unused portion of
	 * its desktop canvas to fill the rest of the portrait safe area. */
	int width = BGI_MIN(menu->w, BGI_MAX(352, (int)((int64_t)gCoverSafe.width * menu->h / gCoverSafe.height)));
	if(!gGameplaySheet.pixels || width != gGameplaySheet.w || menu->h != gGameplaySheet.h)
	{
		Bmp_Free(&gGameplaySheet);
		if(!Bmp_Alloc(&gGameplaySheet, width, menu->h, PM_ARGB32))
			return NULL;
	}
	const Rect_t bounds = {0, 0, width - 1, menu->h - 1};
	Bmp_Clear(&gGameplaySheet, NULL);
	if(gGameplayDismissComposite.pixels)
	{
		Bmp_t snapshot = gGameplayDismissComposite;
		Bmp_Crop(&snapshot, &bounds);
		int level = 256 - (256 - DispObj_EffectiveLevel(object)) * (256 - gWindowsLevel) / 256;
		Bmp_BlitEffect(&gGameplaySheet, &snapshot, DispObj_GetEffect(object), level);
	}
	else
		object->vt->draw(object, &gGameplaySheet, &bounds, 0);
	*serial = ++gGameplaySerial;
	*source = (MobileViewport_t){0, 0, width, menu->h};
	*window = object;
	return &gGameplaySheet;
}

int ActionMenu_GameplayPoints(int points[3 * ACTION_MENU_MAX_ITEMS])
{
	if(!ActionMenu_NativeGameplay() || gMenuKind != MENU_GAMEPLAY || !PortraitPanel_Active(gMenuPanel))
		return 0;
	int count = 0;
	for(int i = 0; i < gMenuCount; ++i)
	{
		int id = gMenuActions[i];
		if(id < 0 || !gMenuPanel->buttons[id].virt)
			continue;
		Rect_t rect;
		DispObj_ScreenRect(gMenuPanel->buttons[id].virt, &rect);
		points[count++] = id;
		points[count++] = (rect.l + rect.r + 1) / 2;
		points[count++] = (rect.t + rect.b + 1) / 2;
	}
	return count;
}

static enum MenuKind RecognizeMenu(const Thread_t* t, const SpriteDesc_t* desc)
{
	if((!gMobileReading && !gMobileJapanese) || desc->groupCount != 1)
		return MENU_NONE;
	const ModuleNode_t* module = Thread_OpcodeModule(t);
	if(!module)
		return MENU_NONE;
	uint32_t offset = t->opIP - module->base;
	int count = desc->groups[0].count;
	if(strcmp(module->name, "title._bp") == 0)
	{
		int edition = TitleEdition(t, module, 0x550, 0x4e8);
		if((edition == 1 && count == 11) || (edition == 2 && count == 10))
			return MENU_TITLE;
	}
	else if(strcmp(module->name, "iconmngr._bp") == 0)
	{
		/* Each script paints an inactive panel before fading in, then
		 * rebuilds it as an interactive panel with the same row layout. */
		if((count == 12 && (offset == 0x1b23 || offset == 0x1bb9) && FvhdGameplayModule(t, module)) ||
			(count == 10 && module->size == 17424 && (offset == 0x1b62 || offset == 0x1bd6) &&
				Thread_ModuleFingerprint(t, module) == 0xcfc2fbceu))
			return MENU_GAMEPLAY;
	}
	return MENU_NONE;
}

/* The Japanese script loads three native states per SGMenu button. The
 * focus artwork already has a Japanese hint below the button face. */
static void LocalizeGameplayActions(void)
{
	static const char* const captions[] = {
		"セーブ", "ロード", "スキップ", "オート", "バックログ", "設定",
		"キー設定", "タイトルへ", "終了", "ウィンドウ非表示", "クイックロード"
	};
	enum { FIRST_BUTTON = 1088, STATES = 3 };
	for(unsigned i = 0; i < BGI_COUNTOF(captions); ++i)
		for(int state = 0; state < STATES; ++state)
		{
			Bmp_t sprite;
			if(!BmpMgr_GetInfo(gPanelBmpMgr, &sprite, FIRST_BUTTON + STATES * i + state) ||
				sprite.w != 382 || sprite.h != 76 || sprite.bpp != 4)
				continue;
			Bmp_t face = sprite, localized = {0};
			Bmp_Crop(&face, &(Rect_t){0, 0, 251, 52});
			uint32_t ink = state ? FVHD_BUTTON_INK : 0x00ffffffu;
			if(PortraitPanel_LocalizedButtonArt(&localized, &face,
				(Rect_t){13, 7, 237, 45}, captions[i], PAD_UNBOUND, 0, ink))
				Bmp_Blit(&sprite, 0, 0, &localized, 0x80, 0);
			Bmp_Free(&localized);
		}
}

void ActionMenu_Prepare(const Thread_t* t, SpriteDesc_t* desc)
{
	enum MenuKind kind = RecognizeMenu(t, desc);
	if(kind == MENU_TITLE)
	{
		SpriteGroup_t* group = &desc->groups[0];
		SpriteButton_t* exit = &group->buttons[TITLE_EXIT];
		exit->shown = exit->enabled = 0;
		if(group->selected == TITLE_EXIT)
			group->selected = -1;
	}
	if(kind != MENU_GAMEPLAY)
		return;
	if(gMobileJapanese)
		LocalizeGameplayActions();
	enum { KEY_CONFIG = 6 };
	SpriteGroup_t* group = &desc->groups[0];
	SpriteButton_t* exit = &group->buttons[GAMEPLAY_EXIT];
	exit->shown = exit->enabled = 0;
	if(group->selected == GAMEPLAY_EXIT)
		group->selected = -1;
	SpriteButton_t* key = &group->buttons[KEY_CONFIG];
	if(!key->shown)
		return;
	int gap = 0;
	for(int i = 0; i < group->count; ++i)
	{
		const SpriteButton_t* row = &group->buttons[i];
		int distance = row->y - key->y;
		if(row->shown && row->bmpNormal >= 0 && distance > 0 && (!gap || distance < gap))
			gap = distance;
	}
	for(int i = 0; gap && i < group->count; ++i)
	{
		SpriteButton_t* row = &group->buttons[i];
		if(row->y > key->y)
			row->y -= gap;
	}
	/* Keep the slot so each remaining decision still returns its script index. */
	key->shown = key->enabled = 0;
	if(group->selected == KEY_CONFIG)
		group->selected = -1;
}

void ActionMenu_StyleInitial(const Thread_t* t, Window_t* window, const SpriteDesc_t* desc)
{
	if(RecognizeMenu(t, desc) != MENU_GAMEPLAY)
		return;
	const SpriteGroup_t* group = &desc->groups[0];
	for(int row = 0; row < group->count; ++row)
	{
		const SpriteButton_t* button = &group->buttons[row];
		StyleGameplayRow(window, row, NULL, button->enabled && button->hitMaskBmp != -2);
	}
}

void ActionMenu_Start(const Thread_t* t, ButtonPanel_t* p, const SpriteDesc_t* desc)
{
	if(gMenuPanel || !p->win->frame.pixels || p->win->frame.w != 1280 || p->win->frame.h != 960 ||
		p->total >= ACTION_MENU_MAX_ITEMS)
		return;
	enum MenuKind kind = RecognizeMenu(t, desc);
	if(kind == MENU_NONE)
		return;
	// The recognizer already checked the title script fingerprints.
	int steamTitle = kind == MENU_TITLE && Thread_OpcodeModule(t)->size == 5968;
	const SpriteButton_t* buttons = desc->groups[0].buttons;
	gMenuCount = 0;
	for(int i = 0; i < p->total; ++i)
	{
		if(!p->buttons[i].hasBitmap || (kind == MENU_GAMEPLAY && i == GAMEPLAY_EXIT))
			continue;
		/* The scripts can place an action ahead of an earlier index. Preserve their visual order. */
		int row = gMenuCount++;
		while(row > 0 && buttons[gMenuActions[row - 1]].y > buttons[i].y)
		{
			gMenuActions[row] = gMenuActions[row - 1];
			--row;
		}
		gMenuActions[row] = i;
		if(steamTitle && i == 5 && getenv("BGI_PREVIEW_PRESENTATION"))
			fprintf(stderr, "preview: steam extras menu\n");
	}
	if(!gMenuCount)
		return;
	if(kind == MENU_TITLE && !Bmp_Alloc(&gMenuButtons, MENU_WIDTH, gMenuCount * ROW_HEIGHT, PM_RGB32))
		return;
	if(kind == MENU_GAMEPLAY)
		MobilePad_CancelPending();
	gMenuPainted = 0;
	gMenuKind = kind;
	gMenuPanel = p;
	if(kind == MENU_GAMEPLAY)
		PaintUnavailableGameplayActions(p);
	gGameplayDetails = 1;
	gGameplayHoldRow = -1;
	gGameplayActivation = gGameplayPadItem = -1;
	gSteamTitle = steamTitle;
	gCoverReady = 0;
	Bmp_Free(&gSteamCoverLogo);
	gCoverPressed = gCoverFocus = gCoverActivation = -1;
	gCoverIdentity = PORTRAIT_COVER_TITLE_SERIAL | ((gCoverIdentity + 1) & 0x0fffffffu);
	if(kind == MENU_TITLE && MobilePad_IsActive())
	{
		int previous = gMenuActions[0] == TITLE_START ? gPadTitleReturn : gPadExtrasReturn;
		for(int row = 0; row < gMenuCount; ++row)
			if(gMenuActions[row] == previous && MenuRowEnabled(p, row))
				gCoverFocus = row;
	}
	gCoverPixels = PORTRAIT_COVER_TITLE_SERIAL | ((gCoverPixels + 1) & 0x0fffffffu);
}

void ActionMenu_Hide(const ButtonPanel_t* p)
{
	if(gMenuPanel != p)
		return;
	if(gMenuKind == MENU_GAMEPLAY)
		MobilePad_CancelPending();
	gMenuPanel = NULL;
	gGameplayHoldRow = -1;
	gGameplayActivation = gGameplayPadItem = -1;
	Bmp_Free(&gMenuButtons);
	gCoverPressed = gCoverFocus = gCoverActivation = -1;
	gCoverReady = 0;
}

void ActionMenu_QueuePadTitle(void)
{
	gPadTitleUntil = GetTicks() + 750;
}

void ActionMenu_UpdateHold(uint32_t now)
{
	if(gMenuKind == MENU_GAMEPLAY && gMenuPanel)
		PaintUnavailableGameplayActions(gMenuPanel);
	if(gPadTitleUntil)
	{
		if((int32_t)(gPadTitleUntil - now) <= 0 || !MobilePad_IsActive())
			gPadTitleUntil = 0;
		else if(ActionMenu_Pad(PAD_TITLE, 0))
			gPadTitleUntil = 0;
	}
	if(gGameplayActivation >= 0 && now - gGameplayActivationTime >= TITLE_ACTIVATION_MS)
	{
		ButtonPanel_t* p = gMenuPanel;
		int item = gGameplayActivation;
		gGameplayActivation = -1;
		if(PortraitPanel_Active(p))
		{
			p->clickX = gGameplayClickOffset[0];
			p->clickY = gGameplayClickOffset[1];
			PortraitPanel_Decide(p, item);
			PANEL_VT(p)->setFocus(p, -1, 0);
			Present_RequestFull();
		}
	}
	if(gGameplayHoldRow >= 0 && !gGameplayDetails && ActionMenu_NativeGameplay() &&
		gMenuPanel && gMenuPanel->focus == gGameplayHoldRow && now - gGameplayHoldTime >= GAMEPLAY_HOLD_MS)
	{
		SetGameplayDetails(1);
		TouchFeedback_Haptic(TOUCH_HAPTIC_HOLD);
	}
	int returning = SaveTransferLoad_WantsReturn();
	if(gMenuPanel && (returning || SaveTransferLoad_WantsOpen()) && SettingsPanel_LoadImportCanOpen() &&
		(gMenuKind == MENU_TITLE || gMenuKind == MENU_GAMEPLAY) && PortraitPanel_Active(gMenuPanel))
	{
		int item = returning ? (gMenuKind == MENU_TITLE ? 3 : 6) : 1;
		if(PortraitPanel_Decide(gMenuPanel, item))
		{
			if(returning)
				SaveTransferLoad_Returning();
			else
				SaveTransferLoad_Opening();
			Present_RequestFull();
		}
	}
	if(gMenuPanel && gMenuKind == MENU_TITLE)
		LaunchResume_Title(gMenuPanel, gSteamTitle);
	if(gCoverActivation >= 0 && now - gCoverActivationTime >= TITLE_ACTIVATION_MS)
	{
		int row = gCoverActivation;
		gCoverActivation = -1;
		Reading_TitleTransition(gMenuPanel, gMenuActions[row], PORTRAIT_COVER_TITLE_SERIAL, 0, &gCoverSheet);
		Present_RequestFull();
	}
	if(gCoverPressed >= 0 && gCoverPointerRow == gCoverPressed && now - gCoverPressTime >= TITLE_HOLD_MS)
	{
		if(!gCoverHoldHaptic)
		{
			gCoverHoldHaptic = 1;
			TouchFeedback_Haptic(TOUCH_HAPTIC_HOLD);
		}
		if(gCoverFocus < 0)
		{
			gCoverFocus = gCoverPressed;
			Present_RequestFull();
		}
	}
}

static int LocalizeTitleAction(Bmp_t* out, const Bmp_t* art, int action, uint32_t ink)
{
	static const char* const captions[] = {
		"はじめから", "ロード", "おまけ", "設定", "終了",
		"ＣＧ鑑賞", "シーン回想", "音楽鑑賞", NULL, "戻る", "天国の扉をノック"
	};
	if(!gMobileJapanese || (unsigned)action >= BGI_COUNTOF(captions) ||
		!captions[action] || art->bpp != 4 || art->w <= 2 * art->h)
		return 0;
	Bmp_t plate = {0};
	if(!Bmp_Alloc(&plate, art->w, art->h, art->mode))
		return 0;
	Bmp_CopyRect(&plate, art);
	/* Sample the unlettered right edge at each height. Keep the corner
	 * triangle and its outer border out of the cleared caption area. */
	int inset = plate.h / 8;
	for(int y = inset; y < plate.h - inset; ++y)
	{
		uint32_t* row = (uint32_t*)(plate.pixels + y * plate.pitch);
		int start = BGI_MAX(plate.h / 4, plate.h / 2 - y + 2);
		uint32_t shade = row[plate.w - 8];
		for(int x = start; x < plate.w - 8; ++x)
			row[x] = shade;
	}
	int painted = PortraitPanel_LocalizedButtonArt(out, &plate,
		(Rect_t){plate.h / 2, inset, plate.w - 12, plate.h - inset - 1},
		captions[action], PAD_UNBOUND, 0, ink);
	Bmp_Free(&plate);
	return painted;
}

static int PaintMenuButtons(const int32_t bitmaps[ACTION_MENU_MAX_ITEMS], int padRow)
{
	Bmp_Fill(&gMenuButtons, NULL, 0x001b2c3eu);
	for(int i = 0; i < gMenuCount; ++i)
	{
		MobileViewport_t area = {BUTTON_INSET, i * ROW_HEIGHT + 6, MENU_WIDTH - 2 * BUTTON_INSET, ROW_HEIGHT - 12};
		Bmp_t button;
		if(!BmpMgr_GetInfo(gPanelBmpMgr, &button, bitmaps[i]) || button.w <= 0 || button.h <= 0)
			return 0;
		MobileViewport_t fit = MobileViewport_Fit(button.w, button.h, area);
		if(!fit.width || !fit.height)
			return 0;
		const PanelButton_t* original = gMenuPanel->buttons[gMenuActions[i]].button;
		Bmp_t backdrop = gMenuPanel->win->frame;
		Rect_t bounds, source = {original->x, original->y, original->x + button.w - 1, original->y + button.h - 1};
		Rect_FromBmp(&bounds, &backdrop);
		if(!Rect_Clip(&source, &bounds))
			return 0;
		/* Keep contrast beneath the title's transparent labels. */
		Bmp_Crop(&backdrop, &source);
		if(!PortraitPanel_Stamp(&gMenuButtons, &backdrop, fit.x, fit.y, fit.width, fit.height))
			return 0;
		Bmp_t localized = {0};
		int translated = LocalizeTitleAction(&localized, &button, gMenuActions[i], 0x00ffffffu);
		int painted = PortraitPanel_Stamp(&gMenuButtons, translated ? &localized : &button,
			fit.x, fit.y, fit.width, fit.height);
		Bmp_Free(&localized);
		if(!painted)
			return 0;
		if(i == padRow)
			PortraitPanel_PadAura(&gMenuButtons, fit, gSteamTitle);
	}
	return 1;
}

/* Extract the edition's credit from its light main title. That supplies the
 * full lettering even when the current title has dark foliage behind it. */
static int PrepareCredit(const Bmp_t* frame)
{
	enum { PITCH = 1280 * 3, TOP = 922, ROWS = 26 };
	int left = gSteamTitle ? 894 : 932;
	uint8_t* rows = BGI_Alloc(PITCH * ROWS);
	uint8_t header[16];
	const char* asset = gSteamTitle ? "SGTitle990001" : "SGTitle990000";
	Bmp_t source = *frame;
	if(LoadFileRangeDecoded(header, "sysgrp.arc", asset, 0, sizeof header) == 0 &&
		header[0] == 0 && header[1] == 5 && header[2] == 192 && header[3] == 3 && header[4] == 24 &&
		LoadFileRangeDecoded(rows, "sysgrp.arc", asset, sizeof header + TOP * PITCH, PITCH * ROWS) == 0)
		source = (Bmp_t){rows + left * 3, PITCH, 1264 - left, ROWS, PM_RGB32, 3};
	else
	{
		const Rect_t region = {left, TOP, 1263, TOP + ROWS - 1};
		Bmp_Crop(&source, &region);
	}
	if(!Bmp_Alloc(&gCoverCredit, source.w, source.h, PM_ARGB32) ||
		!Bmp_Alloc(&gCoverCreditHalo, source.w, source.h, PM_ARGB32))
	{
		Bmp_Free(&gCoverCredit);
		Bmp_Free(&gCoverCreditHalo);
		BGI_Free(rows);
		return 0;
	}
	for(int y = 0; y < source.h; ++y)
	{
		uint32_t* dst = (uint32_t*)(gCoverCredit.pixels + y * gCoverCredit.pitch);
		for(int x = 0; x < source.w; ++x)
		{
			const uint8_t* pixel = source.pixels + y * source.pitch + x * source.bpp;
			const uint8_t* above = source.pixels + x * source.bpp;
			const uint8_t* below = source.pixels + (source.h - 1) * source.pitch + x * source.bpp;
			int contrast = 255;
			for(int c = 0; c < 3; ++c)
				contrast = BGI_MIN(contrast, BGI_MAX(above[c], below[c]) - pixel[c]);
			int alpha = BGI_MAX(0, BGI_MIN(255, (contrast - 24) * 2));
			dst[x] = (uint32_t)alpha << 24;
		}
	}
	BGI_Free(rows);
	/* Keep the original's light edge legible on the later cover artwork. */
	for(int y = 0; y < source.h; ++y)
	{
		uint32_t* dst = (uint32_t*)(gCoverCreditHalo.pixels + y * gCoverCreditHalo.pitch);
		for(int x = 0; x < source.w; ++x)
		{
			uint32_t alpha = 0;
			for(int dy = BGI_MAX(0, y - 1); dy <= BGI_MIN(source.h - 1, y + 1); ++dy)
			{
				const uint32_t* line = (const uint32_t*)(gCoverCredit.pixels + dy * gCoverCredit.pitch);
				for(int dx = BGI_MAX(0, x - 1); dx <= BGI_MIN(source.w - 1, x + 1); ++dx)
					alpha = BGI_MAX(alpha, line[dx] >> 24);
			}
			dst[x] = (alpha << 24) | 0x00ffffffu;
		}
	}
	return 1;
}

static void StampCredit(const Bmp_t* frame, MobileViewport_t safe, int landscape)
{
	if(!gCoverCredit.pixels && !PrepareCredit(frame))
		return;
	MobileViewport_t fit = MobileViewport_Fit(gCoverCredit.w, gCoverCredit.h,
		(MobileViewport_t){0, 0, safe.width * 48 / 100, 24});
	int right = safe.x + safe.width;
	int bottom = safe.y + safe.height;
	fit.x = right - fit.width - (landscape ? BGI_MAX(24, safe.width / 48) : 10);
	fit.y = bottom - fit.height - (landscape ? BGI_MAX(15, safe.height / 42) : 8);
	PortraitPanel_StampEdges(&gCoverSheet, &gCoverCreditHalo, fit);
	PortraitPanel_StampEdges(&gCoverSheet, &gCoverCredit, fit);
}

int ActionMenu_ExtractSteamTitleLogo(Bmp_t* logo, const Bmp_t* frame, Rect_t area)
{
	Bmp_t mark = *frame;
	Bmp_Crop(&mark, &area);
	if(!Bmp_Alloc(logo, mark.w, mark.h, PM_ARGB32))
		return 0;
	/* The Steam frames have a pale backdrop. Retain the original dark
	 * halftone and color, plus the light strokes next to the dark outline. */
	uint8_t* ink = BGI_Alloc((size_t)mark.w * mark.h);
	for(int y = 0; y < mark.h; ++y)
		for(int x = 0; x < mark.w; ++x)
		{
			const uint8_t* px = mark.pixels + y * mark.pitch + mark.bpp * x;
			int light = BGI_MIN(px[0], BGI_MIN(px[1], px[2]));
			ink[y * mark.w + x] = light < 134 || px[0] > px[2] + 71;
		}
	for(int y = 0; y < mark.h; ++y)
	{
		const uint8_t* src = mark.pixels + y * mark.pitch;
		uint32_t* dst = (uint32_t*)(logo->pixels + y * logo->pitch);
		for(int x = 0; x < mark.w; ++x)
		{
			int distance = 6;
			for(int dy = BGI_MAX(0, y - 5); dy <= BGI_MIN(y + 5, mark.h - 1) && distance; ++dy)
				for(int dx = BGI_MAX(0, x - 5); dx <= BGI_MIN(x + 5, mark.w - 1); ++dx)
					if(ink[dy * mark.w + dx])
						distance = BGI_MIN(distance, abs(x - dx) + abs(y - dy));
			int alpha = BGI_MIN(255, (6 - distance) * 62);
			const uint8_t* px = src + x * mark.bpp;
			dst[x] = (uint32_t)alpha << 24 | (uint32_t)px[2] << 16 | (uint32_t)px[1] << 8 | px[0];
		}
	}
	BGI_Free(ink);
	return 1;
}

int ActionMenu_SteamTitleLogo(Bmp_t* logo, int shortSubtitle)
{
	enum { WIDTH = 1280, TOP = 92, ROWS = 339, PITCH = WIDTH * 3 };
	const char* name = shortSubtitle ? "SGTitle990001" : "SGTitle990000";
	uint8_t header[16];
	if(LoadFileRangeDecoded(header, "sysgrp.arc", name, 0, sizeof header) ||
		header[0] || header[1] != 5 || header[2] != 192 || header[3] != 3 ||
		header[4] != 24 || header[5] || header[6] || header[7])
		return 0;
	uint8_t* pixels = BGI_Alloc(PITCH * ROWS);
	Bmp_t source = {pixels, PITCH, WIDTH, ROWS, PM_RGB32, 3};
	int ready = !LoadFileRangeDecoded(pixels, "sysgrp.arc", name, sizeof header + TOP * PITCH, PITCH * ROWS) &&
		ActionMenu_ExtractSteamTitleLogo(logo, &source, (Rect_t){140, 0, 1136, ROWS - 1});
	BGI_Free(pixels);
	return ready;
}

static void PaintBonusDetail(MobileViewport_t area)
{
	Bmp_t text = {0};
	if(PortraitPanel_RenderCaption(&text, "Times New Roman", 1, "Start the bonus route", 22,
		0x00ffffffu, 0x00162b36u))
	{
		Rect_t ink = {text.w, text.h, -1, -1};
		for(int y = 0; y < text.h; ++y)
		{
			const uint8_t* row = text.pixels + y * text.pitch;
			for(int x = 0; x < text.w; ++x)
				if(row[4 * x + 3])
				{
					ink.l = BGI_MIN(ink.l, x);
					ink.t = BGI_MIN(ink.t, y);
					ink.r = BGI_MAX(ink.r, x);
					ink.b = y;
				}
		}
		if(ink.r >= 0)
		{
			Bmp_t caption = text;
			Bmp_Crop(&caption, &ink);
			MobileViewport_t fit = MobileViewport_Fit(caption.w, caption.h, area);
			PortraitPanel_StampEdges(&gCoverSheet, &caption, fit);
		}
		Bmp_Free(&text);
	}
}

static int PaintCover(const Bmp_t* frame, const int32_t bitmaps[ACTION_MENU_MAX_ITEMS], int padRow)
{
	enum { PORTRAIT_WIDTH = 720, HEIGHT_LIMIT = 2340 };
	MobileViewport_t safe;
	int width = MobileViewport_LandscapeCanvas(gCoverOutput, gCoverSafe, &safe);
	int landscape = width > 0;
	int height = 960;
	if(!landscape)
	{
		width = PORTRAIT_WIDTH;
		height = BGI_MIN(HEIGHT_LIMIT, (int)((int64_t)width * gCoverOutput.height / gCoverOutput.width));
		safe = (MobileViewport_t){
			gCoverSafe.x * width / gCoverOutput.width, gCoverSafe.y * height / gCoverOutput.height,
			gCoverSafe.width * width / gCoverOutput.width, gCoverSafe.height * height / gCoverOutput.height};
	}
	if(gCoverSheet.w != width || gCoverSheet.h != height || !gCoverSheet.pixels)
	{
		Bmp_Free(&gCoverSheet);
		if(!Bmp_Alloc(&gCoverSheet, width, height, PM_RGB32))
			return 0;
	}
	if(gSteamTitle && !gSteamCoverLogo.pixels &&
		!ActionMenu_ExtractSteamTitleLogo(&gSteamCoverLogo, frame, (Rect_t){140, 92, 1136, 430}))
		return 0;
	if(!gSteamTitle && !gCoverLogo.pixels && !SettingsPanel_FvhdLogo(&gCoverLogo))
		return 0;
	if(safe.width <= 0 || safe.height <= 0)
		return 0;
	const uint8_t* sky = frame->pixels + 5 * frame->pitch + 5 * 4;
	int outdoor = !gSteamTitle && sky[0] > sky[2] + 38 && sky[1] > sky[2] + 28;
	int illustrated = !gSteamTitle && !outdoor;
	Rect_t domain = {0, gSteamTitle ? 431 : outdoor ? 327 : 280, 1279, 919};
	if(!landscape && !gSteamTitle && !outdoor)
		domain = (Rect_t){662, 0, 1279, 908};
	int sourceWidth = domain.r - domain.l + 1, sourceHeight = domain.b - domain.t + 1;
	MobileViewport_t crop = MobileViewport_AspectCrop(sourceWidth, sourceHeight, (MobileViewport_t){0, 0, width, height});
	const uint8_t* petal = frame->pixels + 635 * frame->pitch + 940 * 4;
	int lights = outdoor && petal[2] > 190 && petal[1] > 175 && petal[0] < 125;
	if(!landscape && !gSteamTitle)
	{
		int center = lights ? 950 : outdoor ? 640 : 851;
		crop.x = BGI_MAX(0, BGI_MIN(sourceWidth - crop.width, center - domain.l - crop.width / 2));
	}
	Bmp_t cover = *frame;
	int cx = domain.l + crop.x, cy = domain.t + crop.y;
	Bmp_Crop(&cover, &(Rect_t){cx, cy, cx + crop.width - 1, cy + crop.height - 1});
	/* The authored cover is opaque. An alpha blit into the reused sheet
	 * leaves a trace of the prior button art even at full coverage. */
	cover.mode = PM_RGB32;
	if(!PortraitPanel_Stamp(&gCoverSheet, &cover, 0, 0, width, height))
		return 0;

	int maxLogoWidth = safe.width * (landscape ? (gSteamTitle ? 76 : 66) :
		(gSteamTitle ? 99 : 96)) / 100;
	int maxLogoHeight = safe.height * (landscape ? (gSteamTitle ? 46 : 43) : 30) / 100;
	int layoutRows = landscape ? BGI_MAX(1, gMenuCount) : BGI_MAX(gMenuCount, gSteamTitle ? 5 : 6);
	int gap = safe.height / (landscape ? 40 : 34);
	if(illustrated)
		gap += safe.height / (landscape ? 45 : 27);
	int margin = safe.height / (landscape ? 34 : 16);
	if(landscape)
		maxLogoHeight = BGI_MIN(maxLogoHeight,
			BGI_MAX(safe.height / 3, safe.height - 2 * margin - gap - layoutRows * 102));
	const Bmp_t* mark = gSteamTitle ? &gSteamCoverLogo : &gCoverLogo;
	MobileViewport_t logo = MobileViewport_Fit(mark->w, mark->h,
		(MobileViewport_t){0, 0, maxLogoWidth, maxLogoHeight});
	int rowHeight = BGI_MIN(landscape ? 114 : 94,
		(safe.height - 2 * margin - logo.height - gap) / layoutRows);
	if(rowHeight < 10)
		return 0;
	logo.x = safe.x + (safe.width - logo.width) / 2;
	if(outdoor)
	{
		int first = mark->w, last = -1;
		for(int y = 0; y < mark->h; ++y)
		{
			const uint8_t* alpha = mark->pixels + y * mark->pitch + 3;
			for(int x = 0; x < mark->w; ++x)
				if(alpha[x * 4] >= 160)
				{
					first = BGI_MIN(first, x);
					last = BGI_MAX(last, x);
				}
		}
		if(last >= first)
			logo.x += (mark->w - first - last - 1) * logo.width / (2 * mark->w);
	}
	/* Use the same start for the smaller Extras menu and the main title. */
	logo.y = safe.y + (safe.height - logo.height - gap - layoutRows * rowHeight) / 2;
	PortraitPanel_StampEdges(&gCoverSheet, mark, logo);

	int menuWidth = landscape ? BGI_MIN(830, safe.width * 53 / 100) :
		safe.width * (gSteamTitle ? 85 : 80) / 100;
	int left = illustrated ? logo.x + safe.width / 32 : safe.x + (safe.width - menuWidth) / 2;
	left = BGI_MIN(left, safe.x + safe.width - menuWidth);
	int top = logo.y + logo.height + gap;
	int faceHeight = rowHeight * 7 / 8;
	int entries = rowHeight * gMenuCount, faceTop = (rowHeight - faceHeight) / 2;
	gCoverMenu = (MobileViewport_t){left, top, menuWidth, entries};
	for(int i = 0; i < gMenuCount; ++i)
	{
		enum { FVHD_BONUS = 10 };
		const PanelButton_t* authored = gMenuPanel->buttons[gMenuActions[i]].button;
		int detail = !gSteamTitle && !gMobileJapanese && gMenuActions[i] == FVHD_BONUS &&
			i == gCoverFocus && gCoverActivation < 0 && bitmaps[i] == authored->bmpFocus;
		Bmp_t button;
		if(!BmpMgr_GetInfo(gPanelBmpMgr, &button, detail ? authored->bmpNormal : bitmaps[i]))
			return 0;
		int y = gCoverMenu.y + i * rowHeight;
		MobileViewport_t fit = MobileViewport_Fit(button.w, button.h,
			(MobileViewport_t){left, y + faceTop, gCoverMenu.width, faceHeight});
		if(illustrated)
			fit.x = left;
		if(outdoor && fit.width > 2 && fit.height > 2)
		{
			/* Tint just inside the authored rectangular rim. The original
			 * background stays visible between the buttons. */
			Bmp_t underlay = gCoverSheet;
			Bmp_Crop(&underlay, &(Rect_t){fit.x + 1, fit.y + 1,
				fit.x + fit.width - 2, fit.y + fit.height - 2});
			Blit_Dim(&underlay, &underlay, 60);
		}
		Bmp_t localized = {0};
		int translated = LocalizeTitleAction(&localized, &button, gMenuActions[i],
			illustrated ? FVHD_BUTTON_INK : 0x00ffffffu);
		int painted = PortraitPanel_StampEdges(&gCoverSheet, translated ? &localized : &button, fit);
		Bmp_Free(&localized);
		if(!painted)
			return 0;
		if(i == padRow)
			PortraitPanel_PadAura(&gCoverSheet, fit, gSteamTitle);
		if(detail)
		{
			if(!MobilePad_IsActive())
			{
				Bmp_t highlight = gCoverSheet;
				Bmp_Crop(&highlight, &(Rect_t){fit.x, fit.y, fit.x + fit.width - 1, fit.y + fit.height - 1});
				Blit_Tint(&highlight, &highlight, 0x006d95b3u, 60);
			}
			int height = fit.height / 4;
			PaintBonusDetail((MobileViewport_t){fit.x, fit.y + fit.height - height - 1, fit.width, height});
		}
	}
	StampCredit(frame, safe, landscape);
	return 1;
}

const Bmp_t* ActionMenu_Bitmap(uint32_t* serial, DispObj_t** window, uint32_t* menuSerial)
{
	ButtonPanel_t* p = gMenuPanel;
	int cover = gMenuKind == MENU_TITLE && gCoverOutput.width > 0 && gCoverOutput.height > 0;
	if(gMenuKind != MENU_TITLE || !PortraitPanel_Active(p) || !p->win->frameVisible)
		return NULL;
	int32_t bitmaps[ACTION_MENU_MAX_ITEMS];
	for(int row = 0; row < gMenuCount; ++row)
	{
		int item = gMenuActions[row];
		if(!PANEL_VT(p)->getBitmap(p, &bitmaps[row], 0, item,
			cover ? row == gCoverFocus : p->focus == item, !cover || row != gCoverFocus))
			return NULL;
		else if(cover && (row == gCoverActivation ||
			(MobilePad_ConfirmHeld() && row == gCoverFocus)))
		{
			const PanelButton_t* authored = p->buttons[item].button;
			if(authored->bmpSelected >= 0)
				bitmaps[row] = authored->bmpSelected;
		}
	}
	size_t size = (size_t)gMenuCount * sizeof *bitmaps;
	int padRow = MobilePad_IsActive() && gCoverActivation < 0 ?
		cover ? gCoverFocus : p->focus : -1;
	if(!cover && padRow >= 0)
	{
		int item = padRow;
		padRow = 0;
		for(int row = 0; row < gMenuCount; ++row)
			if(gMenuActions[row] == item)
				padRow = row;
	}
	int padStyle = padRow + 1 + (MobilePad_ConfirmHeld() ? ACTION_MENU_MAX_ITEMS : 0);
	if(cover)
	{
		const Bmp_t* frame = &p->win->frame;
		if(!gCoverReady || gTitlePadStyle != padStyle || gCoverFrame != frame->pixels ||
			memcmp(gMenuBitmaps, bitmaps, size) != 0)
		{
			if(!PaintCover(frame, bitmaps, padRow))
				return NULL;
			memcpy(gMenuBitmaps, bitmaps, size);
			gCoverFrame = frame->pixels;
			gCoverReady = 1;
			gTitlePadStyle = padStyle;
			gMenuPainted = 0;
			gCoverPixels = PORTRAIT_COVER_TITLE_SERIAL | ((gCoverPixels + 1) & 0x0fffffffu);
		}
		*serial = gCoverPixels;
		*menuSerial = gCoverIdentity;
		*window = &p->win->obj;
		return &gCoverSheet;
	}
	if(!gMenuPainted || gTitlePadStyle != padStyle || memcmp(gMenuBitmaps, bitmaps, size) != 0)
	{
		gMenuPainted = 0;
		if(!PaintMenuButtons(bitmaps, padRow))
			return NULL;
		memcpy(gMenuBitmaps, bitmaps, size);
		gTitlePadStyle = padStyle;
		gMenuPainted = 1;
		gMenuSerial = PORTRAIT_TITLE_SERIAL | ((gMenuSerial + 1) & 0x1fffffffu);
	}
	*serial = gMenuSerial;
	*menuSerial = gMenuSerial;
	*window = &p->win->obj;
	return &gMenuButtons;
}

const Bmp_t* ActionMenu_Frame(const DispObj_t* window)
{
	/* The title's frame contains its artwork. The native gameplay window
	 * already includes its own dim layer. */
	if(gMenuKind == MENU_TITLE && gMenuPanel && window == &gMenuPanel->win->obj)
		return &gMenuPanel->win->frame;
	return NULL;
}

void ActionMenu_Tap(uint32_t serial, int x, int y)
{
	if(PortraitPanel_IsCoverTitle(serial))
	{
		ActionMenu_Pointer(serial, CONFIG_POINTER_DOWN, x, y);
		ActionMenu_Pointer(serial, CONFIG_POINTER_UP, x, y);
		return;
	}
	if(serial != gMenuSerial || (unsigned)x >= 65536 || (unsigned)y >= 65536 ||
		!gMenuPainted || !PortraitPanel_Active(gMenuPanel))
		return;
	int item = y * gMenuCount / 65536;
	if(MenuRowEnabled(gMenuPanel, item))
		PortraitPanel_Decide(gMenuPanel, gMenuActions[item]);
}

int ActionMenu_Items(uint32_t serial, int items[ACTION_MENU_MAX_ITEMS])
{
	int cover = serial == gCoverIdentity && gCoverReady;
	if(!gMenuPanel || (!cover && (!gMenuPainted || serial != gMenuSerial)))
		return 0;
	memcpy(items, gMenuActions, (size_t)gMenuCount * sizeof *items);
	return gMenuCount;
}

MobileViewport_t ActionMenu_HitArea(uint32_t serial, MobileViewport_t panel)
{
	if(serial != gCoverIdentity || !gCoverSheet.pixels || !gCoverMenu.height)
		return panel;
	return (MobileViewport_t){
		panel.x + gCoverMenu.x * panel.width / gCoverSheet.w,
		panel.y + gCoverMenu.y * panel.height / gCoverSheet.h,
		gCoverMenu.width * panel.width / gCoverSheet.w,
		gCoverMenu.height * panel.height / gCoverSheet.h
	};
}

int ActionMenu_Pointer(uint32_t serial, int phase, int x, int y)
{
	if(serial != gCoverIdentity || !gCoverReady || !PortraitPanel_Active(gMenuPanel))
		return 0;
	if(gCoverActivation >= 0)
		return 1;
	int row = -1;
	if((unsigned)x < 65536 && (unsigned)y < 65536)
	{
		x = x * gCoverSheet.w / 65536 - gCoverMenu.x;
		y = y * gCoverSheet.h / 65536 - gCoverMenu.y;
		if(x >= 0 && x < gCoverMenu.width && y >= 0 && y < gCoverMenu.height)
			row = y * gMenuCount / gCoverMenu.height;
	}
	if(!MenuRowEnabled(gMenuPanel, row))
		row = -1;
	gCoverPointerRow = row;
	if(phase == CONFIG_POINTER_DOWN)
	{
		gCoverPressed = row;
		gCoverHoldHaptic = 0;
		gCoverPressTime = GetTicks();
		Present_RequestFull();
	}
	int pressed = row >= 0 && row == gCoverPressed;
	int activate = phase == CONFIG_POINTER_UP && pressed;
	if(phase == CONFIG_POINTER_UP || phase == CONFIG_POINTER_CANCEL)
		gCoverPressed = -1;
	int focus = (phase == CONFIG_POINTER_HOVER ||
		(pressed && GetTicks() - gCoverPressTime >= TITLE_HOLD_MS)) &&
		phase != CONFIG_POINTER_UP && phase != CONFIG_POINTER_CANCEL ? row : -1;
	if(focus != gCoverFocus)
	{
		gCoverFocus = focus;
		Present_RequestFull();
	}
	if(activate)
	{
		int item = gMenuActions[row];
		uint32_t destination = item == 1 ? PORTRAIT_SAVE_SERIAL : item == 3 ? PORTRAIT_SETTINGS_SERIAL :
			(item == 2 || item == TITLE_RETURN) ? PORTRAIT_COVER_TITLE_SERIAL : 0;
		if(gMenuActions[0] == 5 && item >= 5 && item <= 7)
			destination = EXTRAS_PANEL_SERIAL;
		if(!destination)
		{
			gCoverActivation = row;
			gCoverActivationTime = GetTicks();
			Present_RequestFull();
			return 1;
		}
		const PanelButton_t* authored = gMenuPanel->buttons[item].button;
		if(authored->bmpSelected >= 0)
		{
			/* Preserve the authored activation sprite without its hover detail. */
			int32_t bitmaps[ACTION_MENU_MAX_ITEMS];
			memcpy(bitmaps, gMenuBitmaps, (size_t)gMenuCount * sizeof *bitmaps);
			bitmaps[row] = authored->bmpSelected;
			if(PaintCover(&gMenuPanel->win->frame, bitmaps, -1))
			{
				gTitlePadStyle = 0;
				memcpy(gMenuBitmaps, bitmaps, (size_t)gMenuCount * sizeof *bitmaps);
				gCoverPixels = PORTRAIT_COVER_TITLE_SERIAL | ((gCoverPixels + 1) & 0x0fffffffu);
			}
		}
		Reading_TitleTransition(gMenuPanel, item, PORTRAIT_COVER_TITLE_SERIAL, destination, &gCoverSheet);
	}
	return 1;
}

void ActionMenu_ClearPadFocus(void)
{
	gPadTitleReturn = gPadExtrasReturn = -1;
	gPadTitleUntil = 0;
	if(gMenuKind == MENU_TITLE && gMenuPanel)
	{
		gCoverPressed = gCoverPointerRow = gCoverFocus = -1;
		/* Keep the current hit map valid for the first touch in this frame. */
		gTitlePadStyle = -1;
		Present_RequestFull();
	}
	else if(gMenuKind == MENU_GAMEPLAY && PortraitPanel_Active(gMenuPanel))
	{
		gGameplayPadItem = -1;
		PANEL_VT(gMenuPanel)->setFocus(gMenuPanel, -1, 0);
		Present_RequestFull();
	}
}

int ActionMenu_Pad(MobilePadAction_t action, uint32_t scope)
{
	ButtonPanel_t* panel = gMenuPanel;
	if(!PortraitPanel_Active(panel) || !Panel_Allowed())
		return 0;
	int shift = action == PAD_MOVE_UP ? -1 : action == PAD_MOVE_DOWN ? 1 : 0;
	if(gMenuKind == MENU_TITLE && scope == gCoverIdentity && gCoverReady)
	{
		if(gCoverActivation >= 0)
			return 1;
		int row = -1;
		if(shift)
			gCoverFocus = NextMenuPadRow(panel, gCoverFocus, shift);
		else if(action == PAD_BACK)
		{
			int focused = MenuRowEnabled(panel, gCoverFocus);
			gCoverFocus = -1;
			if(gMenuActions[0] == TITLE_START)
				gPadTitleReturn = -1;
			else if(!focused)
			{
				gPadExtrasReturn = -1;
				for(int i = 0; i < gMenuCount; ++i)
					if(gMenuActions[i] == TITLE_RETURN && MenuRowEnabled(panel, i))
					{
						row = i;
						break;
					}
			}
		}
		else if(action == PAD_CONFIRM)
		{
			if(!MenuRowEnabled(panel, gCoverFocus))
				gCoverFocus = NextMenuPadRow(panel, -1, 1);
			else
			{
				row = gCoverFocus;
				if(gMenuActions[0] == TITLE_START)
					gPadTitleReturn = gMenuActions[row];
				else
					gPadExtrasReturn = gMenuActions[row] == TITLE_RETURN ? -1 : gMenuActions[row];
			}
		}
		else
			return 1;
		if(row >= 0)
		{
			int x = (gCoverMenu.x + gCoverMenu.width / 2) * 65536 / gCoverSheet.w;
			int y = (gCoverMenu.y + (2 * row + 1) * gCoverMenu.height / (2 * gMenuCount)) * 65536 / gCoverSheet.h;
			ActionMenu_Tap(gCoverIdentity, x, y);
		}
		Present_RequestFull();
		return 1;
	}
	if(gMenuKind != MENU_GAMEPLAY || ActionMenu_GameplayWindow() != &panel->win->obj)
		return 0;
	if(gGameplayActivation >= 0 || gGameplayDismissRequested)
		return 1;
	if(action == PAD_BACK || action == PAD_PAUSE)
	{
		ActionMenu_DismissGameplay();
		return 1;
	}
	int hadFocus = MenuItemEnabled(panel, gGameplayPadItem);
	int item = ActionMenu_GameplayFocus(panel, -1);
	if(shift)
	{
		gGameplayPadItem = hadFocus ? NextGameplayPadItem(panel, item, shift) : item;
		PANEL_VT(panel)->setFocus(panel, gGameplayPadItem, 0);
		if(getenv("BGI_PREVIEW_PRESENTATION"))
			fprintf(stderr, "mobile: pause focus item=%d\n", gGameplayPadItem);
		Present_RequestFull();
	}
	else if(action == PAD_CONFIRM || action == PAD_TITLE)
	{
		if(action == PAD_CONFIRM && !hadFocus)
		{
			Present_RequestFull();
			return 1;
		}
		if(action == PAD_TITLE)
			item = GAMEPLAY_TITLE;
		if(MenuItemEnabled(panel, item))
		{
			Rect_t rect;
			DispObj_ScreenRect(panel->buttons[item].virt, &rect);
			gGameplayClickOffset[0] = (rect.r - rect.l + 1) / 2;
			gGameplayClickOffset[1] = (rect.b - rect.t + 1) / 2;
			ActivateGameplayItem(panel, item);
		}
	}
	return 1;
}
