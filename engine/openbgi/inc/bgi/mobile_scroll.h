/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BGI_MOBILE_SCROLL_H
#define BGI_MOBILE_SCROLL_H

#include <stdint.h>

typedef struct MobileScroll
{
	uint32_t sampleAt, frameAt;
	float velocity, remainder;
	int pending, active;
} MobileScroll_t;

void MobileScroll_Begin(MobileScroll_t* scroll, uint32_t now);
void MobileScroll_Drag(MobileScroll_t* scroll, int pixels, uint32_t now);
void MobileScroll_Release(MobileScroll_t* scroll, uint32_t now, int viewportHeight);
int MobileScroll_Step(MobileScroll_t* scroll, uint32_t now);

#endif
