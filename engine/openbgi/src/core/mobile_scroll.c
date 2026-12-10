/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/mobile_scroll.h"
#include <math.h>

enum { RELEASE_SAMPLE_MS = 90, FRAME_MS = 16, DECAY_MS = 125, EDGE_MS = 260 };

void MobileScroll_Begin(MobileScroll_t* scroll, uint32_t now)
{
	*scroll = (MobileScroll_t){.sampleAt = now};
}

int MobileScroll_Stop(MobileScroll_t* scroll)
{
	if(!scroll->active)
		return 0;
	*scroll = (MobileScroll_t){0};
	return 1;
}

int MobileScroll_HitDistance(MobileViewport_t cell, int x, int y, int padX, int padY)
{
	if(cell.width <= 0 || cell.height <= 0)
		return -1;
	int dx = BGI_MAX(0, BGI_MAX(cell.x - x, x - (cell.x + cell.width - 1)));
	int dy = BGI_MAX(0, BGI_MAX(cell.y - y, y - (cell.y + cell.height - 1)));
	return dx <= padX && dy <= padY ? dx + dy : -1;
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
	if(scroll->edgePeak)
	{
		if(elapsed >= EDGE_MS)
			MobileScroll_Begin(scroll, now);
		else
		{
			float t = (float)elapsed / EDGE_MS;
			float remaining = 1.0f - t;
			scroll->edgeOffset = (int)roundf(scroll->edgePeak * (9.48f * t * remaining * remaining * remaining));
		}
		return 0;
	}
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

void MobileScroll_HitEdge(MobileScroll_t* scroll, uint32_t now, int viewportHeight, int direction, int animate)
{
	if(!animate || !direction || viewportHeight < 80)
	{
		MobileScroll_Begin(scroll, now);
		return;
	}
	int amplitude = (int)fminf(viewportHeight * 0.042f, fabsf(scroll->velocity) * 22.0f + 4.0f);
	scroll->edgePeak = direction > 0 ? amplitude : -amplitude;
	scroll->edgeOffset = 0;
	scroll->frameAt = now;
	scroll->active = 1;
}

int MobileScroll_EdgeOffset(const MobileScroll_t* scroll)
{
	return scroll->active ? scroll->edgeOffset : 0;
}

void MobileScroll_DrawShadows(Bmp_t* bitmap, Rect_t viewport, int above, int below)
{
	if((!above && !below) || !bitmap->pixels || viewport.b <= viewport.t)
		return;
	Rect_t bounds;
	Rect_FromBmp(&bounds, bitmap);
	int depth = BGI_MAX(5, BGI_MIN(48, (viewport.b - viewport.t + 1) / 28));
	for(int i = 0; i < depth; ++i)
	{
		int strength = 52 * (depth - i) * (depth - i) / (depth * depth);
		for(int bottom = 0; bottom < 2; ++bottom)
		{
			if(!(bottom ? below : above))
				continue;
			int y = bottom ? viewport.b - i : viewport.t + i;
			Rect_t line = {viewport.l, y, viewport.r, y};
			if(!Rect_Clip(&line, &bounds))
				continue;
			Bmp_t row = *bitmap;
			Bmp_Crop(&row, &line);
			Blit_Tint(&row, &row, 0x00152132u, strength);
		}
	}
}
