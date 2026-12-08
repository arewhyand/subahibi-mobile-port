/* This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "bgi/gfx/reading_ink.h"

enum { INK_ONE = 65536, INK_MAX_BANDS = 16, INK_MAX_PIECES = 24 };

typedef struct InkPiece
{
	Rect_t source;
	int x, y;
} InkPiece_t;

static int Scaled(int pixels, int scale)
{
	return (int)(((int64_t)pixels * scale + INK_ONE / 2) / INK_ONE);
}

/* A short vertical gap can be part of a single line (for example, ruby or an
 * accent). Detect a row break only when there are several clear rows. */
static int FindInkBands(const Bmp_t* ink, Rect_t* bands, Rect_t* bounds)
{
	int count = 0;
	bounds->l = ink->w;
	bounds->r = bounds->b = -1;
	for(int y = 0; y < ink->h; ++y)
	{
		const uint8_t* row = ink->pixels + y * ink->pitch;
		int left = 0, right = ink->w - 1;
		while(left < ink->w && !row[left * 4 + 3])
			++left;
		if(left == ink->w)
			continue;
		while(!row[right * 4 + 3])
			--right;
		bounds->l = BGI_MIN(bounds->l, left);
		bounds->r = BGI_MAX(bounds->r, right);
		bounds->b = y;
		if(count > INK_MAX_BANDS)
			continue;
		if(count == 0 || y > bands[count - 1].b + 4)
		{
			if(count < INK_MAX_BANDS)
				bands[count] = (Rect_t){left, y, right, y};
			++count;
		}
		else
		{
			Rect_t* band = &bands[count - 1];
			band->l = BGI_MIN(band->l, left);
			band->r = BGI_MAX(band->r, right);
			band->b = y;
		}
	}
	return count;
}

static int ColumnHasInk(const Bmp_t* ink, const Rect_t* band, int x)
{
	const uint8_t* alpha = ink->pixels + band->t * ink->pitch + x * 4 + 3;
	for(int y = band->t; y <= band->b; ++y, alpha += ink->pitch)
		if(*alpha)
			return 1;
	return 0;
}

/* Cut a wide line only across an entirely empty, word-sized gap. */
static int FindWordBreak(const Bmp_t* ink, const Rect_t* band, int start, int limit, int* next)
{
	int height = band->b - band->t + 1;
	/* Narrow glyphs in the authored monospace text leave clear columns
	 * inside words. Require a gap wide enough for an actual space. */
	int minGap = BGI_MAX(8, (height + 1) / 2);
	for(int x = limit; x > start; )
	{
		if(ColumnHasInk(ink, band, x))
		{
			--x;
			continue;
		}
		int gapRight = x;
		while(x > start && !ColumnHasInk(ink, band, x))
			--x;
		while(gapRight < band->r - 1 && !ColumnHasInk(ink, band, gapRight + 1))
			++gapRight;
		if(x > start && gapRight - x >= minGap)
		{
			*next = gapRight + 1;
			return x + 1;
		}
	}
	return -1;
}

static int WrapInk(const Bmp_t* ink, const Rect_t* bands, const int* joins, int bandCount,
	int maxW, int maxH, int scale, InkPiece_t* pieces)
{
	int count = 0, y = bands[0].t, x = 0, lineHeight = 0;
	int widthLimit = (int)((int64_t)maxW * INK_ONE / scale);
	for(int i = 0; i < bandCount; ++i)
	{
		const Rect_t* band = &bands[i];
		int height = band->b - band->t + 1;
		int left = band->l;
		if(joins[i])
			x += BGI_MAX(8, height / 2);
		else if(i > 0)
		{
			y += lineHeight + band->t - bands[i - 1].b - 1;
			x = lineHeight = 0;
		}
		while(left <= band->r)
		{
			int right = band->r + 1, next = right;
			if(right - left > widthLimit - x)
			{
				right = FindWordBreak(ink, band, left, left + widthLimit - x - 1, &next);
				if(right < 0)
				{
					if(!lineHeight)
						return 0;
					y += lineHeight + BGI_MAX(5, lineHeight / 3);
					x = 0;
					lineHeight = 0;
					continue;
				}
			}
			int destX = Scaled(x, scale), destY = Scaled(y, scale);
			if(count == INK_MAX_PIECES || destY + Scaled(height, scale) > maxH ||
				destX + Scaled(right - left, scale) > maxW)
				return 0;
			pieces[count++] = (InkPiece_t){{left, band->t, right - 1, band->b}, destX, destY};
			x += right - left;
			lineHeight = BGI_MAX(lineHeight, height);
			left = next;
			if(left <= band->r)
			{
				y += lineHeight + BGI_MAX(5, lineHeight / 3);
				x = 0;
				lineHeight = 0;
			}
		}
	}
	return count;
}

static void DrawPiece(Bmp_t* result, const Bmp_t* ink, const InkPiece_t* piece, int scale)
{
	Bmp_t src = *ink, dst = *result;
	Bmp_Crop(&src, &piece->source);
	Rect_t target = {piece->x, piece->y, piece->x + Scaled(src.w, scale) - 1,
		piece->y + Scaled(src.h, scale) - 1};
	Bmp_Crop(&dst, &target);
	if(dst.w > 0 && dst.h > 0)
		Blit_Scale(&dst, &src, scale, scale);
}

int ReadingInk_Layout(Bmp_t* result, const Bmp_t* ink, int maxW, int maxH, int targetPercent,
	const int* wrapRows, int wrapCount, int sourceTop, ReadingInkTail_t* tail)
{
	*tail = (ReadingInkTail_t){0};
	if(result == ink || !ink->pixels || ink->mode != PM_ARGB32 || maxW < 1 || maxH < 1 || targetPercent < 1)
		return 0;
	if(!result->pixels || result->w != maxW || result->h != maxH || result->mode != PM_ARGB32)
	{
		Bmp_Free(result);
		if(!Bmp_Alloc(result, maxW, maxH, PM_ARGB32))
			return 0;
	}
	Bmp_Clear(result, NULL);

	Rect_t bounds = {0}, bands[INK_MAX_BANDS];
	int bandCount = FindInkBands(ink, bands, &bounds);
	if(bandCount == 0)
		return 1;
	int targetScale = BGI_MIN(targetPercent, 250) * INK_ONE / 100;
	int fitScale = (int)BGI_MIN(targetScale, BGI_MIN((int64_t)maxW * INK_ONE / (bounds.r - bounds.l + 1),
		(int64_t)maxH * INK_ONE / (bounds.b + 1)));
	if(fitScale < INK_ONE / 256)
		return 0;
	if(bandCount <= INK_MAX_BANDS)
	{
		int joins[INK_MAX_BANDS] = {0}, hasJoins = 0;
		for(int i = 1; i < bandCount; ++i)
			for(int j = 0; j < wrapCount; ++j)
			{
				int row = wrapRows[j] - sourceTop;
				if(row > bands[i - 1].b && row <= bands[i].t)
					joins[i] = hasJoins = 1;
			}
		int floor = BGI_MAX(fitScale, INK_ONE);
		int reflow = hasJoins || Scaled(bounds.r - bounds.l + 1, targetScale) > maxW;
		InkPiece_t pieces[INK_MAX_PIECES], best[INK_MAX_PIECES];
		int bestCount = 0, bestScale = 0;
		for(int scale = targetScale; reflow && scale >= floor; scale -= INK_ONE / 20)
		{
			int count = WrapInk(ink, bands, joins, bandCount, maxW, maxH, scale, pieces);
			if(!count)
				continue;
			const InkPiece_t* last = &pieces[count - 1];
			int lastWidth = last->x + Scaled(last->source.r - last->source.l + 1, scale);
			int continuation = count > 1 && (joins[bandCount - 1] ||
				pieces[count - 2].source.t == last->source.t);
			int orphan = continuation && last->y != pieces[count - 2].y && lastWidth < maxW / 4;
			if(!bestCount || !orphan)
			{
				for(int i = 0; i < count; ++i)
					best[i] = pieces[i];
				bestCount = count;
				bestScale = scale;
			}
			/* Prefer a complete last line over a lone word with a modest size adjustment. */
			if(!orphan || scale <= bestScale * 86 / 100)
				break;
		}
		if(bestCount)
		{
			for(int i = 0; i < bestCount; ++i)
				DrawPiece(result, ink, &best[i], bestScale);
			const InkPiece_t* last = &best[bestCount - 1];
			*tail = (ReadingInkTail_t){last->source, last->x, last->y, bestScale, best[0].y};
			return 1;
		}
	}

	/* Preserve authored vertical spacing and keep unbreakable lines whole. */
	const Rect_t* lines = bands;
	if(bandCount > INK_MAX_BANDS)
	{
		lines = &bounds;
		bandCount = 1;
	}
	int firstY = Scaled(lines[0].t, fitScale);
	for(int i = 0; i < bandCount; ++i)
	{
		Rect_t line = lines[i];
		int x = Scaled(line.l - bounds.l, fitScale);
		InkPiece_t piece = {line, x, Scaled(line.t, fitScale)};
		DrawPiece(result, ink, &piece, fitScale);
		*tail = (ReadingInkTail_t){piece.source, piece.x, piece.y, fitScale, firstY};
	}
	return 1;
}
