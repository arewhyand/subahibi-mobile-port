/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BGI_GFX_CHAPTER_H_
#define BGI_GFX_CHAPTER_H_

#include "bgi/gfx/bitmap.h"
#include "bgi/mobile_pad.h"
#include "bgi/mobile_viewport.h"

struct ButtonPanel;

void ChapterPanel_Show(struct ButtonPanel* panel);
void ChapterPanel_Hide(const struct ButtonPanel* panel);
void ChapterPanel_Viewport(MobileViewport_t output, MobileViewport_t safe);
void ChapterPanel_Update(uint32_t now);
const Bmp_t* ChapterPanel_Bitmap(uint32_t* serial, uint32_t* identity);
int ChapterPanel_Focus(const struct ButtonPanel* panel, int nativeFocus);
int ChapterPanel_Pointer(uint32_t serial, int phase, int x, int y);
void ChapterPanel_Pad(MobilePadAction_t action, uint32_t scope);

#endif
