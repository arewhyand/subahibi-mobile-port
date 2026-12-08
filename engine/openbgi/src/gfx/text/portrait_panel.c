/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/gfx.h"
#include "bgi/engine.h"
#include "bgi/os.h"
#include "bgi/gfx/chapter.h"
#include "bgi/gfx/backlog_panel.h"
#include "bgi/gfx/bmpops.h"
#include "bgi/gfx/gfxmgr.h"
#include "bgi/gfx/hud_layout.h"
#include "bgi/gfx/portrait_panel.h"
#include "bgi/gfx/window.h"
#include "bgi/input.h"
#include "bgi/mobile_viewport.h"
#include "bgi/panel.h"
#include "bgi/strutil.h"
#include <string.h>

const char* MobileLabel_Text(MobileLabel_t label, char* buffer, size_t capacity)
{
	if(!gMobileJapanese || !label.ja)
		return label.en;
	if(gTextUtf8)
		return label.ja;
	return OS_Utf8ToSjis(label.ja, buffer, capacity) ? buffer : label.en;
}

static const char* PadGlyphText(MobilePadFamily_t family, int button)
{
	static const char* const face[][4] = {
		[PAD_FAMILY_XBOX] = {"A", "B", "X", "Y"},
		[PAD_FAMILY_NINTENDO] = {"B", "A", "Y", "X"}
	};
	static const char* const common[] = {"-", "+", "L1", "R1", "L3", "R3", "^", "v", "<", ">", "L2", "R2"};
	if(button < PAD_SHARE)
		return face[family][button];
	if(family == PAD_FAMILY_XBOX)
	{
		if(button == PAD_L1) return "LB";
		if(button == PAD_R1) return "RB";
		if(button == PAD_L2) return "LT";
		if(button == PAD_R2) return "RT";
	}
	if(family == PAD_FAMILY_NINTENDO)
	{
		if(button == PAD_L1) return "L";
		if(button == PAD_R1) return "R";
		if(button == PAD_L2) return "ZL";
		if(button == PAD_R2) return "ZR";
	}
	return common[button - PAD_SHARE];
}

static void CenterPadLetter(Bmp_t* mark, const char* text, uint32_t ink)
{
	int size = mark->w;
	int raster = 2 * size;
	int type = raster * (text[1] ? 51 : 69) / 100;
	Bmp_t glyph = {0}, caption = {0}, mask = {0};
	FontRaster_t* font = FontRaster_New();
	if(font && FontRaster_Init(font, FontNames_Resolve("Arial"), type, 0, 1, 0, 16) == 0 &&
		Bmp_Alloc(&glyph, font->cellW, type, PM_ARGB32) &&
		Bmp_Alloc(&caption, 2 * raster, 2 * raster, PM_ARGB32) && Bmp_Alloc(&mask, size, size, PM_ARGB32))
	{
		Bmp_Clear(&caption, NULL);
		PortraitPanel_Label(&caption, font, &glyph, text,
			&(Rect_t){0, 0, caption.w - 1, caption.h - 1}, raster / 2, ink);
		Rect_t bounds = {caption.w, caption.h, -1, -1};
		int64_t mass = 0, momentX = 0, momentY = 0;
		for(int y = 0; y < caption.h; ++y)
		{
			const uint8_t* row = caption.pixels + y * caption.pitch;
			for(int x = 0; x < caption.w; ++x)
			{
				int coverage = row[4 * x + 3];
				if(!coverage)
					continue;
				bounds.l = BGI_MIN(bounds.l, x);
				bounds.t = BGI_MIN(bounds.t, y);
				bounds.r = BGI_MAX(bounds.r, x);
				bounds.b = y;
				mass += coverage;
				momentX += x * coverage;
				momentY += y * coverage;
			}
		}
		if(mass)
		{
			/* Balance the ink and its outer bounds, then place the glyph
			 * on a half-pixel grid so mismatched pixel parity cannot pull it off center. */
			int x = (bounds.l + bounds.r + (int)((2 * momentX + mass / 2) / mass) - 2 * (raster - 1) + 2) / 4;
			int y = (bounds.t + bounds.b + (int)((2 * momentY + mass / 2) / mass) - 2 * (raster - 1) + 2) / 4;
			x = BGI_MAX(0, BGI_MIN(caption.w - raster, x));
			y = BGI_MAX(0, BGI_MIN(caption.h - raster, y));
			for(int row = 0; row < size; ++row)
			{
				const uint8_t* a = caption.pixels + (y + 2 * row) * caption.pitch + 4 * x + 3;
				const uint8_t* b = a + caption.pitch;
				uint32_t* to = (uint32_t*)(mask.pixels + row * mask.pitch);
				for(int col = 0; col < size; ++col, a += 8, b += 8)
					to[col] = (uint32_t)((a[0] + a[4] + b[0] + b[4] + 2) / 4) << 24 | ink;
			}
			Bmp_Blit(mark, 0, 0, &mask, 1, 0);
		}
	}
	Bmp_Free(&mask);
	Bmp_Free(&caption);
	Bmp_Free(&glyph);
	if(font)
		FontRaster_Delete(font);
}

int PortraitPanel_PadGlyphForFamily(Bmp_t* dst, MobileViewport_t cell, MobilePadFamily_t family, int button, uint32_t ink)
{
	if(family <= PAD_FAMILY_AUTO || family > PAD_FAMILY_GENERIC || (unsigned)button >= PAD_BUTTONS || !dst || !dst->pixels)
		return 0;
	int size = BGI_MIN(cell.width, cell.height);
	if(size < 10)
		return 0;
	int left = cell.x + (cell.width - size) / 2, top = cell.y + (cell.height - size) / 2;
	Bmp_t mark;
	if(!Bmp_Alloc(&mark, size, size, PM_ARGB32))
		return 0;
	Bmp_Clear(&mark, NULL);
	int ps = family == PAD_FAMILY_PLAYSTATION && button < PAD_SHARE;
	int genericFace = family == PAD_FAMILY_GENERIC && button < PAD_SHARE;
	int ring = size * 9 / 10;
	int lightInk = ink == 0x00ffffffu;
	int rim = ring + (lightInk ? 2 : 0);
	uint32_t glass = lightInk ? 0x90374955u : 0x28556576u;
	int core = size * 52 / 100;
	int thin = BGI_MAX(2, size / 12) * 2;
	for(int y = 0; y < size; ++y)
	{
		uint32_t* row = (uint32_t*)(mark.pixels + y * mark.pitch);
		for(int x = 0; x < size; ++x)
		{
			int dx = 2 * x - size + 1, dy = 2 * y - size + 1;
			int d = dx * dx + dy * dy;
			if(d <= ring * ring)
				row[x] = d >= (ring - thin) * (ring - thin) ? 0xda000000u | ink : glass;
			else if(d <= rim * rim)
				row[x] = 0x9223333eu;
			if(genericFace)
			{
				static const int positions[4][2] = {{0, 1}, {1, 0}, {-1, 0}, {0, -1}};
				int spread = BGI_MAX(3, size * 31 / 100);
				for(int i = 0; i < 4; ++i)
				{
					int mx = dx - spread * positions[i][0], my = dy - spread * positions[i][1];
					int radius = BGI_MAX(2, size * (i == button ? 22 : 14) / 100);
					if(mx * mx + my * my <= radius * radius)
						row[x] = (i == button ? 0xff000000u : 0x78000000u) | ink;
				}
			}
			int shapeY = button == PAD_NORTH ? dy + core / 3 : dy;
			if(!ps || abs(dx) > core || abs(shapeY) > core)
				continue;
			int stroke = 0;
			switch(button)
			{
				case PAD_SOUTH: stroke = abs(abs(dx) - abs(dy)) < thin; break;
				case PAD_EAST: stroke = d <= core * core && d >= (core - thin) * (core - thin); break;
				case PAD_WEST: stroke = abs(dx) > core - thin || abs(dy) > core - thin; break;
				case PAD_NORTH:
					stroke = abs(shapeY - core) < thin || abs(abs(dx) * 2 - shapeY - core) < 2 * thin;
					break;
			}
			if(stroke)
				row[x] = 0xff000000u | ink;
		}
	}
	if(!ps && !genericFace)
		CenterPadLetter(&mark, PadGlyphText(family, button), ink);
	Bmp_Blit(dst, left, top, &mark, 1, 0);
	Bmp_Free(&mark);
	return 1;
}

int PortraitPanel_PadGlyph(Bmp_t* dst, MobileViewport_t cell, int button, uint32_t ink)
{
	return MobilePad_IsActive() && PortraitPanel_PadGlyphForFamily(dst, cell, MobilePad_EffectiveFamily(), button, ink);
}

/* The original button plates use horizontal shading, including their
 * transparency. Continue that shade through the replaced ink. */
void PortraitPanel_ClearCaption(Bmp_t* art, Rect_t caption)
{
	int width = caption.r - caption.l + 2;
	for(int y = caption.t; y <= caption.b; ++y)
	{
		uint8_t* row = art->pixels + y * art->pitch;
		const uint8_t* left = row + (caption.l - 1) * 4;
		const uint8_t* right = row + (caption.r + 1) * 4;
		for(int x = caption.l; x <= caption.r; ++x)
		{
			int k = x - caption.l + 1;
			for(int c = 0; c < 4; ++c)
				row[x * 4 + c] = (uint8_t)((left[c] * (width - k) + right[c] * k + width / 2) / width);
		}
	}
}

void PortraitPanel_ButtonContent(MobileViewport_t plate, int captionWidth, int glyphSize, int glyphFirst,
	MobileViewport_t* label, MobileViewport_t* glyph)
{
	int inset = BGI_MAX(3, plate.height / 9);
	int available = BGI_MAX(0, plate.width - 2 * inset);
	if(glyphSize)
		glyphSize = BGI_MIN(glyphSize, BGI_MAX(0, available - captionWidth - 4));
	int gap = glyphSize ? BGI_MAX(4, glyphSize / 5) : 0;
	int width = BGI_MAX(0, BGI_MIN(captionWidth, available - glyphSize - gap));
	int left = plate.x + (plate.width - width - gap - glyphSize) / 2;
	*label = (MobileViewport_t){left + (glyphFirst ? glyphSize + gap : 0), plate.y, width, plate.height};
	*glyph = (MobileViewport_t){left + (glyphFirst ? 0 : width + gap),
		plate.y + (plate.height - glyphSize) / 2, glyphSize, glyphSize};
}

int PortraitPanel_BoundButtonArt(Bmp_t* out, const Bmp_t* art, Rect_t caption, int button, uint32_t ink)
{
	int width = caption.r - caption.l + 1;
	MobileViewport_t label, glyph;
	PortraitPanel_ButtonContent((MobileViewport_t){0, 0, art->w, art->h},
		width, art->h * 3 / 5, 0, &label, &glyph);
	if(!MobilePad_IsActive() || button == PAD_UNBOUND || art->bpp != 4 || glyph.width < 10 ||
		caption.l < 1 || caption.r >= art->w - 1 || caption.t < 0 || caption.b >= art->h ||
		width < 1 || caption.b < caption.t || label.width != width ||
		!Bmp_Alloc(out, art->w, art->h, art->mode))
		return 0;
	/* Move the entire authored caption, including its original edge pixels.
	 * Every state uses the same source rectangle and combined group width. */
	Bmp_CopyRect(out, art);
	PortraitPanel_ClearCaption(out, caption);
	for(int y = caption.t; y <= caption.b; ++y)
		memcpy(out->pixels + y * out->pitch + label.x * 4,
			art->pixels + y * art->pitch + caption.l * 4, (size_t)width * 4);
	PortraitPanel_PadGlyph(out, glyph, button, ink);
	return 1;
}

typedef struct LocalizedCaption
{
	const char* text;
	int size;
	uint32_t ink;
	Bmp_t bitmap;
} LocalizedCaption_t;

static LocalizedCaption_t gLocalizedCaptions[48];
static unsigned gLocalizedCaptionNext;

void PortraitPanel_ClearLocalizedCaptions(void)
{
	for(unsigned i = 0; i < BGI_COUNTOF(gLocalizedCaptions); ++i)
		Bmp_Free(&gLocalizedCaptions[i].bitmap);
	memset(gLocalizedCaptions, 0, sizeof gLocalizedCaptions);
	gLocalizedCaptionNext = 0;
}

static const Bmp_t* LocalizedCaption(const char* japanese, int size, uint32_t ink)
{
	for(unsigned i = 0; i < BGI_COUNTOF(gLocalizedCaptions); ++i)
	{
		LocalizedCaption_t* caption = &gLocalizedCaptions[i];
		if(caption->bitmap.pixels && caption->size == size && caption->ink == ink &&
			strcmp(caption->text, japanese) == 0)
			return &caption->bitmap;
	}
	LocalizedCaption_t* caption = &gLocalizedCaptions[gLocalizedCaptionNext++ % BGI_COUNTOF(gLocalizedCaptions)];
	Bmp_Free(&caption->bitmap);
	char encoded[96];
	const char* text = MobileLabel_Text((MobileLabel_t){japanese, japanese}, encoded, sizeof encoded);
	if(!PortraitPanel_RenderCaption(&caption->bitmap, "sans", 0, text, size, ink, ink))
		return NULL;
	caption->text = japanese;
	caption->size = size;
	caption->ink = ink;
	return &caption->bitmap;
}

/* Keep the original plate and state art while replacing baked Latin text. */
int PortraitPanel_LocalizedButtonArt(Bmp_t* out, const Bmp_t* art, Rect_t caption,
	const char* japanese, int button, int glyphFirst, uint32_t ink)
{
	if(!gMobileJapanese || !japanese || art->bpp != 4 || caption.l < 1 || caption.r >= art->w - 1 ||
		caption.t < 0 || caption.b >= art->h || caption.l > caption.r || caption.t > caption.b)
		return 0;
	int size = BGI_MAX(10, art->h * 3 / 5);
	const Bmp_t* label = LocalizedCaption(japanese, size, ink);
	if(!label || !Bmp_Alloc(out, art->w, art->h, art->mode))
		return 0;
	Bmp_CopyRect(out, art);
	PortraitPanel_ClearCaption(out, caption);
	MobileViewport_t content, glyph;
	int glyphSize = MobilePad_IsActive() && button != PAD_UNBOUND ? size : 0;
	int labelWidth = BGI_MIN(label->w - 8, art->w - glyphSize - 18);
	PortraitPanel_ButtonContent((MobileViewport_t){0, 0, art->w, art->h}, labelWidth, glyphSize,
		glyphFirst, &content, &glyph);
	Bmp_t writing = *label;
	Bmp_Crop(&writing, &(Rect_t){4, 1, label->w - 5, label->h - 2});
	MobileViewport_t fit = MobileViewport_Fit(writing.w, writing.h, content);
	if(fit.width > 0 && fit.height > 0)
		PortraitPanel_Stamp(out, &writing, fit.x, fit.y, fit.width, fit.height);
	if(glyph.width > 0)
		PortraitPanel_PadGlyph(out, glyph, button, ink);
	return 1;
}

int PortraitPanel_BackButtonArt(Bmp_t* out, const Bmp_t* art, int steam, uint32_t ink)
{
	int control = MobilePad_GetBinding(PAD_BACK);
	int backlog = art->w == (steam ? 160 : 162) && art->h == (steam ? 35 : 36);
	int extras = art->w == (steam ? 168 : 169) && art->h == (steam ? 43 : 44);
	if((backlog || extras) && PortraitPanel_LocalizedButtonArt(out, art,
		(Rect_t){26, 7, art->w - 24, art->h - 7}, "戻る", control, 1, ink))
		return 1;
	if(!MobilePad_IsActive() || control == PAD_UNBOUND || art->bpp != 4 || (!backlog && !extras))
		return 0;
	if(steam)
		return PortraitPanel_BoundButtonArt(out, art,
			(Rect_t){40, backlog ? 7 : 8, backlog ? 121 : 129, art->h - 7}, control, ink);
	if(!Bmp_Alloc(out, art->w, art->h, art->mode))
		return 0;
	Bmp_CopyRect(out, art);
	int size = art->h * 3 / 5;
	/* The FVHD caption has an authored arrow socket to the left. */
	Rect_t socket = backlog ? (Rect_t){34, 7, 60, 28} : (Rect_t){28, 9, 60, 34};
	PortraitPanel_ClearCaption(out, socket);
	int left = (socket.l + socket.r + 1 - size) / 2;
	PortraitPanel_PadGlyph(out, (MobileViewport_t){left, (art->h - size) / 2, size, size}, control, ink);
	return 1;
}

void PortraitPanel_PadAura(Bmp_t* dst, MobileViewport_t cell, int steam)
{
	if(!MobilePad_IsActive() || cell.width <= 0 || cell.height <= 0)
		return;
	Rect_t rect = {cell.x, cell.y, cell.x + cell.width - 1, cell.y + cell.height - 1};
	Bmp_t view = *dst;
	Bmp_Crop(&view, &rect);
	if(view.w <= 0 || view.h <= 0)
		return;
	if(MobilePad_ConfirmHeld())
	{
		Blit_TintKeepAlpha(&view, &view, steam ? 0x003d656fu : 0x004e4348u, 72);
		return;
	}
	uint32_t tint = steam ? 0x00b8ddebu : 0x00d2c6e3u;
	Blit_Tint(&view, &view, tint, 37);
	/* Settings glass has thin bright edges and a transparent center. */
	const Rect_t edges[] = {{0,0,view.w-1,0},{0,view.h-1,view.w-1,view.h-1}};
	for(int i = 0; i < 2; ++i)
	{
		Bmp_t edge = view;
		Bmp_Crop(&edge, &edges[i]);
		Blit_Tint(&edge, &edge, tint, 156);
	}
}

int PortraitPanel_Active(const ButtonPanel_t* p)
{
	if(!p || !gWindowsShown || gWindowsLevel != 0 || !gGfx || !p->started || !p->inputEnabled)
		return 0;
	DispObj_t* window = &p->win->obj;
	uint32_t key = window->vt->sortKey(window);
	return window->visible && window->enabled && DispObj_EffectiveLevel(window) == 0 &&
		key >= Gfx_GetDrawLimit(gGfx) && InputFocus_IsTop(key);
}

int PortraitPanel_Decide(ButtonPanel_t* p, int button)
{
	if(!PortraitPanel_Active(p) || !Panel_Allowed())
		return 0;
	for(const PanelEvent_t* event = p->evHead.next; event; event = event->next)
		if(event->msg == 0x10000006)
			return 0;
	if(button == -1)
		return PANEL_VT(p)->decide(p, -1, 1);
	if(button < 0 || button >= p->total)
		return 0;
	const PanelInfo_t* info = &p->buttons[button];
	if(!info->hasBitmap || !info->button->enabled || !PANEL_VT(p)->canDecide(p, info->group, info->index) ||
		!PANEL_VT(p)->decide(p, button, 1))
		return 0;
	if(p->selectOnDecide)
		PANEL_VT(p)->setSelection(p, info->group, info->index);
	if(PANEL_VT(p)->finishOnDecide(p))
		p->started = 0;
	else
		ButtonPanel_SetCurrentGroup(p, info->group);
	return 1;
}

void PortraitPanel_LabelTracked(Bmp_t* dst, FontRaster_t* font, Bmp_t* glyphBitmap, const char* text,
	const Rect_t* cell, int inset, uint32_t color, int tracking)
{
	int left = cell->l + inset, right = cell->r + 1 - inset;
	int type = font->size;
	int lineTop = cell->t + (cell->b - cell->t + 1 - (strchr(text, '\n') ? 2 * type : type)) / 2;
	int pen = left * gAaScale;
	for(const char* ch = text; *ch; )
	{
		if(*ch == '\n')
		{
			lineTop += type;
			pen = left * gAaScale;
			++ch;
			continue;
		}
		uint32_t code;
		int length = TextGetChar(&code, ch);
		if(length <= 0)
			break;
		int advance = OS_FontCharAdvance(font->os, ch, length);
		if(code != ' ')
		{
			Glyph_t glyph;
			Font_PaintGlyph(glyphBitmap, &glyph, (int)code, font, color);
			int origin = (pen + gAaScale / 2) / gAaScale;
			int x = origin + glyph.left;
			if(x < right)
			{
				Bmp_t crop = *glyphBitmap;
				const Rect_t area = {glyph.left, 0, BGI_MIN(glyph.right, right - origin - 1), type - 1};
				Bmp_Crop(&crop, &area);
				Bmp_Blit(dst, x, lineTop, &crop, 1, 0);
			}
		}
		pen += (advance > 0 ? advance : gAaScale * type / 3) + tracking * gAaScale;
		ch += length;
	}
}

void PortraitPanel_Label(Bmp_t* dst, FontRaster_t* font, Bmp_t* glyphBitmap, const char* text,
	const Rect_t* cell, int inset, uint32_t color)
{
	PortraitPanel_LabelTracked(dst, font, glyphBitmap, text, cell, inset, color, 0);
}

int PortraitPanel_RenderCaption(Bmp_t* art, const char* face, int bold, const char* text, int size,
	uint32_t ink, uint32_t outline)
{
	FontRaster_t* font = FontRaster_New();
	if(FontRaster_Init(font, FontNames_Resolve(face), size, 0, bold, 0, 128))
	{
		FontRaster_Delete(font);
		return 0;
	}
	int advance = 0;
	for(const char* ch = text; *ch; )
	{
		uint32_t code;
		int chars = TextGetChar(&code, ch);
		if(chars <= 0)
			break;
		int glyphAdvance = OS_FontCharAdvance(font->os, ch, chars);
		advance += glyphAdvance > 0 ? glyphAdvance : gAaScale * size / 3;
		ch += chars;
	}
	int width = (advance + gAaScale - 1) / gAaScale + 12;
	Bmp_t glyph;
	int ok = Bmp_Alloc(&glyph, font->cellW, size, PM_ARGB32);
	if(ok)
	{
		ok = Bmp_Alloc(art, width, size + 10, PM_ARGB32);
		if(ok)
		{
			Bmp_Clear(art, NULL);
			if(outline != ink)
			{
				for(int x = -1; x <= 1; ++x)
					for(int y = -1; y <= 1; ++y)
						if(x || y)
							PortraitPanel_Label(art, font, &glyph, text,
								&(Rect_t){3 + x, y, width - 3 + x, art->h - 1 + y}, 3, outline);
			}
			PortraitPanel_Label(art, font, &glyph, text, &(Rect_t){3, 0, width - 3, art->h - 1}, 3, ink);
		}
		Bmp_Free(&glyph);
	}
	FontRaster_Delete(font);
	return ok;
}

int PortraitPanel_Stamp(Bmp_t* dst, const Bmp_t* src, int x, int y, int w, int h)
{
	Bmp_t scaled;
	if(!Bmp_Alloc(&scaled, w, h, src->mode))
		return 0;
	Blit_Scale(&scaled, src, (w << 16) / src->w, (h << 16) / src->h);
	int result = Bmp_Blit(dst, x, y, &scaled, src->mode == PM_ARGB32 ? 1 : 0, 0);
	Bmp_Free(&scaled);
	return result == 0;
}

void PortraitPanel_Viewport(MobileViewport_t output, MobileViewport_t safe, int gap)
{
	SettingsPanel_Viewport(output, safe);
	SettingsPanel_CompositionGap(gap);
	ConfirmationPanel_Viewport(output, safe);
	SavePanel_Viewport(output, safe);
	BacklogPanel_Viewport(output, safe);
	ChapterPanel_Viewport(output, safe);
	HudLayout_Viewport(output, safe);
	ActionMenu_Viewport(output, safe);
	ExtrasPanel_Viewport(output, safe);
	Reading_TitleViewport(output, safe);
}

int PortraitPanel_Pointer(uint32_t serial, int phase, int x, int y)
{
	if(PortraitPanel_IsRouteChoice(serial))
		return RouteChoice_Pointer(serial, phase, x, y);
	if(PortraitPanel_IsConfirmation(serial))
		return ConfirmationPanel_Pointer(serial, phase, x, y);
	if(PortraitPanel_IsHudEditor(serial))
		return HudLayout_Pointer(serial, phase, x, y);
	if(PortraitPanel_IsCoverTitle(serial))
		return ActionMenu_Pointer(serial, phase, x, y);
	if(PortraitPanel_IsChapterMap(serial))
		return ChapterPanel_Pointer(serial, phase, x, y);
	if(PortraitPanel_IsBacklog(serial))
		return BacklogPanel_Pointer(serial, phase, x, y);
	if(PortraitPanel_IsSaveGrid(serial))
		return SavePanel_Pointer(serial, phase, x, y);
	if(PortraitPanel_IsExtras(serial))
		return ExtrasPanel_Pointer(serial, phase, x, y);
	return SettingsPanel_Pointer(serial, phase, x, y);
}

void PortraitPanel_Tap(uint32_t serial, int x, int y)
{
	if(PortraitPanel_IsHudEditor(serial))
		return;
	if(PortraitPanel_IsSettings(serial))
		SettingsPanel_Tap(serial, x, y);
	else if(PortraitPanel_IsOrientation(serial))
		SettingsPanel_OrientationTap(serial, x, y);
	else if(PortraitPanel_IsKeyConfig(serial))
		KeyConfigPanel_Tap(serial, x, y);
	else if(PortraitPanel_IsConfirmation(serial))
		ConfirmationPanel_Tap(serial, x, y);
	else if(PortraitPanel_IsRouteChoice(serial))
		RouteChoice_Tap(serial, x, y);
	else if(PortraitPanel_IsActionMenu(serial))
		ActionMenu_Tap(serial, x, y);
	else if(PortraitPanel_IsExtras(serial))
		ExtrasPanel_Pointer(serial, CONFIG_POINTER_CLICK, x, y);
	else if(PortraitPanel_IsSave(serial))
		SavePanel_Tap(serial, x, y);
	else if(PortraitPanel_IsChapterMap(serial))
		ChapterPanel_Pointer(serial, CONFIG_POINTER_CLICK, x, y);
}
