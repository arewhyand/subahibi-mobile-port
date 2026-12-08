/*
 * This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * layout.c - the entry points of the rich text layout (inc/bgi/gfx/text.h):
 *            Text_LayoutH / Text_LayoutV lay a string out into a text layer
 *            at the cursor, Text_DrawToBitmap into a whole bitmap; and the
 *            RichState list every layout produces
 *
 * These are the immediate layouts: the string is laid out, the readings
 * placed, the lines aligned and everything blitted in one call.  The paced
 * output (src/wait/wait_text.c) calls the same cores through its vtable
 * and reveals the nodes itself.
 */
#include "layout_internal.h"
#include "bgi/gfx/window.h"

/* Measure positioned glyphs, including ruby and outlines, before drawing an
 * enlarged row. Zero leaves the original bitmap intact for a normal draw. */
static int GlyphInkHeight(const Bmp_t* glyph)
{
	if(glyph->mode != PM_ARGB32)
		return glyph->h;
	for(int y = glyph->h - 1; y >= 0; --y)
	{
		const uint32_t* row = (const uint32_t*)(glyph->pixels + y * glyph->pitch);
		for(int x = 0; x < glyph->w; ++x)
			if(row[x] >> 24)
				return y + 1;
	}
	return 0;
}

static int BitmapTextExtent(const Bmp_t* dst, const RichState_t* rich, int left, int top, int height,
	const BitmapTextFit_t* fit)
{
	if(!rich->head)
		return 0;
	int right = fit->widthLimit ? BGI_MIN(dst->w, left + fit->widthLimit) : dst->w;
	for(const RichChar_t* c = rich->head; c; c = c->next)
	{
		if(c->x < 0 || c->x + c->glyph.w > right || c->y < top)
			return 0;
		int glyphHeight = fit->inkOnly ? GlyphInkHeight(&c->glyph) : c->glyph.h;
		height = BGI_MAX(height, c->y - top + glyphHeight);
	}
	return top + height <= dst->h && (!fit->heightLimit || height <= fit->heightLimit) ? height : 0;
}

/* the immediate layout used by Window_DrawText: parse the "word\reading"
 * lines of `tags` into a private dictionary, lay out (with the readings
 * when `parseTags` is set), align, and blit everything into `text` with
 * `effect` / `level`.  `spacing` is the line gap in percent of the font
 * size.  The touched rectangles land in `rects` (one per glyph), their
 * count in *outRectCount, the line count in *outLines; `cur` is advanced.
 * 1 ok, 0 when the font is unknown (nothing is written then). */
static int LayoutAndBlit(int vertical, Bmp_t* text, int* outRectCount, Rect_t* rects, int* outLines, int32_t cur[2],
	const Rect_t* area, const char* str, int parseTags, const char* tags, int font,
	int proportional, int hang, int swing, int spacing, uint32_t colour,
	uint32_t rubyColour, const int32_t style[5], int effect, int level, BitmapTextFit_t* fit, Window_t* window)
{
	FontInfo_t fi;
	RichState_t rich;
	RubyDict_t dict;
	int ok, adv, left = cur[0], top = cur[1];

	if(fit)
		fit->height = 0;
	ok = BmpMgr_FontInfo(gTextBmpMgr, &fi, font);
	if(!ok)
		return ok;
	memset(&rich, 0, sizeof rich);
	memset(&dict, 0, sizeof dict);
	RubyDict_ParseList(&dict, tags);
	adv = Font_Percent(fi.size, spacing) + fi.size;
	if(vertical)
	{
		Text_LayoutCoreV(&rich, outLines, str, parseTags, &dict, cur, area, adv, font, proportional, hang, colour, style);
		if(parseTags)
			Text_RubyPlaceV(&rich, font, rubyColour, style, &dict);
		Text_AlignV(&rich, cur, area, font, hang, style, swing);
	}
	else
	{
		Text_LayoutCoreH(&rich, outLines, str, parseTags, &dict, cur, area, adv, font, proportional, hang, colour, style);
		if(parseTags)
			Text_RubyPlaceH(&rich, font, rubyColour, style, &dict);
		Text_AlignH(&rich, cur, area, font, hang, style, swing);
	}
	if(fit && (!fit->lineLimit || *outLines <= fit->lineLimit))
	{
		int height = fit->heightLimit ? 0 : *outLines * adv;
		fit->height = BitmapTextExtent(text, &rich, left, top, height, fit);
	}
	*outRectCount = !fit || fit->height ? Text_Collect(text, rects, &rich, effect, level) : 0;
	if(window)
		for(const RichChar_t* c = rich.head; c; c = c->next)
			if(c->readingSoftWrap)
				Window_RecordReadingWrap(window, c->y);
	RichState_Free(&rich);
	RubyDict_Clear(&dict);
	return ok;
}

// the horizontal immediate layout (see LayoutAndBlit)
int Text_LayoutH(Window_t* window, int* outRectCount, Rect_t* rects, int* outLines, int32_t cur[2],
	const Rect_t* area, const char* str, int parseTags, const char* tags, int font,
	int proportional, int hang, int swing, int spacing, uint32_t colour,
	uint32_t rubyColour, const int32_t style[5], int effect, int level)
{
	return LayoutAndBlit(0, &window->text, outRectCount, rects, outLines, cur, area, str, parseTags, tags, font,
		proportional, hang, swing, spacing, colour, rubyColour, style, effect, level, NULL, window);
}

// the vertical immediate layout (see LayoutAndBlit)
int Text_LayoutV(Bmp_t* text, int* outRectCount, Rect_t* rects, int* outLines, int32_t cur[2],
	const Rect_t* area, const char* str, int parseTags, const char* tags, int font,
	int proportional, int hang, int swing, int spacing, uint32_t colour,
	uint32_t rubyColour, const int32_t style[5], int effect, int level)
{
	return LayoutAndBlit(1, text, outRectCount, rects, outLines, cur, area, str, parseTags, tags, font,
		proportional, hang, swing, spacing, colour, rubyColour, style, effect, level, NULL, NULL);
}

/* "91 9C" / "91 9D" / "92 9C" (BmpOp_DrawText): the horizontal layout of
 * `str` into a whole bitmap starting at (x, y), the bitmap being the
 * area; the rectangle list is discarded.  The Text_LayoutH result. */
int Text_DrawToBitmap(Bmp_t* dst, int* outLines, int x, int y, const char* str, int parseTags,
	const char* tags, int font, int proportional, int hang, int swing, int spacing,
	uint32_t colour, uint32_t rubyColour, const int32_t style[5], int effect, int level, BitmapTextFit_t* fit)
{
	Rect_t* rects = (Rect_t*)BGI_Alloc(strlen(str) << 6); // four rectangles per byte of the string
	Rect_t area;
	int32_t cur[2];
	int rectCount, r;

	Rect_FromBmp(&area, dst);
	cur[0] = x;
	cur[1] = y;
	r = LayoutAndBlit(0, dst, &rectCount, rects, outLines, cur, &area, str, parseTags, tags, font, proportional,
		hang, swing, spacing, colour, rubyColour, style, effect, level, fit, NULL);
	BGI_Free(rects);
	return r;
}

// release every node of a layout (their bitmaps and words) and empty the state
void RichState_Free(RichState_t* r)
{
	RichChar_t* n = r->head;
	while(n)
	{
		RichChar_t* next = n->next;
		BGI_Free(n->rubyWord);
		BGI_Free(n->glyph.pixels);
		BGI_Free(n->readingGlyph.pixels);
		BGI_Free(n);
		n = next;
	}
	memset(r, 0, sizeof *r);
}

int FontInfo_GlyphW(const FontInfo_t* fi) // the advance of a full-width glyph
{
	return fi->size * fi->widthPct / 100;
}

// blit every laid-out glyph into `dst` with `effect` / `level`, reporting each rectangle; the count
int Text_Collect(Bmp_t* dst, Rect_t* rects, RichState_t* rich, int effect, int level)
{
	int n = 0;
	RichChar_t* c;

	for(c = rich->head; c; c = c->next, n++)
	{
		Bmp_Blit(dst, c->x, c->y, &c->glyph, effect, level);
		Rect_FromBmp(&rects[n], &c->glyph);
		Rect_Offset(&rects[n], c->x, c->y);
	}
	return n;
}
