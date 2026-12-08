/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BGI_TOUCH_FEEDBACK_H
#define BGI_TOUCH_FEEDBACK_H

#include <stdint.h>

enum { TOUCH_FEATHER_SOURCE_WIDTH = 128, TOUCH_FEATHER_SOURCE_HEIGHT = 72,
	TOUCH_FEATHER_MAX_PIXELS = TOUCH_FEATHER_SOURCE_WIDTH * TOUCH_FEATHER_SOURCE_HEIGHT, TOUCH_FEATHER_SIZE = 26 };
int TouchFeedback_SourceFeather(uint8_t mask[TOUCH_FEATHER_MAX_PIXELS]);

typedef struct TouchFeatherPose
{
	float drop, degrees, opacity;
} TouchFeatherPose_t;

/* The engine thread publishes original artwork from the current installation.
 * The phone UI thread copies it once into a native, noninteractive overlay. */
void TouchFeedback_Load(void);
void TouchFeedback_Clear(void);
int TouchFeedback_Copy(uint32_t* argb, int capacity, int* width, int* height);
/* Vertical drop in points (dp on Android) and rotation about the feather's center. */
int TouchFeedback_Pose(int elapsedMs, TouchFeatherPose_t* pose);

enum { TOUCH_HAPTIC_HOLD, TOUCH_HAPTIC_STEP };
typedef void (*TouchHapticSink_t)(int kind);
void TouchFeedback_SetHapticSink(TouchHapticSink_t sink);
void TouchFeedback_Haptic(int kind);

#endif
