/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BGI_MOBILE_SCROLL_H
#define BGI_MOBILE_SCROLL_H

#include "bgi/gfx/bitmap.h"
#include "bgi/mobile_viewport.h"
#include <stdint.h>

typedef struct MobileScroll
{
	uint32_t sampleAt, frameAt;
	float velocity, remainder;
	int pending, active, edgePeak, edgeOffset;
} MobileScroll_t;

void MobileScroll_Begin(MobileScroll_t* scroll, uint32_t now);
/* An interrupting press only stops motion. It cannot activate a control. */
int MobileScroll_Stop(MobileScroll_t* scroll);
/* Return -1 beyond the padding. Hits inside the original bounds take priority. */
int MobileScroll_HitDistance(MobileViewport_t cell, int x, int y, int padX, int padY);
void MobileScroll_Drag(MobileScroll_t* scroll, int pixels, uint32_t now);
void MobileScroll_Release(MobileScroll_t* scroll, uint32_t now, int viewportHeight);
int MobileScroll_Step(MobileScroll_t* scroll, uint32_t now);
/* direction follows the logical scroll offset. The rendered content moves the other way. */
void MobileScroll_HitEdge(MobileScroll_t* scroll, uint32_t now, int viewportHeight, int direction, int animate);
int MobileScroll_EdgeOffset(const MobileScroll_t* scroll);
/* The edge gradient is positioned in the original viewport even if the target is clipped. */
void MobileScroll_DrawShadows(Bmp_t* bitmap, Rect_t viewport, int above, int below);

#endif
