/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/display.h"
#include "bgi/engine.h"
#include "bgi/gfx/bmpmgr.h"
#include "bgi/gfx/portrait_panel.h"
#include "bgi/gfx/window.h"
#include "bgi/mobile_viewport.h"
#include "bgi/gfx/reading.h"
#include "bgi/panel.h"
#include "bgi/vm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	WIDTH = 760, HEIGHT = 1000, HEADER_H = 92, ROW_H = 88, FOOT_Y = 892,
	SHORTCUTS = 9, KEYS = 86, BACK = SHORTCUTS + KEYS, DEFAULTS = BACK + 1,
	FIRST_TAB = DEFAULTS + 1, CONTROLS = FIRST_TAB + 2,
	COLUMNS = 7, GRID_ROWS = 7, PER_PAGE = COLUMNS * GRID_ROWS,
	TAB_Y = 184, GRID_Y = 258, KEY_H = 90, TYPE_SIZE = 36
};
enum { SHEET = 0x00484f54u, EDGE = 0x00a0bbc5u, FACE = 0x00576369u, INK = 0x00f7f6eeu };

static ButtonPanel_t* gPanel;
static Bmp_t gSheet, gGlyph;
static FontRaster_t* gFont;
static int gShortcut, gKeys[KEYS], gCount, gPage, gDrawnPage, gDrawnFocus, gDrawnPressed, gDirty;
static int gPadFocus = -1, gOverviewFocus = -1;
static uint32_t gSerial = PORTRAIT_KEY_CONFIG_SERIAL, gPaintSerial = PORTRAIT_KEY_CONFIG_SERIAL;
static const MobileViewport_t leftCell = {22, FOOT_Y + 18, 328, 70};
static const MobileViewport_t rightCell = {410, FOOT_Y + 18, 328, 70};

void KeyConfigPanel_Start(const Thread_t* t, ButtonPanel_t* p)
{
	if((!gMobileReading && !gMobileJapanese) || gPanel || !p->modal || p->groupCount != 3 ||
		p->groups[0].count != SHORTCUTS || p->groups[1].count != KEYS ||
		p->groups[2].count != 2 || p->total != DEFAULTS + 1 ||
		p->win->frame.w != 1280 || p->win->frame.h != 960 || !p->win->frame.pixels)
		return;
	const ModuleNode_t* module = Thread_OpcodeModule(t);
	if(!module || strcmp(module->name, "keycnfgwnd._bp") != 0 ||
		t->opIP - module->base != 0x2a6)
		return;
	gFont = FontRaster_New();
	if(FontRaster_Init(gFont, "serif", TYPE_SIZE, 98, 0, 0, 96) ||
		!Bmp_Alloc(&gGlyph, gFont->cellW, TYPE_SIZE, PM_ARGB32) ||
		!Bmp_Alloc(&gSheet, WIDTH, HEIGHT, PM_RGB32))
	{
		FontRaster_Delete(gFont);
		Bmp_Free(&gGlyph);
		return;
	}
	gShortcut = -1;
	/* The original script disables the row that is waiting for a key. */
	for(int i = 0; i < SHORTCUTS; ++i)
		if(p->buttons[i].hasBitmap && !p->buttons[i].button->enabled)
			gShortcut = i;
	gCount = 0;
	for(int i = SHORTCUTS; i < BACK; ++i)
		if(p->buttons[i].hasBitmap && p->buttons[i].button->enabled)
			gKeys[gCount++] = i;
	gDrawnPage = -1;
	gPage = 0;
	gPadFocus = gShortcut < 0 ? gOverviewFocus : -1;
	if(gShortcut < 0)
		gOverviewFocus = -1;
	gPanel = p;
}

void KeyConfigPanel_Hide(const ButtonPanel_t* p)
{
	if(gPanel != p)
		return;
	gPadFocus = -1;
	gPanel = NULL;
	FontRaster_Delete(gFont);
	Bmp_Free(&gSheet);
	Bmp_Free(&gGlyph);
}

void KeyConfigPanel_Invalidate(const ButtonPanel_t* p)
{
	if(p == gPanel)
		gDirty = 1;
}

static int Contains(MobileViewport_t box, int x, int y)
{
	return x >= box.x && x < box.x + box.width && y >= box.y && y < box.y + box.height;
}

static void Fill(MobileViewport_t box, uint32_t color)
{
	const Rect_t rect = {box.x, box.y, box.x + box.width - 1, box.y + box.height - 1};
	Bmp_Fill(&gSheet, &rect, color);
}

static void Stamp(const Bmp_t* src, MobileViewport_t box)
{
	MobileViewport_t fit = MobileViewport_Fit(src->w, src->h, box);
	if(fit.width > 0 && fit.height > 0)
		PortraitPanel_Stamp(&gSheet, src, fit.x, fit.y, fit.width, fit.height);
}

static int Available(int index)
{
	return gPanel->buttons[index].hasBitmap && gPanel->buttons[index].button->enabled;
}

static MobileViewport_t TabCell(int page)
{
	return (MobileViewport_t){page * (WIDTH / 2) + 20, TAB_Y, WIDTH / 2 - 40, 56};
}

static MobileViewport_t KeyCell(int index)
{
	int cellWidth = WIDTH / COLUMNS;
	return (MobileViewport_t){index % COLUMNS * cellWidth + 5,
		GRID_Y + index / COLUMNS * KEY_H + 6, cellWidth - 10, KEY_H - 12};
}

static MobileViewport_t BackCell(void)
{
	return Reading_LeftHandControls() ? leftCell : rightCell;
}

static MobileViewport_t DefaultsCell(void)
{
	return Reading_LeftHandControls() ? rightCell : leftCell;
}

/* Build the navigation map from the same cells drawn by the shortcut
 * list and keyboard. Hidden keys and disabled rows have no focus target. */
static void ControlCells(MobileViewport_t cells[CONTROLS])
{
	memset(cells, 0, CONTROLS * sizeof *cells);
	if(gShortcut < 0)
	{
		for(int row = 0; row < SHORTCUTS; ++row)
			if(Available(row))
				cells[row] = (MobileViewport_t){18, HEADER_H + row * ROW_H + 5, WIDTH - 36, ROW_H - 10};
		if(Available(DEFAULTS))
			cells[DEFAULTS] = DefaultsCell();
	}
	else
	{
		for(int key = 0; key < PER_PAGE && gPage * PER_PAGE + key < gCount; ++key)
		{
			int button = gKeys[gPage * PER_PAGE + key];
			if(Available(button))
				cells[button] = KeyCell(key);
		}
		if(gCount > PER_PAGE)
			for(int page = 0; page < 2; ++page)
				cells[FIRST_TAB + page] = TabCell(page);
	}
	if(gShortcut >= 0 || Available(BACK))
		cells[BACK] = BackCell();
}

static int PadFocus(const MobileViewport_t cells[CONTROLS])
{
	if(gPadFocus >= 0 && cells[gPadFocus].width)
		return gPadFocus;
	if(gPanel->focus >= 0 && gPanel->focus < CONTROLS && cells[gPanel->focus].width)
		return gPanel->focus;
	return MobilePad_NextRect(cells, CONTROLS, -1, PAD_MOVE_DOWN);
}

static void Button(int index, MobileViewport_t box, int focus, int pressed)
{
	ButtonPanel_t* p = gPanel;
	const PanelInfo_t* info = &p->buttons[index];
	int32_t id;
	Bmp_t bmp;
	if(info->hasBitmap && PANEL_VT(p)->getBitmap(p, &id, info->group, info->index,
			focus == index || pressed == index, 1))
	{
		if(pressed == index && info->button->bmpSelected >= 0)
			id = info->button->bmpSelected;
		if(BmpMgr_GetInfo(gPanelBmpMgr, &bmp, id))
		{
			Bmp_t localized = {0};
			const char* label = index == BACK ? "戻る" : index == DEFAULTS ? "初期化" : NULL;
			int binding = index == BACK ? MobilePad_GetBinding(PAD_BACK) : PAD_UNBOUND;
			int translated = PortraitPanel_LocalizedButtonArt(&localized, &bmp,
				(Rect_t){20, 5, bmp.w - 20, bmp.h - 6}, label, binding, 1, FVHD_BUTTON_INK);
			Stamp(translated ? &localized : &bmp, box);
			Bmp_Free(&localized);
		}
	}
}

static void OriginalLabel(int index, MobileViewport_t box)
{
	Bmp_t frame = gPanel->win->frame;
	int y = 126 + index * 48;
	const Rect_t source = {164, y, 635, y + 45};
	Bmp_Crop(&frame, &source);
	Stamp(&frame, box);
}

static void Overview(int focus, int pressed)
{
	for(int i = 0; i < SHORTCUTS; ++i)
	{
		int y = HEADER_H + i * ROW_H;
		Fill((MobileViewport_t){16, y + ROW_H - 2, WIDTH - 32, 1}, EDGE);
		OriginalLabel(i, (MobileViewport_t){18, y + 5, 394, ROW_H - 10});
		Button(i, (MobileViewport_t){414, y + 5, 330, ROW_H - 10}, focus, pressed);
	}
	Button(BACK, BackCell(), focus, pressed);
	Button(DEFAULTS, DefaultsCell(), focus, pressed);
}

static void Picker(int focus, int pressed)
{
	OriginalLabel(gShortcut, (MobileViewport_t){54, HEADER_H + 4, WIDTH - 108, 72});
	for(int i = 0; gCount > PER_PAGE && i < 2; ++i)
	{
		MobileViewport_t cell = TabCell(i);
		const Rect_t label = {cell.x, cell.y, cell.x + cell.width - 1, cell.y + cell.height - 1};
		static const MobileLabel_t labels[] = {{"Page 1", "1ページ"}, {"Page 2", "2ページ"}};
		char sjis[32];
		const char* title = MobileLabel_Text(labels[i], sjis, sizeof sjis);
		int highlighted = focus == FIRST_TAB + i, down = pressed == FIRST_TAB + i;
		Fill(cell, highlighted || down ? EDGE : i == gPage ? FACE : SHEET);
		PortraitPanel_Label(&gSheet, gFont, &gGlyph, title, &label, 18, highlighted || down ? SHEET : INK);
		if(down)
			Fill((MobileViewport_t){cell.x, cell.y + cell.height - 4, cell.width, 4}, FACE);
	}
	for(int i = 0; i < PER_PAGE && gPage * PER_PAGE + i < gCount; ++i)
		Button(gKeys[gPage * PER_PAGE + i], KeyCell(i), focus, pressed);
	Button(BACK, BackCell(), focus, pressed);
}

const Bmp_t* KeyConfigPanel_Bitmap(uint32_t* serial, uint32_t* menuSerial)
{
	if(!PortraitPanel_Active(gPanel))
		return NULL;
	int pageChanged = gDrawnPage != gPage;
	int focus = gPanel->focus, pressed = -1;
	if(MobilePad_IsActive())
	{
		MobileViewport_t cells[CONTROLS];
		ControlCells(cells);
		focus = PadFocus(cells);
		pressed = cells[BACK].width && MobilePad_ActionHeld(PAD_BACK) ? BACK :
			MobilePad_ConfirmHeld() ? focus : -1;
	}
	if(pageChanged || gDirty || gDrawnFocus != focus || gDrawnPressed != pressed)
	{
		Bmp_Fill(&gSheet, NULL, SHEET);
		/* FVHD's original footer art is transparent with black lettering. */
		Fill((MobileViewport_t){0, FOOT_Y, WIDTH, HEIGHT - FOOT_Y}, EDGE);
		Bmp_t frame = gPanel->win->frame;
		const Rect_t head = {0, 24, 1279, 119};
		Bmp_Crop(&frame, &head);
		Stamp(&frame, (MobileViewport_t){0, 0, WIDTH, HEADER_H - 7});
		if(gShortcut < 0)
			Overview(focus, pressed);
		else
			Picker(focus, pressed);
		gDrawnFocus = focus;
		gDrawnPressed = pressed;
		gDrawnPage = gPage;
		gDirty = 0;
		gPaintSerial = PORTRAIT_KEY_CONFIG_SERIAL | ((gPaintSerial + 1) & 0x1fffffffu);
		if(pageChanged)
			gSerial = PORTRAIT_KEY_CONFIG_SERIAL | ((gSerial + 1) & 0x1fffffffu);
		if(pageChanged && getenv("BGI_PREVIEW_PRESENTATION"))
			fprintf(stderr, "mobile: portrait key config shortcut=%d page=%d\n", gShortcut, gPage + 1);
	}
	*serial = gPaintSerial;
	*menuSerial = gSerial;
	return &gSheet;
}

static void ChooseControl(int focus)
{
	if(focus < 0)
		return;
	if(focus >= FIRST_TAB)
	{
		gPage = focus - FIRST_TAB;
		Present_RequestFull();
		return;
	}
	int button = focus == BACK && gShortcut >= 0 ? -1 : focus;
	int remember = focus < SHORTCUTS && gShortcut < 0 && MobilePad_IsActive();
	if(PortraitPanel_Decide(gPanel, button) && remember)
		gOverviewFocus = focus;
}

void KeyConfigPanel_ClearPadFocus(void)
{
	gPadFocus = gOverviewFocus = -1;
}

void KeyConfigPanel_Pad(MobilePadAction_t action)
{
	if(!PortraitPanel_Active(gPanel))
		return;
	if(action == PAD_BACK)
	{
		ChooseControl(BACK);
		return;
	}
	MobileViewport_t cells[CONTROLS];
	ControlCells(cells);
	int focus = PadFocus(cells);
	if(action == PAD_CONFIRM)
		ChooseControl(focus);
	else if(action >= PAD_MOVE_UP && action <= PAD_MOVE_RIGHT)
	{
		gPadFocus = MobilePad_NextRect(cells, CONTROLS, focus, action);
		if(gPadFocus != focus)
			Present_RequestFull();
	}
	else if(gShortcut >= 0 && gCount > PER_PAGE &&
		(action == PAD_PREVIOUS_PAGE || action == PAD_NEXT_PAGE))
	{
		gPadFocus = FIRST_TAB + (action == PAD_NEXT_PAGE);
		ChooseControl(gPadFocus);
	}
}

void KeyConfigPanel_Tap(uint32_t serial, int x, int y)
{
	if((unsigned)x >= 65536 || (unsigned)y >= 65536 ||
		serial != gSerial || !PortraitPanel_Active(gPanel) || gDrawnPage != gPage)
		return;
	x = x * WIDTH / 65536;
	y = y * HEIGHT / 65536;
	if(Contains(BackCell(), x, y))
	{
		/* The native cancel event backs out of a pending assignment. */
		ChooseControl(BACK);
	}
	else if(gShortcut < 0 && Contains(DefaultsCell(), x, y))
		ChooseControl(DEFAULTS);
	else if(gShortcut < 0 && y >= HEADER_H && y < HEADER_H + SHORTCUTS * ROW_H)
		ChooseControl((y - HEADER_H) / ROW_H);
	else if(gShortcut >= 0 && y >= TAB_Y && y < GRID_Y && gCount > PER_PAGE)
		ChooseControl(FIRST_TAB + (x >= WIDTH / 2));
	else if(gShortcut >= 0 && y >= GRID_Y && y < GRID_Y + GRID_ROWS * KEY_H)
	{
		int column = x * COLUMNS / WIDTH;
		int key = gPage * PER_PAGE + (y - GRID_Y) / KEY_H * COLUMNS + column;
		if(key < gCount)
			ChooseControl(gKeys[key]);
	}
}
