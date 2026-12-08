/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/story_haptics.h"
#include "bgi/display.h"
#include "bgi/engine.h"
#include "bgi/gfx/reading.h"
#include "bgi/input.h"
#include "bgi/mobile_pad.h"
#include "bgi/sys.h"
#include "bgi/vm.h"
#include <ctype.h>

enum
{
	STORY_SOUND_FIRST = 16,
	STORY_SOUND_COUNT = 8,
	LOAD_OPCODE = 0x0a66,
	PLAY_OPCODE = 0x0a7a,
	FILTER_SHOW_OPCODE = 0x1f9d,
	SCENARIO_IMAGE = -16,
	SCENARIO_PC = 392,
	SCENARIO_INDEX = 0x65a0,
	SCENARIO_COUNT = 0x65a4,
	SCENARIOS = 0x65a8,
	SCENARIO_RECORD = 48,
	SCENARIO_CODE_BASE = 40,
	SCENARIO_LIMIT = 32
};

typedef enum
{
	CUE_RING, CUE_TEXT, CUE_TEXT_SEND, CUE_DIAL, CUE_PICKUP, CUE_IMPACT, CUE_IMPACT_SEQUENCE,
	CUE_KNOCK, CUE_DOOR_RATTLE, CUE_COLLISION, CUE_GLASS, CUE_THUNDER, CUE_QUAKE, CUE_FLASH
} StoryCueKind_t;

typedef struct
{
	const char* scenario;
	uint32_t offset[2];
	StoryCueKind_t kind;
	uint16_t command, sound, slot, rise, fall;
} StoryCue_t;

static const StoryCue_t kCues[] = {
#include "story_haptic_cues.inc"
};

static const StoryHapticPulse_t kRing[] = {{60, 82, 76, 30, 8, 10}, {166, 80, 73, 28, 8, 10}, {272, 76, 68, 26, 8, 10}};
static const StoryHapticPulse_t kText[] = {{0, 42, 66, 50, 2, 8}, {75, 38, 56, 44, 2, 8}};
static const StoryHapticPulse_t kTextSend[] = {{0, 46, 52, 58, 2, 8}};
static const StoryHapticPulse_t kDial[] = {{0, 38, 57, 69, 2, 8}, {75, 38, 51, 60, 2, 8}};
static const StoryHapticPulse_t kPickup[] = {{0, 52, 59, 52, 3, 13}};
static const StoryHapticPulse_t kImpact[] = {{0, 64, 82, 85, 2, 25}};
static const StoryHapticPulse_t kImpactSequence[] = {{0, 58, 87, 86, 2, 22}, {94, 64, 69, 69, 2, 25}};
static const StoryHapticPulse_t kKnock[] = {{0, 42, 68, 75, 2, 13}, {128, 35, 55, 68, 2, 10}};
static const StoryHapticPulse_t kDoorRattle[] = {{0, 38, 63, 66, 2, 8}, {58, 40, 54, 63, 2, 10}, {119, 37, 44, 54, 2, 11}};
static const StoryHapticPulse_t kCollision[] = {{0, 55, 89, 73, 2, 14}, {58, 105, 57, 33, 8, 40}};
static const StoryHapticPulse_t kGlass[] = {{0, 38, 77, 93, 1, 11}, {53, 29, 52, 77, 2, 10}, {104, 28, 33, 69, 2, 11}};
static const StoryHapticPulse_t kThunder[] = {{0, 310, 78, 15, 15, 190}};
static const StoryHapticPulse_t kQuake[] = {{0, 185, 72, 20, 14, 100}};

#define PATTERN(kind, pulses) [kind] = {pulses, BGI_COUNTOF(pulses)}
static const struct
{
	const StoryHapticPulse_t* pulses;
	size_t count;
} kPatterns[] = {
	PATTERN(CUE_RING, kRing),
	PATTERN(CUE_TEXT, kText),
	PATTERN(CUE_TEXT_SEND, kTextSend),
	PATTERN(CUE_DIAL, kDial),
	PATTERN(CUE_PICKUP, kPickup),
	PATTERN(CUE_IMPACT, kImpact),
	PATTERN(CUE_IMPACT_SEQUENCE, kImpactSequence),
	PATTERN(CUE_KNOCK, kKnock),
	PATTERN(CUE_DOOR_RATTLE, kDoorRattle),
	PATTERN(CUE_COLLISION, kCollision),
	PATTERN(CUE_GLASS, kGlass),
	PATTERN(CUE_THUNDER, kThunder),
	PATTERN(CUE_QUAKE, kQuake)
};
#undef PATTERN

typedef struct
{
	const StoryCue_t* cue;
	const Thread_t* thread;
	uint32_t id;
	int edition;
} PendingSound_t;

static StoryHapticsSink_t gSink;
static PendingSound_t gPending[STORY_SOUND_COUNT];

void StoryHaptics_SetSink(StoryHapticsSink_t sink)
{
	gSink = sink;
	memset(gPending, 0, sizeof gPending);
}

static uint32_t ReadWord(const uint8_t* at)
{
	return (uint32_t)at[0] | (uint32_t)at[1] << 8 | (uint32_t)at[2] << 16 | (uint32_t)at[3] << 24;
}

static int CanDispatch(void)
{
	return gSink && (gMobileReading || gMobileJapanese) && Window_IsActive() &&
		!Input_CheckSkip() && !Reading_GetPrefs().storyHapticsOff;
}

static const StoryCue_t* FindCue(int edition, int sound, int slot, StoryCueKind_t visualKind)
{
	uint32_t state = edition ? 0x15008 : 0x15010;
	if(!gGlobalMem || gGlobalMemSize < state + SCENARIOS + SCENARIO_RECORD * SCENARIO_LIMIT)
		return NULL;
	const uint8_t* story = gGlobalMem + state;
	uint32_t index = ReadWord(story + SCENARIO_INDEX), count = ReadWord(story + SCENARIO_COUNT);
	if(index >= count || count > SCENARIO_LIMIT)
		return NULL;
	const uint8_t* scene = story + SCENARIOS + index * SCENARIO_RECORD;
	char name[32];
	const uint8_t* end = memchr(scene, 0, sizeof name);
	if(!end || end == scene)
		return NULL;
	for(size_t i = 0; i <= (size_t)(end - scene); ++i)
		name[i] = (char)tolower(scene[i]);
	uint32_t pc = ReadWord(story + SCENARIO_PC), base = ReadWord(scene + SCENARIO_CODE_BASE);
	uint32_t image = ReadWord(story + SCENARIO_IMAGE);
	if(!image || pc <= base || pc > UINT32_MAX - image)
		return NULL;
	uint32_t offset = pc - base;
	for(size_t i = 0; i < BGI_COUNTOF(kCues); ++i)
	{
		const StoryCue_t* cue = &kCues[i];
		if(cue->offset[edition] != offset || cue->sound != sound || cue->slot != slot ||
			(!sound && cue->kind != visualKind) || strcmp(cue->scenario, name))
			continue;
		/* Scenario offsets refer to the executing command, before the
		 * interpreter advances its PC. Check the opcode in live memory. */
		uint32_t address = image + pc;
		const uint8_t* opcode = address <= gGlobalMemSize - 4 ? gGlobalMem + address : DynMem_ReadRange(address, 4);
		return opcode && ReadWord(opcode) == cue->command ? cue : NULL;
	}
	return NULL;
}

static void DispatchCue(const StoryCue_t* cue)
{
	const char* controller = MobilePad_StoryHapticTarget();
	if(controller && !MobilePad_VibrationEnabled())
		return;
	if(cue->kind == CUE_FLASH)
	{
		/* The peak coincides with full white. The falling edge follows
		 * the next authored filter-clear command at this verified site. */
		StoryHapticPulse_t flash = {0, cue->rise + cue->fall, 69, 24, cue->rise, cue->fall};
		gSink(&flash, 1, controller);
	}
	else
		gSink(kPatterns[cue->kind].pulses, kPatterns[cue->kind].count, controller);
	if(getenv("BGI_PREVIEW_PRESENTATION"))
		fprintf(stderr, "mobile: story haptic kind=%d route=%s\n", cue->kind, controller ? "controller" : "handset");
}

static int SoundEdition(const Thread_t* thread, uint32_t opcode)
{
	const ModuleNode_t* module = Thread_OpcodeModule(thread);
	if(!module || strcmp(module->name, "scrsnd._bp") || thread->opIP - module->base != opcode)
		return -1;
	if(module->size == 8400 && Thread_ModuleFingerprint(thread, module) == 0x8484e19cu)
		return 0;
	if(module->size == 7744 && Thread_ModuleFingerprint(thread, module) == 0x94049ea3u)
		return 1;
	return -1;
}

static int SoundNumber(const char* name)
{
	if(!name || strncmp(name, "se", 2) != 0)
		return 0;
	int number = 0;
	for(const char* ch = name + 2; *ch; ++ch)
	{
		if(!isdigit((unsigned char)*ch) || number >= 1000)
			return 0;
		number = number * 10 + *ch - '0';
	}
	return number;
}

void StoryHaptics_PrepareSound(const Thread_t* thread, int slot, const char* arc, const char* name)
{
	if(!gSink || (unsigned)(slot - STORY_SOUND_FIRST) >= STORY_SOUND_COUNT)
		return;
	PendingSound_t* pending = &gPending[slot - STORY_SOUND_FIRST];
	*pending = (PendingSound_t){0};
	if(!CanDispatch() || !arc || strcmp(arc, "data03xxx.arc"))
		return;
	int sound = SoundNumber(name);
	if(!sound)
		return;
	int edition = SoundEdition(thread, LOAD_OPCODE);
	if(edition < 0)
		return;
	const StoryCue_t* cue = FindCue(edition, sound, slot, 0);
	if(cue)
		*pending = (PendingSound_t){cue, thread, thread->id, edition};
}

void StoryHaptics_PlaySound(const Thread_t* thread, int slot, int played)
{
	if((unsigned)(slot - STORY_SOUND_FIRST) >= STORY_SOUND_COUNT)
		return;
	PendingSound_t* pending = &gPending[slot - STORY_SOUND_FIRST];
	PendingSound_t event = *pending;
	*pending = (PendingSound_t){0};
	if(!event.cue || !played || event.thread != thread || event.id != thread->id || !CanDispatch() ||
		SoundEdition(thread, PLAY_OPCODE) != event.edition ||
		FindCue(event.edition, event.cue->sound, slot, 0) != event.cue)
		return;
	DispatchCue(event.cue);
}

void StoryHaptics_UnloadSound(int slot)
{
	if((unsigned)(slot - STORY_SOUND_FIRST) < STORY_SOUND_COUNT)
		gPending[slot - STORY_SOUND_FIRST] = (PendingSound_t){0};
}

static void VisualCue(const Thread_t* thread, StoryCueKind_t kind)
{
	if(!CanDispatch())
		return;
	const ModuleNode_t* module = Thread_OpcodeModule(thread);
	if(!module || module->size != 22960 || strcmp(module->name, "scrgrp1._bp") ||
		(kind == CUE_FLASH && thread->opIP - module->base != FILTER_SHOW_OPCODE))
		return;
	for(int edition = 0; edition < 2; ++edition)
	{
		const StoryCue_t* cue = FindCue(edition, 0, 0, kind);
		if(cue && Thread_ModuleFingerprint(thread, module) == (edition ? 0xd7d5a25bu : 0x9eb9ca22u))
		{
			DispatchCue(cue);
			return;
		}
	}
}

void StoryHaptics_Flash(const Thread_t* thread)
{
	VisualCue(thread, CUE_FLASH);
}

void StoryHaptics_Quake(const Thread_t* thread)
{
	VisualCue(thread, CUE_QUAKE);
}
