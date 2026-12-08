/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/gfx/touch_feedback.h"

#include "bgi/file.h"

enum { FEATHER_W = TOUCH_FEATHER_SOURCE_WIDTH, FEATHER_H = TOUCH_FEATHER_SOURCE_HEIGHT,
	ART_W = 122, ART_H = 66, ART_PAD = 3 };

int TouchFeedback_SourceFeather(uint8_t mask[TOUCH_FEATHER_MAX_PIXELS])
{
	/* Both editions use the same plume in Music mode. The background is
	 * BGR24 in FVHD and BGRA32 in Steam, with a small position difference. */
	static const char name[] = "SGMusic990000";
	enum { FRAME_WIDTH = 1280, PLATE_RIGHT = 314 };
	uint8_t header[16];
	if(LoadFileRangeDecoded(header, "sysgrp.arc", name, 0, sizeof header) != 0 ||
		(header[0] | header[1] << 8) != FRAME_WIDTH ||
		(header[4] != 24 && header[4] != 32))
		return 0;

	int channels = header[4] / 8, pitch = FRAME_WIDTH * channels;
	int left = channels == 3 ? 263 : 273, top = channels == 3 ? 44 : 46;
	if((header[2] | header[3] << 8) < top + ART_H)
		return 0;

	uint8_t* rows = BGI_Alloc(pitch * ART_H);
	if(LoadFileRangeDecoded(rows, "sysgrp.arc", name, sizeof header + top * pitch, pitch * ART_H) != 0)
	{
		BGI_Free(rows);
		return 0;
	}
	for(int j = 0; j < ART_H; ++j)
	{
		const uint8_t* row = rows + j * pitch;
		int y = top + j, inPlate = y >= 54 && y <= 105;
		int base = row[28 * channels + 2]; // clear plate beside the title text
		uint8_t* out = mask + (j + ART_PAD) * FEATHER_W + ART_PAD;
		for(int i = 0; i < ART_W; ++i)
		{
			if(j < 18 && i >= 28)
				continue; // keep the far bevel corner outside the feather
			int x = left + i;
			const uint8_t* p = row + x * channels;
			int shade = BGI_MIN(p[2], BGI_MIN(p[1], p[0]));
			int ink = (p[1] - 26) * 255 / 221; // green separates the plume from the red sky
			if(inPlate && x < PLATE_RIGHT)
			{
				ink = 255 * (p[2] - base - 3) / BGI_MAX(8, 252 - base);
				if(x >= 309)
					ink = BGI_MAX(ink, (shade - 242) * 22);
			}
			else if(inPlate && x == PLATE_RIGHT)
				ink = (shade - 219) * 255 / 35;
			out[i] = BGI_MAX(0, BGI_MIN(255, ink));
		}
	}
	/* The white bevel highlight obscures the alpha of the plume on a few rows. */
	for(int j = 1; j < ART_H - 1; ++j)
		if(top + j >= 54 && top + j <= 105 && rows[j * pitch + 28 * channels + 2] >= 248)
		{
			uint8_t* out = mask + (j + ART_PAD) * FEATHER_W + ART_PAD;
			for(int i = 0; i < PLATE_RIGHT - left; ++i)
				out[i] = (out[i - FEATHER_W] + out[i + FEATHER_W]) / 2;
		}
	BGI_Free(rows);
	return 1;
}

#if defined(__ANDROID__) || defined(BGI_APPLE)
#include "bgi/display.h"
#include "bgi/gfx/reading.h"
#include "bgi/sys.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

static TouchHapticSink_t gHapticSink;
static uint32_t gLastHaptic;
static int gHapticSent;

void TouchFeedback_SetHapticSink(TouchHapticSink_t sink)
{
	gHapticSink = sink;
	gHapticSent = 0;
}

void TouchFeedback_Haptic(int kind)
{
	uint32_t now = GetTicks();
	if(!gHapticSink || !Window_IsActive() || Reading_GetPrefs().controlHapticsOff ||
		(gHapticSent && now - gLastHaptic < 35))
		return;
	gHapticSent = 1;
	gLastHaptic = now;
	gHapticSink(kind);
	if(getenv("BGI_PREVIEW_PRESENTATION"))
		fprintf(stderr, "mobile: touch haptic %s\n", kind == TOUCH_HAPTIC_HOLD ? "hold" : "step");
}

static pthread_mutex_t gFeatherLock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t gFeather[TOUCH_FEATHER_MAX_PIXELS];
static int gFeatherWidth, gFeatherHeight;

void TouchFeedback_Load(void)
{
	uint8_t mask[TOUCH_FEATHER_MAX_PIXELS] = {0};
	const int w = FEATHER_W, h = FEATHER_H;
	if(!TouchFeedback_SourceFeather(mask))
		return;

	pthread_mutex_lock(&gFeatherLock);
	for(int y = 0; y < h; ++y)
		for(int x = 0; x < w; ++x)
		{
			int index = y * w + x;
			int ink = mask[index], edge = ink;
			for(int dy = -2; dy <= 2; ++dy)
				for(int dx = -2; dx <= 2; ++dx)
					if(dx * dx + dy * dy <= 4 && x + dx >= 0 && x + dx < w && y + dy >= 0 && y + dy < h)
						edge = BGI_MAX(edge, mask[(y + dy) * w + x + dx]);
			int outline = (edge - ink) / 2;
			int alpha = ink + outline;
			gFeather[index] = alpha ? (uint32_t)alpha << 24 |
				(uint32_t)((ink * 236 + outline * 67) / alpha) << 16 |
				(uint32_t)((ink * 244 + outline * 83) / alpha) << 8 |
				(uint32_t)((ink * 250 + outline * 99) / alpha) : 0;
		}
	gFeatherWidth = w;
	gFeatherHeight = h;
	pthread_mutex_unlock(&gFeatherLock);
}

void TouchFeedback_Clear(void)
{
	pthread_mutex_lock(&gFeatherLock);
	gFeatherWidth = gFeatherHeight = 0;
	pthread_mutex_unlock(&gFeatherLock);
}

int TouchFeedback_Copy(uint32_t* argb, int capacity, int* width, int* height)
{
	pthread_mutex_lock(&gFeatherLock);
	int count = gFeatherWidth * gFeatherHeight;
	int ready = count > 0 && count <= capacity;
	if(ready)
	{
		*width = gFeatherWidth;
		*height = gFeatherHeight;
		memcpy(argb, gFeather, count * sizeof *argb);
	}
	pthread_mutex_unlock(&gFeatherLock);
	return ready;
}

int TouchFeedback_Pose(int elapsedMs, TouchFeatherPose_t* pose)
{
	const int duration = 260;
	if(elapsedMs < 0 || elapsedMs >= duration || !Reading_TouchFeatherEnabled())
		return 0;
	float t = (float)elapsedMs / duration;
	const float phase = 6.2831853f * t;
	float fadeIn = BGI_MIN(1.0f, elapsedMs / 24.0f);
	float remaining = BGI_MIN(1.0f, (duration - elapsedMs) / 215.0f);
	float fadeOut = remaining * remaining * (3.0f - 2.0f * remaining);
	pose->drop = 16.0f * t;
	pose->degrees = 14.0f * sinf(phase) * (1.0f - 0.35f * t);
	pose->opacity = 0.55f * fadeIn * fadeOut;
	return 1;
}
#else
void TouchFeedback_SetHapticSink(TouchHapticSink_t sink) { (void)sink; }
void TouchFeedback_Haptic(int kind) { (void)kind; }
#endif
