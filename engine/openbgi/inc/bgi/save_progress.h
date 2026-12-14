/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BGI_SAVE_PROGRESS_H
#define BGI_SAVE_PROGRESS_H

#include "bgi/common.h"

typedef enum SaveProgressMode
{
	SAVE_PROGRESS_OFF,
	SAVE_PROGRESS_CURRENT_PLAYTHROUGH,
	SAVE_PROGRESS_CHAPTER_COMPLETION
} SaveProgressMode_t;

typedef struct SaveProgress
{
	SaveProgressMode_t mode;
	unsigned completed, total, percent;
} SaveProgress_t;

enum { SAVE_SLOT_PAYLOAD = 0x38500, SAVE_SLOT_HISTORY_LIMIT = 4 * 1024 * 1024,
	SAVE_SLOT_HISTORY_FOOTER = 20, SAVE_SLOT_SCENARIO_NAME = 32 };

typedef struct SaveSlotHistory
{
	const uint8_t* flags;
	uint32_t bits, profile;
} SaveSlotHistory_t;

/* Inspect the native SDC payload and optional mobile read history. The
 * returned flag vector borrows the input buffer. Sizes exclude the preview. */
uint32_t SaveProgress_SlotPayload(const uint8_t* encoded, uint32_t size, SaveSlotHistory_t* history);
int SaveProgress_SlotScene(const uint8_t* encoded, uint32_t size, char name[SAVE_SLOT_SCENARIO_NAME]);
uint32_t SaveProgress_WriteHistory(uint8_t* encoded, uint32_t nativeSize, uint32_t capacity,
	uint32_t profile, const uint8_t* flags, uint32_t bits);

/* Resolve the preview for a numbered save in the active edition/profile.
 * Missing or unrecognized metadata produces an empty result. */
SaveProgress_t SaveProgress_Resolve(SaveProgressMode_t mode, int steam, unsigned slot);
int SaveProgress_Label(const SaveProgress_t* progress, int japanese, char* text, size_t capacity);

#endif
