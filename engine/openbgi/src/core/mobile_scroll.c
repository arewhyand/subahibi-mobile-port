/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/mobile_scroll.h"
#include <math.h>

enum { RELEASE_SAMPLE_MS = 90, FRAME_MS = 16, DECAY_MS = 125 };

void MobileScroll_Begin(MobileScroll_t* scroll, uint32_t now)
{
	*scroll = (MobileScroll_t){.sampleAt = now};
}

void MobileScroll_Drag(MobileScroll_t* scroll, int pixels, uint32_t now)
{
	if(!pixels)
		return;
	scroll->pending += pixels;
	uint32_t elapsed = now - scroll->sampleAt;
	if(elapsed < 8)
		return;
	float velocity = (float)scroll->pending / elapsed;
	if(elapsed > RELEASE_SAMPLE_MS || velocity * scroll->velocity <= 0)
		scroll->velocity = velocity;
	else
		scroll->velocity += (velocity - scroll->velocity) * 0.65f;
	scroll->pending = 0;
	scroll->sampleAt = now;
}

void MobileScroll_Release(MobileScroll_t* scroll, uint32_t now, int viewportHeight)
{
	if(now - scroll->sampleAt > RELEASE_SAMPLE_MS || viewportHeight <= 0)
	{
		MobileScroll_Begin(scroll, now);
		return;
	}
	float limit = viewportHeight / 285.0f;
	scroll->velocity = fmaxf(-limit, fminf(limit, scroll->velocity));
	scroll->frameAt = now;
	scroll->remainder = 0;
	scroll->active = fabsf(scroll->velocity) >= viewportHeight / 4500.0f;
}

int MobileScroll_Step(MobileScroll_t* scroll, uint32_t now)
{
	if(!scroll->active)
		return 0;
	uint32_t elapsed = now - scroll->frameAt;
	if(elapsed < FRAME_MS)
		return 0;
	if(elapsed > RELEASE_SAMPLE_MS)
	{
		MobileScroll_Begin(scroll, now);
		return 0;
	}
	float decay = expf(-(float)elapsed / DECAY_MS);
	float travel = scroll->velocity * DECAY_MS * (1.0f - decay) + scroll->remainder;
	int pixels = (int)travel;
	scroll->remainder = travel - pixels;
	scroll->velocity *= decay;
	scroll->frameAt = now;
	scroll->active = fabsf(scroll->velocity) >= 0.035f;
	return pixels;
}
