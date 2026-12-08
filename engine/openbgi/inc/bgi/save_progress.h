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

/* Resolve the preview for a numbered save in the active edition/profile.
 * Missing or unrecognized metadata produces an empty result. */
SaveProgress_t SaveProgress_Resolve(SaveProgressMode_t mode, int steam, unsigned slot);
int SaveProgress_Label(const SaveProgress_t* progress, int japanese, char* text, size_t capacity);

#endif
