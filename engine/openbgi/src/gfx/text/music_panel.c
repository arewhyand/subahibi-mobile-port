/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/engine.h"
#include "bgi/gfx/portrait_panel.h"
#include "bgi/gfx/window.h"
#include "bgi/panel.h"
#include "bgi/vm.h"
#include <string.h>

void MusicPanel_Start(const Thread_t* thread, ButtonPanel_t* panel, const SpriteDesc_t* desc)
{
	if((!gMobileReading && !gMobileJapanese) || !desc->modal || desc->groupCount != 2 ||
		desc->groups[0].count != 39 || desc->groups[1].count != 1 || panel->total != 40 ||
		!panel->win->frame.pixels || panel->win->frame.w != 1280 || panel->win->frame.h != 960)
		return;
	const ModuleNode_t* module = Thread_OpcodeModule(thread);
	if(!module || strcmp(module->name, "omakemusic._bp") != 0 || thread->opIP - module->base != 0x16b)
		return;
	uint32_t fingerprint = Thread_ModuleFingerprint(thread, module);
	int steam = module->size == 2800 && fingerprint == 0x0836eadbu;
	if(steam || (module->size == 2656 && fingerprint == 0x07911088u))
		ExtrasPanel_Start(panel, EXTRAS_MUSIC, steam);
}

void MusicPanel_TrackChosen(const ButtonPanel_t* panel, int group, int track, int flag)
{
	if(group == 0 && track >= 0 && flag)
		ExtrasPanel_SetTrack(panel, track);
}
