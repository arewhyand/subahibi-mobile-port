/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/mobile_viewport.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
	MobileViewport_t phonePortrait = {0, 0, 1320, 2868};
	MobileViewport_t portrait = MobileViewport_Fit(1280, 960, phonePortrait);
	MobileViewport_t controls = MobileViewport_Controls((MobileViewport_t){0, 0, 1320, 2868}, portrait,
		336, 225, 144, 36);
	MobileViewport_t screen = {0, 0, 2868, 1320};
	MobileViewport_t landscape = MobileViewport_Fit(1280, 960, MobileViewport_Inset(screen, 186, 0, 186, 63));
	MobileViewport_t compact = {0, 0, 1334, 750};
	MobileViewport_t compact_picture = MobileViewport_Fit(1280, 960, compact);
	MobileViewport_t compact_controls = MobileViewport_Controls(compact, compact_picture, 224, 150, 96, 24);
	MobileViewport_t compact_safe = MobileViewport_Inset(compact, 71, 0, 0, 0);
	MobileViewport_t compact_cutout_picture = MobileViewport_Fit(1280, 960, compact_safe);
	MobileViewport_t compact_cutout_controls = MobileViewport_Controls(compact_safe, compact_cutout_picture, 224, 96, 96, 24);
	ReadingLayout_t reading;
	int x, y;

	assert(portrait.x == 0 && portrait.y == 939 && portrait.width == 1320 && portrait.height == 990);
	assert(controls.x == 948 && controls.y == 1965 && controls.width == 336 && controls.height == 144);
	x = 660; y = 1434;
	assert(MobileViewport_PicturePoint(portrait, 1280, 960, &x, &y) && x == 640 && y == 480);
	x = 1319; y = 1928;
	assert(MobileViewport_PicturePoint(portrait, 1280, 960, &x, &y) && x == 1279 && y == 959);
	x = 50; y = 938;
	assert(!MobileViewport_PicturePoint(portrait, 1280, 960, &x, &y) && x == 50 && y == 938);

	assert(landscape.x == 596 && landscape.y == 0 && landscape.width == 1676 && landscape.height == 1257);
	for(int side = 0; side < 2; ++side)
	{
		MobileViewport_t safe = MobileViewport_Inset(screen, side ? 0 : 186, 0, side ? 186 : 0, 63);
		MobileViewport_t picture = MobileViewport_Fit(1280, 960, MobileViewport_CenterLandscape(screen, safe));
		assert(picture.x == landscape.x && picture.width == landscape.width);
		assert(picture.y == landscape.y && picture.height == landscape.height);
	}
	MobileViewport_t portraitSafe = MobileViewport_Inset(phonePortrait, 0, 186, 12, 63);
	MobileViewport_t safe = MobileViewport_CenterLandscape(phonePortrait, portraitSafe);
	assert(safe.x == portraitSafe.x && safe.width == portraitSafe.width);
	assert(safe.y == portraitSafe.y && safe.height == portraitSafe.height);
	assert(compact_controls.x == 1175 && compact_controls.y == 630 && compact_controls.width == 151);
	assert(compact_controls.x > compact_picture.x + compact_picture.width);
	assert(MobileViewport_Controls(compact, compact_picture, 224, 96, 96, 24).width == 119);
	assert(!MobileViewport_Controls(compact, compact_picture, 224, 160, 96, 24).width);
	assert(compact_cutout_controls.x == 1211 && compact_cutout_controls.width == 115);
	assert(compact_cutout_controls.x > compact_cutout_picture.x + compact_cutout_picture.width);
	x = 2272; y = 600;
	assert(!MobileViewport_PicturePoint(landscape, 1280, 960, &x, &y));
	x = 1434; y = 628;
	assert(MobileViewport_PicturePoint(landscape, 1280, 960, &x, &y) && x == 640 && y == 479);
	assert(!MobileViewport_Fit(1280, 960, (MobileViewport_t){0, 0, 0, 0}).width);
	assert(MobileViewport_Inset(screen, 2000, 0, 900, 0).width == screen.width);
	assert(!MobileViewport_Controls(screen, screen, 336, 225, 144, 36).width);
	assert(Reading_Layout(&reading, (MobileViewport_t){0, 186, 1320, 2580}, 1280, 960, 704, 390, 336, 144, 36));
	assert(reading.picture.width == 1320 && reading.picture.height == 990 && reading.picture.y == 527);
	assert(reading.panel.y > reading.picture.y + reading.picture.height);
	assert(reading.controls.y > reading.picture.y + reading.picture.height);
	assert(reading.controls.y + reading.controls.height + 36 == reading.panel.y);
	assert(reading.panel.y + reading.panel.height == 186 + 2580 - 36);
	assert(Reading_Layout(&reading, (MobileViewport_t){0, 0, 375, 667}, 1280, 960, 704, 390, 112, 48, 12));
	assert(reading.controls.y + reading.controls.height + 12 == reading.panel.y);
	assert(reading.panel.y + reading.panel.height == 667 - 12);
	assert(!Reading_Layout(&reading, screen, 1280, 960, 704, 390, 336, 144, 36));

	MobileViewport_t readingSafe = {9, 28, 375, 630};
	assert(Reading_Layout(&reading, readingSafe, 1280, 960, 3, 1, 0, 0, 12));
	MobileViewport_t centered = reading.picture;
	assert(Reading_AuthoredLayout(&reading, readingSafe, 1280, 960, 1280, 332, 12));
	assert(reading.picture.y == centered.y + readingSafe.width / 18);
	assert(reading.picture.width == centered.width && reading.picture.height == centered.height);
	assert(reading.panel.x == 9 && reading.panel.width == 375);
	assert(reading.panel.y + reading.panel.height == readingSafe.y + readingSafe.height);
	MobileViewport_t authoredPicture = reading.picture;
	assert(Reading_AuthoredLayout(&reading, readingSafe, 1280, 960, 1, 1, 12));
	assert(reading.picture.y == authoredPicture.y && reading.picture.height == authoredPicture.height);
	assert(Reading_AuthoredLayout(&reading, readingSafe, 1280, 960, 1204, 350, 12));
	assert(reading.picture.y == authoredPicture.y && reading.picture.height == authoredPicture.height);
	assert(reading.panel.x == 20 && reading.panel.width == 353);
	assert(Reading_AuthoredLayout(&reading, readingSafe, 1280, 960, 571, 960, 12));
	assert(reading.picture.y == authoredPicture.y && reading.picture.height == authoredPicture.height);
	assert(reading.panel.x == readingSafe.x && reading.panel.y == readingSafe.y);
	assert(reading.panel.width == readingSafe.width && reading.panel.height == readingSafe.height);
	assert(Reading_Layout(&reading, readingSafe, 1280, 960, 704, 100, 112, 48, 12));
	MobileViewport_t shortPicture = reading.picture;
	assert(shortPicture.y > readingSafe.y + 12);
	assert(Reading_Layout(&reading, readingSafe, 1280, 960, 704, 208, 112, 48, 12));
	assert(reading.picture.y == shortPicture.y && reading.picture.height == shortPicture.height);
	assert(reading.panel.y + reading.panel.height == readingSafe.y + readingSafe.height - 12);

	MobileViewport_t lowPortrait = {0, 30, 375, 482};
	assert(Reading_Layout(&reading, lowPortrait, 1280, 960, 704, 400, 112, 48, 12));
	assert(reading.picture.width < lowPortrait.width && reading.picture.height * 4 == reading.picture.width * 3);
	assert(reading.picture.y >= lowPortrait.y + 12);
	assert(reading.panel.width == 351);
	assert(reading.picture.y + reading.picture.height + 12 <= reading.controls.y);
	assert(reading.panel.y + reading.panel.height + 12 == lowPortrait.y + lowPortrait.height);
	assert(!Reading_Layout(&reading, (MobileViewport_t){0, 0, 375, 400}, 1280, 960, 704, 900, 112, 48, 12));

	assert(Chapter_Layout(&reading, (MobileViewport_t){0, 0, 375, 667}, 1280, 960, 760, 480, 12));
	assert(reading.picture.width == 375 && reading.picture.height == 281);
	assert(reading.panel.width == 351 && reading.panel.height == 222);
	assert(reading.picture.y == 76 && reading.panel.y == 369 && reading.controls.width == 0);
	assert(Chapter_Layout(&reading, (MobileViewport_t){0, 20, 375, 460}, 1280, 960, 760, 480, 12));
	assert(reading.picture.width == 269 && reading.picture.height == 202);
	assert(reading.picture.y == 32 && reading.panel.y == 246 && reading.panel.height == 222);
	assert(!Chapter_Layout(&reading, compact, 1280, 960, 760, 480, 12));
	assert(PortraitPanel_IsRouteChoice(ROUTE_CHOICE_SERIAL + 1));
	assert(!PortraitPanel_IsRouteChoice(0x80000001u) && !PortraitPanel_IsRouteChoice(CONFIRMATION_SERIAL));
	assert(RouteChoice_Layout(&reading, (MobileViewport_t){0, 0, 375, 667}, 1280, 960, 760, 224, 112, 48, 12));
	assert(reading.picture.width == 375 && reading.picture.height == 281);
	/* Portrait choices use a picture.width / 42 side margin (landscape keeps / 12). */
	assert(reading.panel.x == 8 && reading.panel.width == 359 && reading.panel.height == 106);
	assert(reading.panel.y + reading.panel.height / 2 == reading.picture.y + reading.picture.height * 45 / 100);
	assert(reading.controls.width == 112 && reading.controls.y == reading.picture.y + reading.picture.height + 12);
	assert(reading.controls.y + reading.controls.height + 12 <= 667);
	assert(RouteChoice_Layout(&reading, compact, 1280, 960, 760, 224, 112, 48, 12));
	assert(reading.panel.x >= reading.picture.x && reading.panel.y >= reading.picture.y);
	assert(reading.panel.x + reading.panel.width <= reading.picture.x + reading.picture.width);
	assert(reading.panel.y + reading.panel.height <= reading.picture.y + reading.picture.height * 3 / 4);
	assert(reading.panel.y + reading.panel.height / 2 == reading.picture.y + reading.picture.height * 45 / 100);
	assert(reading.panel.height == (reading.panel.width * 224 + 380) / 760);
	assert(PortraitPanel_IsKeyConfig(PORTRAIT_KEY_CONFIG_SERIAL | 7u));
	assert(PortraitPanel_IsSettings(PORTRAIT_SETTINGS_SERIAL | 7u));
	assert(!PortraitPanel_IsSettings(PORTRAIT_KEY_CONFIG_SERIAL | 7u));
	assert(PortraitPanel_Layout(&reading, PORTRAIT_SETTINGS_SERIAL,
		(MobileViewport_t){0, 0, 375, 667}, 1280, 960, 720, 1281, 12));
	assert(reading.panel.width == 375 && reading.panel.height == 667 && reading.picture.width == 0);
	assert(!PortraitPanel_Layout(&reading, PORTRAIT_SETTINGS_SERIAL, compact, 1280, 960, 720, 1281, 12));
	assert(PortraitPanel_Layout(&reading, PORTRAIT_KEY_CONFIG_SERIAL,
		(MobileViewport_t){0, 0, 375, 667}, 1280, 960, 760, 1000, 12));
	assert(reading.panel.width == 351 && reading.panel.height == 462 && reading.picture.width == 0);
	assert(!PortraitPanel_Layout(&reading, PORTRAIT_KEY_CONFIG_SERIAL, compact, 1280, 960, 760, 1000, 12));
	assert(PortraitPanel_Layout(&reading, CONFIRMATION_SERIAL,
		(MobileViewport_t){0, 0, 375, 667}, 1280, 960, 480, 250, 12));
	assert(reading.picture.height == 281 && reading.panel.width == 301 && reading.panel.height == 157);
	assert(reading.panel.y + reading.panel.height / 2 == 333 && reading.controls.width == 0);
	assert(PortraitPanel_Layout(&reading, CONFIRMATION_SERIAL | CONFIRMATION_GAMEPLAY_FLAG,
		(MobileViewport_t){0, 0, 375, 667}, 1280, 960, 720, 1281, 12));
	assert(reading.panel.width == 375 && reading.panel.height == 667 && reading.picture.width == 0);
	assert(PortraitPanel_Layout(&reading, CONFIRMATION_SERIAL,
		(MobileViewport_t){0, 0, 667, 375}, 1280, 960, 480, 250, 12));
	assert(reading.picture.width == 500 && reading.panel.width == 188 && reading.panel.height == 98);
	assert(reading.panel.x + reading.panel.width / 2 == 333);
	MobileViewport_RowPoint(1280, 960, &x, &y);
	assert(x == 222 && y == 928);

	/* Left-hand controls mirror the right-hand placement across the region. */
	MobileViewport_t leftControls = MobileViewport_HandedControls(compact, compact_picture, 224, 150, 96, 24, 1);
	assert(leftControls.x == 8 && leftControls.y == compact_controls.y);
	assert(leftControls.width == compact_controls.width && leftControls.height == compact_controls.height);
	assert(leftControls.x + leftControls.width <= compact_picture.x);
	/* A one-sided compact cutout keeps the uncut landscape picture centred. */
	MobileViewport_t centeredCutout = MobileViewport_Fit(1280, 960, MobileViewport_CenterLandscape(compact, compact_safe));
	assert(centeredCutout.x == compact_picture.x && centeredCutout.width == compact_picture.width);
	assert(centeredCutout.y == compact_picture.y && centeredCutout.height == compact_picture.height);

	/* The landscape canvas is 960 logical lines high, independent of the raster. */
	MobileViewport_t canvasSafe;
	MobileViewport_t notchedSafe = MobileViewport_CenterLandscape(screen, MobileViewport_Inset(screen, 186, 0, 0, 63));
	assert(MobileViewport_LandscapeCanvas(screen, notchedSafe, &canvasSafe) == 2086);
	assert(canvasSafe.x == 135 && canvasSafe.y == 0 && canvasSafe.width == 1815 && canvasSafe.height == 914);
	assert(2086 - canvasSafe.x - canvasSafe.width - canvasSafe.x <= 1);
	MobileViewport_t android = {0, 0, 2400, 1080};
	MobileViewport_t androidSafe = MobileViewport_CenterLandscape(android, MobileViewport_Inset(android, 100, 0, 0, 0));
	assert(MobileViewport_LandscapeCanvas(android, androidSafe, &canvasSafe) == 2133);
	assert(canvasSafe.x == 89 && canvasSafe.width == 1955 && canvasSafe.y == 0 && canvasSafe.height == 960);
	assert(canvasSafe.x + canvasSafe.width + canvasSafe.x == 2133);
	assert(MobileViewport_LandscapeCanvas(compact, compact, &canvasSafe) == 1708);
	assert(canvasSafe.x == 0 && canvasSafe.width == 1708 && canvasSafe.height == 960);
	assert(!MobileViewport_LandscapeCanvas(phonePortrait, portraitSafe, &canvasSafe));

	/* The startup frame extends its cropped edge rows and columns to the output edges. */
	MobileViewport_t source[9], destination[9];
	int pieces = MobileViewport_StartupPieces(1280, 960, phonePortrait, portrait, source, destination);
	assert(pieces == 3);
	assert(source[0].x == 16 && source[0].y == 12 && source[0].width == 1248 && source[0].height == 1);
	assert(destination[0].x == 0 && destination[0].y == 0 && destination[0].width == 1320 && destination[0].height == 939);
	assert(source[1].x == 16 && source[1].y == 12 && source[1].width == 1248 && source[1].height == 936);
	assert(destination[1].x == portrait.x && destination[1].y == portrait.y);
	assert(destination[1].width == portrait.width && destination[1].height == portrait.height);
	assert(source[2].y == 947 && source[2].height == 1);
	assert(destination[2].y == 1929 && destination[2].height == 939);
	pieces = MobileViewport_StartupPieces(1280, 960, screen, landscape, source, destination);
	assert(pieces == 6);
	int64_t covered = 0;
	for(int i = 0; i < pieces; ++i)
	{
		assert(destination[i].x >= 0 && destination[i].y >= 0);
		assert(destination[i].x + destination[i].width <= screen.width);
		assert(destination[i].y + destination[i].height <= screen.height);
		covered += (int64_t)destination[i].width * destination[i].height;
	}
	assert(covered == (int64_t)screen.width * screen.height);
	assert(source[3].x == 16 && source[3].y == 947 && source[3].width == 1 && source[3].height == 1);
	assert(destination[3].x == 0 && destination[3].y == 1257 && destination[3].width == 596 && destination[3].height == 63);
	assert(MobileViewport_StartupPieces(1280, 960, landscape, landscape, source, destination) == 1);
	assert(!MobileViewport_StartupPieces(1280, 960, screen, (MobileViewport_t){0}, source, destination));
	puts("mobile viewport: ok");
	return 0;
}
