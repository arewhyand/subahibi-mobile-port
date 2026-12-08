/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BGI_SAVE_PROGRESS_LINE_H
#define BGI_SAVE_PROGRESS_LINE_H

#include "bgi/gfx/bitmap.h"
#include "bgi/save_progress.h"

int SaveProgressLine_Render(Bmp_t* art, const SaveProgress_t* progress, const char* face, int japanese);

#endif
