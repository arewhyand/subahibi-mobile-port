/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/gfx/scene_edges.h"
#include <string.h>

static int PrepareScratch(Bmp_t* scratch, const Bmp_t* artwork)
{
	if(scratch->pixels && scratch->w == artwork->w && scratch->h == artwork->h && scratch->mode == artwork->mode)
		return 1;
	Bmp_Free(scratch);
	return Bmp_Alloc(scratch, artwork->w, artwork->h, artwork->mode);
}

static int SidePeak(const Bmp_t* artwork, int x, int top, int bottom)
{
	int peak = 0;
	for(int i = 0; i < 24; ++i)
	{
		int y = top + (2 * i + 1) * (bottom - top + 1) / 48;
		const uint8_t* pixel = artwork->pixels + (size_t)y * artwork->pitch + (size_t)x * 4;
		peak = BGI_MAX(peak, BGI_MAX(pixel[0], BGI_MAX(pixel[1], pixel[2])));
	}
	return peak;
}

static int ClearSide(const Bmp_t* artwork, int edge, int direction, int top, int bottom)
{
	/* Keep shaded artwork and screen fades. Only replace a narrow run of
	 * near-black pixels that ends at a distinctly brighter column. */
	int limit = artwork->w * 3 / 200;
	for(int d = 0; d < limit; ++d)
	{
		int x = edge + direction * d;
		int peak = SidePeak(artwork, x, top, bottom);
		if(peak > 8)
			return d && peak >= 24 ? x : edge;
	}
	return edge;
}

const Bmp_t* SceneEdges_RepairFrame(Bmp_t* scratch, const Bmp_t* artwork, int top, int bottom, int repairSides)
{
	int left = 0, right = artwork->w - 1;
	if(repairSides && artwork->bpp == 4)
	{
		left = ClearSide(artwork, left, 1, top, bottom);
		right = ClearSide(artwork, right, -1, top, bottom);
	}
	if(!left && !top && right == artwork->w - 1 && bottom == artwork->h - 1)
		return artwork;
	if(!PrepareScratch(scratch, artwork))
		return artwork;
	for(int y = 0; y < artwork->h; ++y)
	{
		const uint8_t* from = artwork->pixels + (size_t)BGI_MAX(top, BGI_MIN(y, bottom)) * artwork->pitch;
		uint8_t* to = scratch->pixels + (size_t)y * scratch->pitch;
		memcpy(to, from, (size_t)artwork->w * artwork->bpp);
		for(int x = 0; x < left; ++x)
			memcpy(to + 4 * x, from + 4 * left, 4);
		for(int x = right + 1; x < artwork->w; ++x)
			memcpy(to + 4 * x, from + 4 * right, 4);
	}
	return scratch;
}

static uint32_t Mix(uint32_t a, uint32_t b, int amount)
{
	uint32_t pixel = 0xff000000u;
	for(int shift = 0; shift < 24; shift += 8)
	{
		unsigned first = a >> shift & 255u, second = b >> shift & 255u;
		pixel |= ((first * (256 - amount) + second * amount + 128) >> 8) << shift;
	}
	return pixel;
}

static int MapSample(int64_t pixel, int viewSize, int textureSize)
{
	int coord = (int)(pixel * textureSize / viewSize - 128);
	return BGI_MAX(0, BGI_MIN(coord, (textureSize - 1) * 256));
}

const Bmp_t* SceneEdges_FeatherPortrait(Bmp_t* scratch, const Bmp_t* artwork,
	const Bmp_t* backdrop, MobileViewport_t output, MobileViewport_t picture)
{
	if(!artwork->pixels || !backdrop->pixels || artwork->bpp != 4 || backdrop->bpp != 4 ||
		output.width <= 0 || output.height <= 0 || picture.width <= 0 || picture.height <= 0)
		return artwork;
	int top = picture.y - output.y, bottom = top + picture.height;
	if(top <= 0 && bottom >= output.height)
		return artwork;
	if(!PrepareScratch(scratch, artwork))
		return artwork;
	Bmp_CopyRect(scratch, artwork);
	/* A short join keeps the original picture sharp past its border. The
	 * first row uses the same interpolated pixel as the adjacent backdrop. */
	int fade = BGI_MAX(1, artwork->h / 120);
	for(int side = 0; side < 2; ++side)
	{
		if(side ? bottom >= output.height : top <= 0)
			continue;
		int line = MapSample((int64_t)(side ? bottom : top) * 256, output.height, backdrop->h);
		const uint32_t* upper = (const uint32_t*)(backdrop->pixels + (size_t)(line / 256) * backdrop->pitch);
		const uint32_t* lower = (const uint32_t*)(backdrop->pixels +
			(size_t)BGI_MIN(line / 256 + 1, backdrop->h - 1) * backdrop->pitch);
		for(int x = 0; x < artwork->w; ++x)
		{
			int64_t position = (int64_t)(picture.x - output.x) * 256 +
				(int64_t)(2 * x + 1) * picture.width * 128 / artwork->w;
			int sample = MapSample(position, output.width, backdrop->w);
			int first = sample / 256, second = BGI_MIN(first + 1, backdrop->w - 1);
			uint32_t color = Mix(Mix(upper[first], upper[second], sample % 256),
				Mix(lower[first], lower[second], sample % 256), line % 256);
			for(int d = 0; d < fade; ++d)
			{
				int row = side ? artwork->h - 1 - d : d;
				int t = d * 256 / fade;
				int amount = t * t * (768 - 2 * t) / 65536;
				uint32_t* pixel = (uint32_t*)(scratch->pixels + (size_t)row * scratch->pitch) + x;
				*pixel = Mix(color, *pixel, amount);
			}
		}
	}
	return scratch;
}
