/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BGI_GFX_SCENE_EDGES_H_
#define BGI_GFX_SCENE_EDGES_H_

#include "bgi/gfx/bitmap.h"
#include "bgi/mobile_viewport.h"

const Bmp_t* SceneEdges_RepairFrame(Bmp_t* scratch, const Bmp_t* artwork, int top, int bottom, int repairSides);
const Bmp_t* SceneEdges_FeatherPortrait(Bmp_t* scratch, const Bmp_t* artwork,
	const Bmp_t* backdrop, MobileViewport_t output, MobileViewport_t picture);

/* The story frame while no reading panel is present. NULL for native menus
 * and presentations that do not use the scene-derived background. */
const Bmp_t* Reading_NativeSceneArtwork(void);

#endif
