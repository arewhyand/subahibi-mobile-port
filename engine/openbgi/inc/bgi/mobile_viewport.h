/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BGI_MOBILE_VIEWPORT_H
#define BGI_MOBILE_VIEWPORT_H

#include <stdint.h>

typedef struct
{
	int x, y, width, height;
} MobileViewport_t;

/* Reserve physical display insets before fitting the authored picture. */
MobileViewport_t MobileViewport_Inset(MobileViewport_t region, int left, int top, int right, int bottom);
MobileViewport_t MobileViewport_CenterLandscape(MobileViewport_t output, MobileViewport_t safe);

/* Fit the entire picture into the supplied output region, in output pixels. */
MobileViewport_t MobileViewport_Fit(int picture_width, int picture_height, MobileViewport_t region);
/* Extend the cropped startup frame to the output edges using its outer rows and columns.
 * Pass nine entries for each array. Empty output pieces are omitted. */
int MobileViewport_StartupPieces(int width, int height, MobileViewport_t output, MobileViewport_t fit,
	MobileViewport_t* source, MobileViewport_t* destination);
MobileViewport_t MobileViewport_AspectCrop(int width, int height, MobileViewport_t target);
int MobileViewport_LandscapeCanvas(MobileViewport_t output, MobileViewport_t safe, MobileViewport_t* region);
MobileViewport_t MobileViewport_LandscapeConfirmation(int width, int height, MobileViewport_t safe);

/* Place a gameplay control beside the picture. A narrow side margin can use
 * a smaller control while preserving the minimum touch width. */
MobileViewport_t MobileViewport_Controls(MobileViewport_t region, MobileViewport_t picture,
	int width, int min_width, int height, int gap);
MobileViewport_t MobileViewport_HandedControls(MobileViewport_t region, MobileViewport_t picture,
	int width, int min_width, int height, int gap, int left_hand);

/* The game-authored row opens when the pointer rests at this picture position. */
void MobileViewport_RowPoint(int picture_width, int picture_height, int* x, int* y);

/* Convert a point into picture coordinates. Returns 0 outside the fitted picture. */
int MobileViewport_PicturePoint(MobileViewport_t fit, int picture_width, int picture_height, int* x, int* y);

typedef struct ReadingLayout
{
	MobileViewport_t picture, panel, controls, source;
} ReadingLayout_t;

/* Arrange the uncut artwork, reflowed dialogue and controls inside the portrait safe area. */
int Reading_Layout(ReadingLayout_t* layout, MobileViewport_t safe, int pictureWidth, int pictureHeight,
	int panelWidth, int panelHeight, int controlsWidth, int controlsHeight, int gap);
int Reading_AuthoredLayout(ReadingLayout_t* layout, MobileViewport_t safe, int pictureWidth, int pictureHeight,
	int panelWidth, int panelHeight, int gap);

/* Centre the chapter index and the entire map together. Short portrait
 * regions can fit a smaller map while keeping the index at its full width. */
int Chapter_Layout(ReadingLayout_t* layout, MobileViewport_t safe, int pictureWidth, int pictureHeight,
	int panelWidth, int panelHeight, int gap);

#define CHAPTER_MAP_SERIAL 0x80000000u
#define PORTRAIT_KEY_CONFIG_SERIAL 0xe0000000u
#define PORTRAIT_SETTINGS_SERIAL 0xc0000000u
#define HUD_EDITOR_SERIAL 0xd0000000u
#define PORTRAIT_TITLE_SERIAL 0x40000000u
#define PORTRAIT_COVER_TITLE_SERIAL 0x50000000u
#define PORTRAIT_GAMEPLAY_SERIAL 0x60000000u
#define CONFIRMATION_SERIAL 0x20000000u
#define CONFIRMATION_SAVE_GRID_FLAG 0x01000000u
#define CONFIRMATION_GAMEPLAY_FLAG 0x02000000u
enum { PORTRAIT_CONFIRMATION_INSET_DIVISOR = 10 };
#define ROUTE_CHOICE_SERIAL 0x10000000u
#define PORTRAIT_MUSIC_SERIAL 0x08000000u
#define EXTRAS_PANEL_SERIAL 0x0c000000u
#define PORTRAIT_SAVE_SERIAL 0x04000000u
#define PORTRAIT_SAVE_GRID_FLAG 0x02000000u
#define PORTRAIT_BACKLOG_SERIAL 0x01800000u
#define LANDSCAPE_ORIENTATION_SERIAL 0x03000000u
#define LANDSCAPE_SETTINGS_FULL_BLEED 0x00800000u
#define LANDSCAPE_SAVE_TRANSFER 0x00400000u
#define LANDSCAPE_SETTINGS_LIST 0x00200000u
int PortraitPanel_IsChapterMap(uint32_t serial);
int PortraitPanel_IsKeyConfig(uint32_t serial);
int PortraitPanel_IsSettings(uint32_t serial);
int PortraitPanel_IsHudEditor(uint32_t serial);
int PortraitPanel_IsActionMenu(uint32_t serial);
int PortraitPanel_IsCoverTitle(uint32_t serial);
int PortraitPanel_IsGameplayMenu(uint32_t serial);
int PortraitPanel_IsConfirmation(uint32_t serial);
int PortraitPanel_IsSaveGridConfirmation(uint32_t serial);
int PortraitPanel_IsComposedConfirmation(uint32_t serial);
int PortraitPanel_IsStandaloneConfirmation(uint32_t serial);
int PortraitPanel_IsRouteChoice(uint32_t serial);
int PortraitPanel_IsMusic(uint32_t serial);
int PortraitPanel_IsExtras(uint32_t serial);
int PortraitPanel_IsSave(uint32_t serial);
int PortraitPanel_IsSaveGrid(uint32_t serial);
int PortraitPanel_IsBacklog(uint32_t serial);
int PortraitPanel_IsOrientation(uint32_t serial);
int PortraitPanel_IsLandscapeSettings(uint32_t serial);
int PortraitPanel_IsLandscapeFullBleed(uint32_t serial);
MobileViewport_t RouteChoice_DefaultPanel(MobileViewport_t safe, MobileViewport_t picture,
	int panelWidth, int panelHeight);
int RouteChoice_Layout(ReadingLayout_t* layout, MobileViewport_t safe, int pictureWidth, int pictureHeight,
	int panelWidth, int panelHeight, int controlsWidth, int controlsHeight, int gap);
int PortraitPanel_Layout(ReadingLayout_t* layout, uint32_t serial, MobileViewport_t safe,
	int pictureWidth, int pictureHeight, int panelWidth, int panelHeight, int gap);

#endif
