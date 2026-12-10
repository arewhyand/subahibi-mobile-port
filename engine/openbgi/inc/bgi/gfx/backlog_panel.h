/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BGI_BACKLOG_PANEL_H
#define BGI_BACKLOG_PANEL_H

#include "bgi/gfx/bitmap.h"
#include "bgi/mobile_pad.h"

struct Thread;
struct Window;
struct ButtonPanel;

int BacklogPanel_Immediate(const struct Thread* thread, int value);
void BacklogPanel_Frame(const struct Thread* thread, struct Window* window);
void BacklogPanel_Knob(const struct Thread* thread, uint32_t handle);
/* Edition of the native log script currently being adapted for portrait. */
enum { BACKLOG_NATIVE = 0, BACKLOG_STEAM_PORTRAIT, BACKLOG_FVHD_PORTRAIT };
enum { BACKLOG_PORTRAIT_FONT_SIZE = 48 };
enum { BACKLOG_NATIVE_POINTER_SERIAL = 0x01c00000 };
int BacklogPanel_TextStyle(const struct Thread* thread);
void BacklogPanel_Attach(struct ButtonPanel* panel);
int BacklogPanel_FooterAnchor(const struct ButtonPanel* panel, int group);
int BacklogPanel_PlaceFooter(const struct ButtonPanel* panel, int shift);
void BacklogPanel_Detach(const struct ButtonPanel* panel);
int BacklogPanel_Focus(const struct ButtonPanel* panel, int nativeFocus);
void BacklogPanel_Release(const struct Window* window);
void BacklogPanel_Update(uint32_t now);
void BacklogPanel_Viewport(MobileViewport_t output, MobileViewport_t safe);
void BacklogPanel_RememberScene(MobileViewport_t source);
const Bmp_t* BacklogPanel_Bitmap(uint32_t* serial, uint32_t* menuSerial);
int BacklogPanel_Pad(MobilePadAction_t action);
void BacklogPanel_ClearPadFocus(void);
int BacklogPanel_NativePadReady(void);
int BacklogPanel_NativeTouchReady(void);
void BacklogPanel_DrawNativePad(Bmp_t* dst);
int BacklogPanel_TextOffset(const struct Window* window, Rect_t* bounds);
void BacklogPanel_DrawNativeShadows(const struct Window* window, Bmp_t* dst, const Rect_t* local);
int BacklogPanel_Pointer(uint32_t serial, int phase, int x, int y);

#endif
