/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/mobile_viewport.h"
#include "bgi/common.h"
#include "bgi/gfx/hud_layout.h"
#include <stdint.h>

MobileViewport_t MobileViewport_Inset(MobileViewport_t region, int left, int top, int right, int bottom)
{
	if(left < 0 || top < 0 || right < 0 || bottom < 0 ||
		(int64_t)left + right >= region.width || (int64_t)top + bottom >= region.height)
		return region;
	return (MobileViewport_t){region.x + left, region.y + top,
		region.width - left - right, region.height - top - bottom};
}

MobileViewport_t MobileViewport_CenterLandscape(MobileViewport_t output, MobileViewport_t safe)
{
	if(output.width <= output.height || safe.width <= 0 || safe.height <= 0)
		return safe;
	int left = safe.x - output.x;
	int right = output.width - safe.width - left;
	/* Keep the landscape center fixed when a camera cutout changes sides. */
	return left < right ? MobileViewport_Inset(safe, right - left, 0, 0, 0) :
		MobileViewport_Inset(safe, 0, 0, left - right, 0);
}

static int RoundRatio(int64_t numerator, int denominator)
{
	return (int)((numerator + denominator / 2) / denominator);
}

MobileViewport_t MobileViewport_Fit(int picture_width, int picture_height, MobileViewport_t region)
{
	MobileViewport_t fit = {0, 0, 0, 0};
	int64_t horizontal, vertical;
	if(picture_width <= 0 || picture_height <= 0 || region.width <= 0 || region.height <= 0)
		return fit;
	horizontal = (int64_t)region.width * picture_height;
	vertical = (int64_t)region.height * picture_width;
	if(horizontal <= vertical)
	{
		fit.width = region.width;
		fit.height = RoundRatio(horizontal, picture_width);
	}
	else
	{
		fit.width = RoundRatio(vertical, picture_height);
		fit.height = region.height;
	}
	fit.x = region.x + (region.width - fit.width + 1) / 2;
	fit.y = region.y + (region.height - fit.height + 1) / 2;
	return fit;
}

int MobileViewport_StartupPieces(int width, int height, MobileViewport_t output, MobileViewport_t fit,
	MobileViewport_t* source, MobileViewport_t* destination)
{
	if(width <= 0 || height <= 0 || fit.width <= 0 || fit.height <= 0)
		return 0;
	int left = width / 80, right = width - left;
	int top = height / 80, bottom = height - top;
	int sx[] = {left, left, right - 1}, sw[] = {1, right - left, 1};
	int sy[] = {top, top, bottom - 1}, sh[] = {1, bottom - top, 1};
	int dx[] = {output.x, fit.x, fit.x + fit.width};
	int dy[] = {output.y, fit.y, fit.y + fit.height};
	int dw[] = {fit.x - output.x, fit.width, output.x + output.width - dx[2]};
	int dh[] = {fit.y - output.y, fit.height, output.y + output.height - dy[2]};
	int pieces = 0;
	for(int row = 0; row < 3; ++row)
		for(int col = 0; col < 3; ++col)
			if(dw[col] > 0 && dh[row] > 0)
			{
				source[pieces] = (MobileViewport_t){sx[col], sy[row], sw[col], sh[row]};
				destination[pieces++] = (MobileViewport_t){dx[col], dy[row], dw[col], dh[row]};
			}
	return pieces;
}

MobileViewport_t MobileViewport_AspectCrop(int width, int height, MobileViewport_t target)
{
	return MobileViewport_Fit(target.width, target.height, (MobileViewport_t){0, 0, width, height});
}

int MobileViewport_LandscapeCanvas(MobileViewport_t output, MobileViewport_t safe, MobileViewport_t* region)
{
	if(output.height <= 0 || output.width <= output.height || safe.width <= 0 || safe.height <= 0)
		return 0;
	int width = RoundRatio((int64_t)output.width * 960, output.height);
	*region = (MobileViewport_t){
		RoundRatio((int64_t)(safe.x - output.x) * width, output.width),
		RoundRatio((int64_t)(safe.y - output.y) * 960, output.height),
		RoundRatio((int64_t)safe.width * width, output.width),
		RoundRatio((int64_t)safe.height * 960, output.height)};
	return width;
}

MobileViewport_t MobileViewport_LandscapeConfirmation(int width, int height, MobileViewport_t safe)
{
	/* Match the original confirmation scale relative to the 960-line
	 * canvas, independently of the extra width available for the menus. */
	int plate = RoundRatio((int64_t)safe.height * width, 960);
	if(plate < safe.width)
	{
		safe.x += (safe.width - plate) / 2;
		safe.width = plate;
	}
	return MobileViewport_Fit(width, height, safe);
}

MobileViewport_t MobileViewport_Controls(MobileViewport_t region, MobileViewport_t picture,
	int width, int min_width, int height, int gap)
{
	int right = region.x + region.width, bottom = region.y + region.height;
	int picture_right = picture.x + picture.width, picture_bottom = picture.y + picture.height;
	int side_width = right - picture_right;
	if(min_width <= 0 || min_width > width || height <= 0 || gap < 0 || picture.width <= 0 || picture.height <= 0)
		return (MobileViewport_t){0, 0, 0, 0};
	if(bottom - picture_bottom >= height + 2 * gap && region.width >= width + 2 * gap)
		return (MobileViewport_t){right - width - gap, picture_bottom + gap, width, height};
	if(region.height >= height + 2 * gap)
	{
		int side_gap = side_width >= min_width + 2 * gap ? gap : gap / 3;
		int side_button = side_width - 2 * side_gap;
		if(side_button > width)
			side_button = width;
		if(side_button >= min_width)
			return (MobileViewport_t){right - side_button - side_gap, bottom - height - gap, side_button, height};
	}
	return (MobileViewport_t){0, 0, 0, 0};
}

void MobileViewport_RowPoint(int picture_width, int picture_height, int* x, int* y)
{
	*x = (int)((int64_t)picture_width * 222 / 1280);
	*y = (int)((int64_t)picture_height * 928 / 960);
}

MobileViewport_t MobileViewport_HandedControls(MobileViewport_t region, MobileViewport_t picture,
	int width, int min_width, int height, int gap, int left_hand)
{
	int across = region.x * 2 + region.width;
	if(left_hand)
		picture.x = across - picture.x - picture.width;
	MobileViewport_t controls = MobileViewport_Controls(region, picture, width, min_width, height, gap);
	if(left_hand && controls.width)
		controls.x = across - controls.x - controls.width;
	return controls;
}

int MobileViewport_PicturePoint(MobileViewport_t fit, int picture_width, int picture_height, int* x, int* y)
{
	int64_t px = (int64_t)*x - fit.x, py = (int64_t)*y - fit.y;
	if(px < 0 || py < 0 || px >= fit.width || py >= fit.height)
		return 0;
	*x = (int)(px * picture_width / fit.width);
	*y = (int)(py * picture_height / fit.height);
	return 1;
}

int Reading_Layout(ReadingLayout_t* layout, MobileViewport_t safe, int pictureWidth, int pictureHeight,
	int panelWidth, int panelHeight, int controlsWidth, int controlsHeight, int gap)
{
	*layout = (ReadingLayout_t){0};
	if(safe.width >= safe.height || panelWidth <= 0 || panelHeight <= 0 || gap < 0 || safe.width <= 2 * gap)
		return 0;

	MobileViewport_t panel = {safe.x + gap, 0, safe.width - 2 * gap, 0};
	panel.height = (int)(((int64_t)panel.width * panelHeight + panelWidth - 1) / panelWidth);
	int controlsFit = controlsWidth > 0 && controlsHeight > 0 && controlsWidth <= panel.width;
	MobileViewport_t artworkArea = safe;
	artworkArea.height -= panel.height + 3 * gap + (controlsFit ? controlsHeight + gap : 0);
	MobileViewport_t picture = MobileViewport_Fit(pictureWidth, pictureHeight, artworkArea);
	if(!picture.width || !picture.height)
		return 0;

	/* Reserve room for a few lines when centring the reading stack. Short
	 * beats share one artwork anchor, while longer text can use that room. */
	int room = artworkArea.height - picture.height;
	int extra = panel.width / 3 - panel.height;
	if(extra > 0)
		room -= extra;
	picture.y = safe.y + gap + (room > 0 ? room / 2 : 0);
	panel.y = safe.y + safe.height - gap - panel.height;
	MobileViewport_t controls = {0};
	if(controlsFit)
		controls = (MobileViewport_t){safe.x + safe.width - controlsWidth - gap,
			panel.y - gap - controlsHeight, controlsWidth, controlsHeight};

	*layout = (ReadingLayout_t){.picture = picture, .panel = panel, .controls = controls};
	return 1;
}

int Reading_AuthoredLayout(ReadingLayout_t* layout, MobileViewport_t safe, int pictureWidth, int pictureHeight,
	int panelWidth, int panelHeight, int gap)
{
	/* BGI can resize or hide the message band while a scene is changing. */
	if(panelWidth <= 0 || panelHeight <= 0 ||
		!Reading_Layout(layout, safe, pictureWidth, pictureHeight, 3, 1, 0, 0, gap))
		return 0;
	/* Lower the scene toward the dialogue while keeping one anchor for
	 * hidden dialogue and full-height menus. Reserve room on short screens. */
	int readingTop = safe.y + safe.height - safe.width / 3;
	int headroom = readingTop - (layout->picture.y + layout->picture.height) - gap;
	int lowerBy = safe.width / 18;
	if(headroom > 0)
		layout->picture.y += lowerBy < headroom ? lowerBy : headroom;
	/* The full-height native gameplay menu shares the artwork anchor. */
	if(panelHeight == pictureHeight)
	{
		layout->panel = safe;
		return 1;
	}
	/* Preserve the original inset around narrower message windows. */
	int width = panelWidth > 1 && panelWidth < pictureWidth ?
		RoundRatio((int64_t)safe.width * panelWidth, pictureWidth) : safe.width;
	layout->panel = (MobileViewport_t){safe.x + (safe.width - width) / 2, 0, width,
		RoundRatio((int64_t)width * panelHeight, panelWidth)};
	layout->panel.y = safe.y + safe.height - layout->panel.height;
	return 1;
}

int Chapter_Layout(ReadingLayout_t* layout, MobileViewport_t safe, int pictureWidth, int pictureHeight,
	int panelWidth, int panelHeight, int gap)
{
	*layout = (ReadingLayout_t){0};
	if(safe.width >= safe.height || panelWidth <= 0 || panelHeight <= 0 || gap < 0 || safe.width <= 2 * gap)
		return 0;
	MobileViewport_t panel = {safe.x + gap, 0, safe.width - 2 * gap, 0};
	panel.height = (int)(((int64_t)panel.width * panelHeight + panelWidth - 1) / panelWidth);
	MobileViewport_t area = safe;
	area.height -= panel.height + 3 * gap;
	MobileViewport_t picture = MobileViewport_Fit(pictureWidth, pictureHeight, area);
	if(!picture.width || !picture.height)
		return 0;
	picture.y = safe.y + (safe.height - picture.height - panel.height - gap) / 2;
	panel.y = picture.y + picture.height + gap;
	*layout = (ReadingLayout_t){.picture = picture, .panel = panel};
	return 1;
}

int PortraitPanel_IsChapterMap(uint32_t serial)
{
	return (serial & 0xe0000000u) == CHAPTER_MAP_SERIAL;
}

int PortraitPanel_IsKeyConfig(uint32_t serial)
{
	return (serial & 0xe0000000u) == PORTRAIT_KEY_CONFIG_SERIAL;
}

int PortraitPanel_IsSettings(uint32_t serial)
{
	return (serial & 0xe0000000u) == PORTRAIT_SETTINGS_SERIAL;
}

int PortraitPanel_IsHudEditor(uint32_t serial)
{
	return (serial & 0xf0000000u) == HUD_EDITOR_SERIAL;
}

int PortraitPanel_IsActionMenu(uint32_t serial)
{
	return (serial & 0xc0000000u) == PORTRAIT_TITLE_SERIAL;
}

int PortraitPanel_IsCoverTitle(uint32_t serial)
{
	return (serial & 0xf0000000u) == PORTRAIT_COVER_TITLE_SERIAL;
}

int PortraitPanel_IsGameplayMenu(uint32_t serial)
{
	return (serial & 0xe0000000u) == PORTRAIT_GAMEPLAY_SERIAL;
}

int PortraitPanel_IsConfirmation(uint32_t serial)
{
	return (serial & 0xe0000000u) == CONFIRMATION_SERIAL;
}

int PortraitPanel_IsComposedConfirmation(uint32_t serial)
{
	return PortraitPanel_IsConfirmation(serial) && (serial & (CONFIRMATION_SAVE_GRID_FLAG | CONFIRMATION_GAMEPLAY_FLAG));
}

int PortraitPanel_IsStandaloneConfirmation(uint32_t serial)
{
	return PortraitPanel_IsConfirmation(serial) && !PortraitPanel_IsComposedConfirmation(serial);
}

int PortraitPanel_IsSaveGridConfirmation(uint32_t serial)
{
	return PortraitPanel_IsConfirmation(serial) && (serial & CONFIRMATION_SAVE_GRID_FLAG);
}

int PortraitPanel_IsRouteChoice(uint32_t serial)
{
	return (serial & 0xf0000000u) == ROUTE_CHOICE_SERIAL;
}

int PortraitPanel_IsMusic(uint32_t serial)
{
	return (serial & 0xfc000000u) == PORTRAIT_MUSIC_SERIAL;
}

int PortraitPanel_IsExtras(uint32_t serial)
{
	return (serial & 0xfc000000u) == EXTRAS_PANEL_SERIAL;
}

int PortraitPanel_IsSave(uint32_t serial)
{
	return (serial & 0xfc000000u) == PORTRAIT_SAVE_SERIAL;
}

int PortraitPanel_IsSaveGrid(uint32_t serial)
{
	return PortraitPanel_IsSave(serial) && (serial & PORTRAIT_SAVE_GRID_FLAG);
}

int PortraitPanel_IsBacklog(uint32_t serial)
{
	return (serial & 0xff800000u) == PORTRAIT_BACKLOG_SERIAL;
}

int PortraitPanel_IsOrientation(uint32_t serial)
{
	return (serial & 0xff000000u) == LANDSCAPE_ORIENTATION_SERIAL;
}

int PortraitPanel_IsLandscapeSettings(uint32_t serial)
{
	return PortraitPanel_IsOrientation(serial) && (serial & LANDSCAPE_SETTINGS_LIST) != 0;
}

int PortraitPanel_IsLandscapeFullBleed(uint32_t serial)
{
	return (PortraitPanel_IsLandscapeSettings(serial) && (serial & LANDSCAPE_SETTINGS_FULL_BLEED)) ||
		PortraitPanel_IsCoverTitle(serial) || PortraitPanel_IsSaveGrid(serial) || PortraitPanel_IsSaveGridConfirmation(serial) ||
		PortraitPanel_IsExtras(serial) || PortraitPanel_IsChapterMap(serial);
}

MobileViewport_t RouteChoice_DefaultPanel(MobileViewport_t safe, MobileViewport_t picture,
	int panelWidth, int panelHeight)
{
	/* Anchor the authored stack just above the artwork's midpoint, clear of the dock. */
	int portrait = safe.width < safe.height;
	int margin = picture.width / (portrait ? 42 : 12);
	MobileViewport_t area = MobileViewport_Inset(picture, margin, picture.height / 10,
		margin, picture.height / 4);
	int right = BGI_MIN(area.x + area.width, safe.x + safe.width);
	int bottom = BGI_MIN(area.y + area.height, safe.y + safe.height);
	area.x = BGI_MAX(area.x, safe.x);
	area.y = BGI_MAX(area.y, safe.y);
	area.width = right - area.x;
	area.height = bottom - area.y;
	MobileViewport_t panel = MobileViewport_Fit(panelWidth, panelHeight, area);
	int top = picture.y + picture.height * 45 / 100 - panel.height / 2;
	panel.y = BGI_MAX(area.y, BGI_MIN(top, bottom - panel.height));
	return panel;
}

int RouteChoice_Layout(ReadingLayout_t* layout, MobileViewport_t safe, int pictureWidth, int pictureHeight,
	int panelWidth, int panelHeight, int controlsWidth, int controlsHeight, int gap)
{
	int portrait = safe.width < safe.height;
	*layout = (ReadingLayout_t){0};
	if(portrait)
	{
		if(!Reading_AuthoredLayout(layout, safe, pictureWidth, pictureHeight, 3, 1, gap))
			return 0;
	}
	else
		layout->picture = MobileViewport_Fit(pictureWidth, pictureHeight, safe);
	if(!layout->picture.width || !layout->picture.height)
		return 0;
	layout->panel = HudLayout_ChoiceViewport(safe,
		RouteChoice_DefaultPanel(safe, layout->picture, panelWidth, panelHeight), portrait);
	if(!layout->panel.width || !layout->panel.height)
		return 0;
	/* The existing phone menu shortcut must never cover a choice row. */
	int below = BGI_MAX(layout->panel.y + layout->panel.height, layout->picture.y + layout->picture.height) + gap;
	MobileViewport_t controls;
	if(portrait && controlsWidth > 0 && controlsHeight > 0 && controlsWidth + gap * 2 <= safe.width &&
		below + controlsHeight + gap <= safe.y + safe.height)
		controls = (MobileViewport_t){safe.x + safe.width - controlsWidth - gap, below, controlsWidth, controlsHeight};
	else
		controls = MobileViewport_Controls(safe, layout->picture,
			controlsWidth, controlsHeight, controlsHeight, gap);
	if(controls.width && (controls.x + controls.width <= layout->panel.x ||
		layout->panel.x + layout->panel.width <= controls.x ||
		controls.y + controls.height <= layout->panel.y ||
		layout->panel.y + layout->panel.height <= controls.y))
		layout->controls = controls;
	return 1;
}

int PortraitPanel_Layout(ReadingLayout_t* layout, uint32_t serial, MobileViewport_t safe,
	int pictureWidth, int pictureHeight, int panelWidth, int panelHeight, int gap)
{
	if(safe.width >= safe.height && PortraitPanel_IsLandscapeFullBleed(serial))
	{
		*layout = (ReadingLayout_t){.panel = safe};
		return safe.width > 0 && safe.height > 0;
	}
	if(PortraitPanel_IsOrientation(serial))
	{
		if(pictureWidth <= 0 || pictureHeight <= 0)
			return 0;
		MobileViewport_t pic = MobileViewport_Fit(pictureWidth, pictureHeight, safe);
		*layout = (ReadingLayout_t){.picture = pic, .panel = pic};
		return pic.width > 0 && pic.height > 0;
	}
	if(PortraitPanel_IsHudEditor(serial))
	{
		*layout = (ReadingLayout_t){.panel = safe};
		return safe.width > 0 && safe.height > 0;
	}
	if(PortraitPanel_IsSettings(serial) || PortraitPanel_IsCoverTitle(serial) ||
		PortraitPanel_IsSaveGrid(serial) || PortraitPanel_IsComposedConfirmation(serial) || PortraitPanel_IsBacklog(serial) ||
		PortraitPanel_IsExtras(serial) || PortraitPanel_IsChapterMap(serial))
	{
		*layout = (ReadingLayout_t){0};
		if(safe.width <= 0 || safe.width >= safe.height)
			return 0;
		layout->panel = safe;
		return 1;
	}
	if(PortraitPanel_IsConfirmation(serial))
	{
		int span = safe.width < safe.height ? safe.width : safe.height;
		*layout = (ReadingLayout_t){0};
		if(gap < 0 || gap >= span / 2)
			return 0;
		int sides = safe.width < safe.height ? safe.width / PORTRAIT_CONFIRMATION_INSET_DIVISOR : gap;
		MobileViewport_t area = MobileViewport_Inset(safe, sides, gap, sides, gap);
		if(area.width > area.height)
		{
			area.x += (area.width - area.height) / 2;
			area.width = area.height;
		}
		layout->picture = MobileViewport_Fit(pictureWidth, pictureHeight, safe);
		layout->panel = safe.width >= safe.height ? MobileViewport_LandscapeConfirmation(panelWidth, panelHeight, safe) :
			MobileViewport_Fit(panelWidth, panelHeight, area);
		return layout->picture.width > 0 && layout->panel.width > 0 && layout->panel.height > 0;
	}
	if(PortraitPanel_IsSave(serial))
	{
		*layout = (ReadingLayout_t){0};
		if(safe.width >= safe.height)
			return 0;
		layout->panel = MobileViewport_Fit(panelWidth, panelHeight, safe);
		return layout->panel.width > 0 && layout->panel.height > 0;
	}
	if(!PortraitPanel_IsKeyConfig(serial))
		return Chapter_Layout(layout, safe, pictureWidth, pictureHeight, panelWidth, panelHeight, gap);
	*layout = (ReadingLayout_t){0};
	if(safe.width >= safe.height || gap < 0 || gap >= safe.width / 2)
		return 0;
	layout->panel = MobileViewport_Fit(panelWidth, panelHeight, MobileViewport_Inset(safe, gap, gap, gap, gap));
	return layout->panel.width > 0 && layout->panel.height > 0;
}
