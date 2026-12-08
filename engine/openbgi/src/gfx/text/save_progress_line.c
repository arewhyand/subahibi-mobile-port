/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/gfx/portrait_panel.h"
#include "bgi/gfx/save_progress_line.h"

int SaveProgressLine_Render(Bmp_t* art, const SaveProgress_t* progress, const char* face, int japanese)
{
	char label[128];
	return SaveProgress_Label(progress, japanese, label, sizeof label) &&
		PortraitPanel_RenderCaption(art, face, 1, label, 36, 0x00202932u, 0x00f5f5f3u);
}
