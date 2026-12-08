/* This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef BGI_GFX_READING_INK_H_
#define BGI_GFX_READING_INK_H_

#include "bgi/gfx/bitmap.h"

typedef struct ReadingInkTail
{
	Rect_t source; // last displayed line or wrapped fragment, before scaling
	int x, y;     // its top-left corner in the rendered text
	int scale;    // 16.16 scale, zero when there is no ink
	int firstY;   // top of the first rendered line
} ReadingInkTail_t;

/* Enlarge the composed portrait dialogue at its original top-left anchor.
 * Reuse result's PM_ARGB32 storage when the requested dimensions match.
 * Returns zero when the caller needs to use its original drawing path. */
int ReadingInk_Layout(Bmp_t* result, const Bmp_t* ink, int maxW, int maxH, int targetPercent,
	const int* wrapRows, int wrapCount, int sourceTop, ReadingInkTail_t* tail);

#endif
