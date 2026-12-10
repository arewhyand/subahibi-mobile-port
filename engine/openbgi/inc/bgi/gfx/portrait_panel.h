/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BGI_GFX_PORTRAIT_PANEL_H_
#define BGI_GFX_PORTRAIT_PANEL_H_

#include "bgi/gfx/font.h"
#include "bgi/mobile_viewport.h"
#include "bgi/mobile_pad.h"

struct ButtonPanel;
struct DispObj;
struct PanelDesc;
struct SpriteDesc;
struct Thread;
struct Window;

typedef struct MobileLabel
{
	const char* en;
	const char* ja;
} MobileLabel_t;

const char* MobileLabel_Text(MobileLabel_t label, char* buffer, size_t capacity);

#define FVHD_BUTTON_INK 0x00231815u

int PortraitPanel_PadGlyph(Bmp_t* dst, MobileViewport_t cell, int button, uint32_t ink);
int PortraitPanel_PadGlyphForFamily(Bmp_t* dst, MobileViewport_t cell, MobilePadFamily_t family, int button, uint32_t ink);
void PortraitPanel_ClearCaption(Bmp_t* art, Rect_t caption);
void PortraitPanel_ButtonContent(MobileViewport_t plate, int captionWidth, int glyphSize, int glyphFirst,
	MobileViewport_t* label, MobileViewport_t* glyph);
int PortraitPanel_BoundButtonArt(Bmp_t* out, const Bmp_t* art, Rect_t caption, int button, uint32_t ink);
void PortraitPanel_ClearLocalizedCaptions(void);
int PortraitPanel_LocalizedButtonArt(Bmp_t* out, const Bmp_t* art, Rect_t caption,
	const char* japanese, int button, int glyphFirst, uint32_t ink);
int PortraitPanel_BackButtonArt(Bmp_t* out, const Bmp_t* art, int steam, uint32_t ink);
void PortraitPanel_PadAura(Bmp_t* dst, MobileViewport_t cell, int steam);
int PortraitPanel_Active(const struct ButtonPanel* panel);
int PortraitPanel_Decide(struct ButtonPanel* panel, int button);
void PortraitPanel_LabelTracked(Bmp_t* dst, FontRaster_t* font, Bmp_t* glyph, const char* text,
	const Rect_t* cell, int inset, uint32_t color, int tracking);
void PortraitPanel_Label(Bmp_t* dst, FontRaster_t* font, Bmp_t* glyph, const char* text,
	const Rect_t* cell, int inset, uint32_t color);
int PortraitPanel_RenderCaption(Bmp_t* art, const char* face, int bold, const char* text, int size,
	uint32_t ink, uint32_t outline);
int PortraitPanel_Stamp(Bmp_t* dst, const Bmp_t* src, int x, int y, int w, int h);
int PortraitPanel_StampEdges(Bmp_t* dst, const Bmp_t* src, MobileViewport_t fit);
void PortraitPanel_Tap(uint32_t serial, int x, int y);
void PortraitPanel_Viewport(MobileViewport_t output, MobileViewport_t safe, int gap);
int PortraitPanel_Pointer(uint32_t serial, int phase, int x, int y);
void Reading_TitleViewport(MobileViewport_t output, MobileViewport_t safe);
void Reading_UpdateTitleTransition(uint32_t now);
void Reading_TitleOpening(void);
void Reading_TitleReturnFromGameplay(void);
int Reading_TitleOwns(uint32_t screen);
int Reading_TitleTransition(struct ButtonPanel* panel, int button, uint32_t from, uint32_t to, const Bmp_t* artwork);
int Reading_SaveTransferTransition(struct ButtonPanel* panel, int button, int returning);
int Reading_SaveTransferTransitionActive(void);

void ConfirmationPanel_FrameDrawn(const struct Thread* thread, uint32_t handle, int x, int y, int bitmap);
void ConfirmationPanel_Start(const struct Thread* thread, struct ButtonPanel* panel, const struct PanelDesc* desc);
void ConfirmationPanel_RequestAuto(const struct Thread* thread, uint32_t action);
int ConfirmationPanel_AcceptFallback(const struct Thread* thread, uint32_t action);
int ConfirmationPanel_Suppress(const struct Window* window);
void ConfirmationPanel_UpdateAuto(struct ButtonPanel* panel);
void ConfirmationPanel_UpdatePointer(uint32_t now);
void ConfirmationPanel_Release(const struct Window* window);
void ConfirmationPanel_Viewport(MobileViewport_t output, MobileViewport_t safe);
const Bmp_t* ConfirmationPanel_Compose(const Bmp_t* plate, int opacity, uint32_t serial);
MobileViewport_t ConfirmationPanel_Region(MobileViewport_t panel);
int ConfirmationPanel_FadeDuration(const struct Thread* thread, uint32_t handle, int level, int duration);
void ConfirmationPanel_Hide(const struct ButtonPanel* panel);
const Bmp_t* ConfirmationPanel_Bitmap(uint32_t* serial, struct DispObj** window);
int ConfirmationPanel_Opacity(const struct DispObj* window);
int ConfirmationPanel_Ready(void);
int ConfirmationPanel_Closing(void);
uint32_t ConfirmationPanel_Identity(void);
int ConfirmationPanel_Pointer(uint32_t serial, int phase, int x, int y);
void ConfirmationPanel_Tap(uint32_t serial, int x, int y);
int ConfirmationPanel_Button(uint32_t serial, int x, int y);
void ConfirmationPanel_Pad(MobilePadAction_t action);
void ConfirmationPanel_PaintButton(Bmp_t* dst, int x, int y, const Bmp_t* art, const Bmp_t* labelArt, MobilePadAction_t action, uint32_t glyphInk);
void ConfirmationPanel_ClearPadFocus(void);

enum { ROUTE_CHOICE_PLATE_ROW_HEIGHT = 112 };
void RouteChoice_Start(const struct Thread* thread, struct ButtonPanel* panel);
void RouteChoice_TraceReady(const struct ButtonPanel* panel);
int RouteChoice_Active(void);
int RouteChoice_Presenting(void);
int RouteChoice_IsFvhd(void);
int RouteChoice_OwnsWindow(const struct DispObj* window);
void RouteChoice_TrackEntry(const struct Thread* thread, uint32_t handle, int level);
void RouteChoice_Hide(const struct ButtonPanel* panel);
const Bmp_t* RouteChoice_Bitmap(uint32_t* serial, struct DispObj** window, uint32_t* menuSerial);
void RouteChoice_Viewport(MobileViewport_t source, MobileViewport_t box, int hasDock, uint32_t* menuSerial);
MobileViewport_t RouteChoice_HitArea(MobileViewport_t panel);
int RouteChoice_Button(uint32_t serial, int x, int y);
int RouteChoice_Pointer(uint32_t serial, int phase, int x, int y);
void RouteChoice_Update(uint32_t now);
void RouteChoice_Pad(MobilePadAction_t action);
void RouteChoice_Tap(uint32_t serial, int x, int y);


void KeyConfigPanel_Start(const struct Thread* thread, struct ButtonPanel* panel);
void KeyConfigPanel_Hide(const struct ButtonPanel* panel);
void KeyConfigPanel_Invalidate(const struct ButtonPanel* panel);
const Bmp_t* KeyConfigPanel_Bitmap(uint32_t* serial, uint32_t* menuSerial);
void KeyConfigPanel_ClearPadFocus(void);
void KeyConfigPanel_Pad(MobilePadAction_t action);
void KeyConfigPanel_Tap(uint32_t serial, int x, int y);

void SettingsPanel_Prepare(const struct Thread* thread, struct Window* window, const struct SpriteDesc* desc);
void SettingsPanel_CaptureUnderlay(const struct Thread* thread, struct Window* window);
int SettingsPanel_TrackFade(const struct Thread* thread, uint32_t handle, int duration);
void SettingsPanel_Start(const struct Thread* thread, struct ButtonPanel* panel);
void SettingsPanel_Hide(const struct ButtonPanel* panel);
void SettingsPanel_Release(const struct Window* window);
void SettingsPanel_Viewport(MobileViewport_t output, MobileViewport_t safe);
void SettingsPanel_CompositionGap(int gap);
void SettingsPanel_ResetArt(void);
int SettingsPanel_CloseDelay(const struct Thread* thread, int duration);
int SettingsPanel_InPortrait(void);
const Bmp_t* SettingsPanel_Bitmap(uint32_t* serial, uint32_t* menuSerial);
const Bmp_t* SettingsPanel_ReturnBitmap(const Bmp_t* panel, struct DispObj* owner,
	uint32_t chapter, MobileViewport_t source, uint32_t* serial);
void SettingsPanel_ResetReturn(void);
int SettingsPanel_ReturnActive(void);
const Bmp_t* SettingsPanel_OrientationBitmap(uint32_t* serial);
const Bmp_t* SettingsPanel_LandscapeBackdropArt(void);
uint32_t SettingsPanel_OrientationIdentity(uint32_t pixels);
int SettingsPanel_TransferBack(void);
void SettingsPanel_OrientationTap(uint32_t serial, int x, int y);
void SettingsPanel_Commit(const struct ButtonPanel* panel, int group, int index, int flag);
int SettingsPanel_InterceptDecision(const struct ButtonPanel* panel, int group, int index, int flag);
void SettingsPanel_UpdateScroll(uint32_t now);
void SettingsPanel_Tap(uint32_t serial, int x, int y);
int SettingsPanel_Scroll(uint32_t serial, int delta);
enum { CONFIG_POINTER_DOWN, CONFIG_POINTER_MOVE, CONFIG_POINTER_UP, CONFIG_POINTER_CANCEL, CONFIG_POINTER_HOVER,
	CONFIG_POINTER_CLICK };
enum { PANEL_TOUCH_HOVER_MS = 200, PANEL_TOUCH_CLICK_MS = 72 };
int SettingsPanel_Pointer(uint32_t serial, int phase, int x, int y);

void MusicPanel_Start(const struct Thread* thread, struct ButtonPanel* panel, const struct SpriteDesc* desc);
void MusicPanel_TrackChosen(const struct ButtonPanel* panel, int group, int track, int flag);

typedef enum ExtrasPanelMode { EXTRAS_CG, EXTRAS_SCENE, EXTRAS_MUSIC } ExtrasPanelMode_t;
void ExtrasPanel_Start(struct ButtonPanel* panel, ExtrasPanelMode_t mode, int steam);
void ExtrasPanel_ReadGalleryCatalog(void);
int ExtrasPanel_CgViewerActive(void);
void ExtrasPanel_TrackViewerFade(const struct Thread* thread, uint32_t handle, int level);
void ExtrasPanel_Hide(const struct ButtonPanel* panel);
void ExtrasPanel_Viewport(MobileViewport_t output, MobileViewport_t safe);
void ExtrasPanel_ResetScroll(void);
const Bmp_t* ExtrasPanel_Bitmap(uint32_t* serial, struct DispObj** window, uint32_t* identity);
const Bmp_t* ExtrasPanel_Frame(const struct DispObj* window);
void ExtrasPanel_Update(uint32_t now);
int ExtrasPanel_Pointer(uint32_t serial, int phase, int x, int y);
int ExtrasPanel_Wheel(uint32_t serial, int delta);
int ExtrasPanel_Pad(MobilePadAction_t action, uint32_t scope);
void ExtrasPanel_ClearPadFocus(void);
void ExtrasPanel_SetTrack(const struct ButtonPanel* panel, int track);

enum { ACTION_MENU_MAX_ITEMS = 13 };
void ActionMenu_Prepare(const struct Thread* thread, struct SpriteDesc* desc);
void ActionMenu_StyleInitial(const struct Thread* thread, struct Window* window, const struct SpriteDesc* desc);
void ActionMenu_Start(const struct Thread* thread, struct ButtonPanel* panel, const struct SpriteDesc* desc);
void ActionMenu_BeforeTitleShow(const struct Thread* thread);
int ActionMenu_TrackFade(const struct Thread* thread, uint32_t handle, int duration);
int ActionMenu_NativeGameplay(void);
struct DispObj* ActionMenu_GameplayWindow(void);
int ActionMenu_GameplayFocus(struct ButtonPanel* panel, int pointerFocus);
int ActionMenu_GameplayBlank(int x, int y);
void ActionMenu_GameplayPointerDetails(int phase, int x, int y);
int ActionMenu_GameplayActivate(int x, int y);
int ActionMenu_GameplayClickArt(const struct ButtonPanel* panel, int group, int index);
int ActionMenu_SteamTitleLogo(Bmp_t* logo, int shortSubtitle);
int ActionMenu_Pad(MobilePadAction_t action, uint32_t scope);
void ActionMenu_ClearPadFocus(void);
void ActionMenu_QueuePadTitle(void);
int SavePanel_Pad(MobilePadAction_t action, uint32_t scope);
void SavePanel_ClearPadFocus(void);
int SettingsPanel_Pad(MobilePadAction_t action);
void SettingsPanel_ClearPadFocus(void);
int ActionMenu_ShowFocusDetails(const struct ButtonPanel* panel);
void ActionMenu_DismissGameplay(void);
const Bmp_t* ActionMenu_GameplayPortrait(uint32_t* serial, struct DispObj** window, MobileViewport_t* source);
int ActionMenu_GameplayPoints(int points[3 * ACTION_MENU_MAX_ITEMS]);
void ActionMenu_Hide(const struct ButtonPanel* panel);
const Bmp_t* ActionMenu_Bitmap(uint32_t* serial, struct DispObj** window, uint32_t* menuSerial);
const Bmp_t* ActionMenu_Frame(const struct DispObj* window);
void ActionMenu_Tap(uint32_t serial, int x, int y);
int ActionMenu_Items(uint32_t serial, int items[ACTION_MENU_MAX_ITEMS]);
void ActionMenu_Viewport(MobileViewport_t output, MobileViewport_t safe);
void ActionMenu_Reset(void);
void ActionMenu_UpdateHold(uint32_t now);
MobileViewport_t ActionMenu_HitArea(uint32_t serial, MobileViewport_t panel);
int ActionMenu_Pointer(uint32_t serial, int phase, int x, int y);
int SettingsPanel_FvhdLogo(Bmp_t* logo);
int SettingsPanel_ExtractFvhdTitleLogo(Bmp_t* logo, const Bmp_t* frame);
int ActionMenu_ExtractSteamTitleLogo(Bmp_t* logo, const Bmp_t* frame, Rect_t area);
const Bmp_t* SettingsPanel_HudPlate(int visual);
void SettingsPanel_HudLabel(Bmp_t* dst, MobileViewport_t box, MobileLabel_t label, uint32_t color);
int SettingsPanel_HudLabelWidth(MobileLabel_t label, int height);
void SettingsPanel_HudPrompt(Bmp_t* dst, MobileViewport_t safe, int prompt, MobileViewport_t buttons[2], int pressed);
int SettingsPanel_LoadImportCanOpen(void);
void SettingsPanel_CloseAfterHud(void);

enum { SAVE_PANEL_HIT_MAP = 2 + 2 * (12 + 8) };
void SavePanel_Start(struct ButtonPanel* panel, const char* frameArt);
void SavePanel_Prepare(const struct Window* window);
void SavePanel_Release(const struct Window* window);
void SavePanel_ResetPresentation(void);
void SavePanel_BeginStoryLoad(void);
int SavePanel_Suppress(const struct Window* window);
void SavePanel_Update(uint32_t now);
void SavePanel_ImportChanged(void);
int SavePanel_SwitchFadeDuration(const struct Thread* thread, int duration);
const Bmp_t* SavePanel_Transition(const Bmp_t* next, struct DispObj* owner, uint32_t menu,
	MobileViewport_t source, uint32_t* pixels, uint32_t* identity);
void PortraitPanel_ComposeUnderlay(Bmp_t* frame, const Bmp_t* panel, struct DispObj* owner,
	uint32_t chapter, MobileViewport_t source);
void SavePanel_Viewport(MobileViewport_t output, MobileViewport_t safe);
void SavePanel_TraceReady(const struct ButtonPanel* panel);
void SavePanel_UpdateResume(struct ButtonPanel* panel);
void SavePanel_Hide(const struct ButtonPanel* panel);
int SavePanel_Visible(void);
const Bmp_t* SavePanel_Bitmap(uint32_t* serial, uint32_t* menuSerial);
const Bmp_t* SavePanel_Confirmation(const Bmp_t* plate, int opacity, uint32_t* serial);
MobileViewport_t SavePanel_ConfirmationRegion(MobileViewport_t panel);
int SavePanel_ConfirmationPoint(int* x, int* y);
void SavePanel_RecordChapter(int bitmap, int font, const char* text, int chapterLine);
int SavePanel_Wheel(uint32_t serial, int delta);
void SavePanel_Tap(uint32_t serial, int x, int y);
int SavePanel_Pointer(uint32_t serial, int phase, int x, int y);
int SavePanel_HitMap(uint32_t serial, int fields[SAVE_PANEL_HIT_MAP]);

#endif
