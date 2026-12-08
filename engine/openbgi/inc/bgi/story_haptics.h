/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BGI_STORY_HAPTICS_H
#define BGI_STORY_HAPTICS_H

#include "bgi/common.h"

struct Thread;

typedef struct StoryHapticPulse
{
	uint16_t startMs, durationMs;
	uint8_t strength, sharpness; // percentages, 0 through 100
	uint16_t attackMs, releaseMs;
} StoryHapticPulse_t;

/* NULL targets the handset. A non-NULL name targets only a controller.
 * The pointer arguments are only valid during the callback. */
typedef void (*StoryHapticsSink_t)(const StoryHapticPulse_t* pulses, size_t count,
	const char* controllerName);

/* Called on the engine thread at host startup and shutdown. */
void StoryHaptics_SetSink(StoryHapticsSink_t sink);
void StoryHaptics_PrepareSound(const struct Thread* thread, int slot, const char* arc, const char* name);
void StoryHaptics_PlaySound(const struct Thread* thread, int slot, int played);
void StoryHaptics_UnloadSound(int slot);
void StoryHaptics_Flash(const struct Thread* thread);
void StoryHaptics_Quake(const struct Thread* thread);

#endif
