/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BGI_GFX_HUD_LAYOUT_H_
#define BGI_GFX_HUD_LAYOUT_H_

#include "bgi/gfx/bitmap.h"
#include "bgi/mobile_pad.h"

struct Window;
struct ReadingPrefs;

void HudLayout_Load(void);
void HudLayout_Reset(void);
int HudLayout_Custom(int portrait);
int HudLayout_Source(MobileViewport_t source);
MobileViewport_t HudLayout_Canvas(MobileViewport_t area, int portrait);
int HudLayout_GameLayout(ReadingLayout_t* layout, MobileViewport_t safe, MobileViewport_t source, int gap);
const Bmp_t* HudLayout_Compose(const struct Window* window, const Bmp_t* body, const Bmp_t* dock,
	int steam, int portrait, int separateInk, MobileViewport_t* source);
const Bmp_t* HudLayout_ComposeChoices(const Bmp_t* choices, const Bmp_t* dock,
	int steam, int portrait, int scripted, MobileViewport_t* source, MobileViewport_t* hit);
int HudLayout_SampleDue(int portrait);
void HudLayout_Sample(const Bmp_t* scene, const Bmp_t* body, const Bmp_t* ink, const Bmp_t* dock, int portrait, int steam);
void HudLayout_SampleReader(const Bmp_t* scene, const Bmp_t* dock, int portrait, int steam);
enum { HUD_DOCK_PREVIEW_VALUES = 30 };
int HudLayout_DockPreviewPoints(MobileViewport_t source, int points[HUD_DOCK_PREVIEW_VALUES]);
int HudLayout_GameDockPoint(MobileViewport_t source, int* x, int* y);
int HudLayout_DockSlotAt(MobileViewport_t source, int x, int y);
void HudLayout_GamePoint(MobileViewport_t source, int* x, int* y);
int HudLayout_PortraitSource(MobileViewport_t source);
int HudLayout_ScriptedSource(MobileViewport_t source);
int HudLayout_SteamSource(MobileViewport_t source);
int HudLayout_DrawerHit(int x, int y);
int HudLayout_DrawerButton(int x, int y, int down);
void HudLayout_CloseDrawer(void);
int HudLayout_ExposeDrawer(void);
void HudLayout_PaintDockFocus(Bmp_t* out, MobileViewport_t dock, int steam, int portrait);
MobileViewport_t HudLayout_PadDockCell(int steam, int portrait, int scripted, int index);
MobileViewport_t HudLayout_ChoiceViewport(MobileViewport_t safe, MobileViewport_t panel, int portrait);
void HudLayout_SampleChoices(const Bmp_t* plate, int steam);

int HudLayout_Active(void);
int HudLayout_Back(void);
void HudLayout_Pad(MobilePadAction_t action);
int HudLayout_PadAxis(int axis, int value);
int HudLayout_PadAdjusting(void);
void HudLayout_ClearPadFocus(void);
int HudLayout_Open(int steam, struct ReadingPrefs prefs);
void HudLayout_Viewport(MobileViewport_t output, MobileViewport_t safe);
const Bmp_t* HudLayout_Editor(const Bmp_t* settings, uint32_t settingsMenu, uint32_t* pixels, uint32_t* menu);
int HudLayout_Pointer(uint32_t serial, int phase, int x, int y);
int HudLayout_Pinch(uint32_t serial, int phase, int x, int y, int span);
void HudLayout_Update(uint32_t now);

#endif
