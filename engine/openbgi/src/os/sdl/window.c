/*
 * This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * window.c - the SDL back end's main window and presentation (inc/bgi/os.h)
 *
 * The engine hands this layer a back buffer of plain memory and the
 * rectangles that changed (OS_BlitToWindow / OS_StretchToWindow).  They are
 * copied into a streaming texture of the picture's size, which the renderer
 * blits to the window and scales with SDL_RenderSetLogicalSize: the windowed
 * client area of another size ("81 64" of 1.529 on) and full screen both
 * show the picture centred with its aspect kept, black bars around it, and
 * the pointer coordinates are mapped back through the same transform (sys.c).
 * The picture is the logical size of the renderer, so this file only has to
 * put the engine's rectangles where the engine says they go.
 *
 * Full screen does not switch the display mode: the window covers the
 * desktop (SDL_WINDOW_FULLSCREEN_DESKTOP) and the mode the engine asked for
 * is scaled onto it, as in the POSIX back end.  OS_DisplaySetMode only
 * remembers the mode; the scaling itself is the renderer's.
 *
 * Not reproduced yet: the pop-up child windows ("B0 1x", unsupported.c), the
 * text entry ("B0 2x", unsupported.c) and the debugger's own window (it is
 * told there is none and draws over this one).
 */
#include "sdl_internal.h"
#include "bgi/mobile_pad.h"

#include <string.h>

#if defined(__ANDROID__)
#include <jni.h>
#include "bgi/android_prof.h"
#include "bgi/engine.h"
#include "bgi/gfx.h"
#include "bgi/gfx/portrait_panel.h"
#include "bgi/gfx/backlog_panel.h"
#include "bgi/gfx/hud_layout.h"
#include "bgi/gfx/reading.h"
#include "bgi/gfx/scene_edges.h"
#include "bgi/gfx/touch_feedback.h"
#include "bgi/mobile_viewport.h"
#include "bgi/movie_mpeg.h"
#include "bgi/sys.h"
#endif

SDL_Window* gSdlWin;                 // 0 before OS_WindowCreate and after OS_WindowDestroy
SDL_Renderer* gSdlRen;               // the renderer of that window
SdlDc_t gSdlMainDc = {-1};           // what OS_WindowGetDc hands out
int gSdlAlive, gSdlShown;            // created / shown
int gSdlActive, gSdlMinimized;       // the focus and iconic state (events.c keeps them)
int gSdlFullscreen;                  // the window covers the desktop
int gSdlClientW = 800, gSdlClientH = 600; // the window's client size
int gSdlPicW = 800, gSdlPicH = 600;       // the picture (the renderer's logical size)
int gSdlCloseRequested, gSdlQuitPosted;   // OS_WindowClose / OS_PostQuit, delivered by the next pump
static int gSdlVideoUp;                   // SDL_INIT_VIDEO was initialised

static SDL_Texture* gTex;  // the picture, in the engine's pixel format
static int gTexW, gTexH;   // its size (the picture's)
static Uint32 gTexFormat;  // SDL_PIXELFORMAT_ARGB8888 or ARGB1555
static uint8_t* gScratch;  // the stretch path's row buffer, grown as needed and kept
static size_t gScratchSize;
static void SetPicture(int w, int h);

#if defined(__ANDROID__)
static SDL_Texture* gMovieTexture;
static uint32_t gStartupMatte;
static uint32_t gMovieBackdrop[READING_BACKDROP_GRID * READING_BACKDROP_GRID];
static int gMovieBackdropReady;
static SDL_Rect gMovieRect;
static int gMovieWidth, gMovieHeight;
static uint32_t gMovieSerial;
static SDL_atomic_t gMovieVisible;
static SDL_atomic_t gNativeGameplayMenu;
static SDL_atomic_t gNativeBacklog;
static MobileViewport_t gAndroidFramePicture;
static SDL_Texture* gReadingPanelTexture;
static SDL_Texture* gReadingArtTexture;
static SDL_Texture* gReadingBackdropTexture;
static uint32_t gReadingSerial;
static int gReadingVisible;
static MobileViewport_t AndroidSafeOutput(void);
static int AndroidReadingLayout(ReadingLayout_t* layout, const Bmp_t* panel, uint32_t chapter, MobileViewport_t source);
static void SetReadingLayout(ReadingLayout_t layout, uint32_t chapter);
static void SetAndroidPicture(MobileViewport_t picture);
static int AndroidControlsGap(void);
static void ReportAndroidPicture(MobileViewport_t picture);
static void ReportAndroidSurface(void);
static void ReportNativeGameplay(ReadingLayout_t layout);

static void DropMovieTexture(void)
{
	if(gMovieTexture)
		SDL_DestroyTexture(gMovieTexture);
	gMovieTexture = NULL;
	gMovieSerial = 0;
	gMovieBackdropReady = 0;
}

static int UpdateReadingTexture(SDL_Texture** texture, const Bmp_t* bitmap, int changed)
{
	int width = 0, height = 0;
	Uint32 format = bitmap->bpp == 2 ? SDL_PIXELFORMAT_ARGB1555 : SDL_PIXELFORMAT_ARGB8888;
	Uint32 oldFormat = 0;
	if(*texture)
		SDL_QueryTexture(*texture, &oldFormat, NULL, &width, &height);
	if(oldFormat != format || width != bitmap->w || height != bitmap->h)
	{
		SDL_DestroyTexture(*texture);
		*texture = SDL_CreateTexture(gSdlRen, format, SDL_TEXTUREACCESS_STREAMING, bitmap->w, bitmap->h);
		if(*texture)
			SDL_SetTextureScaleMode(*texture, SDL_ScaleModeLinear);
		changed = 1;
	}
	return *texture && (!changed || SDL_UpdateTexture(*texture, NULL, bitmap->pixels, bitmap->pitch) == 0);
}

static int DrawReadingFrame(void)
{
	uint32_t serial, chapter;
	DispObj_t* window;
	MobileViewport_t safe = AndroidSafeOutput(), output = {0}, source = {0};
	SDL_GetRendererOutputSize(gSdlRen, &output.width, &output.height);
	PortraitPanel_Viewport(output, safe, AndroidControlsGap());
	const Bmp_t* panel = Reading_Panel(&serial, &window, &chapter, &source);
	const Bmp_t* artwork;
	const Bmp_t* backdrop = NULL;
	ReadingLayout_t layout;
	SDL_Rect artRect, panelRect;
	if(!panel || gMoviePlaying || StartupIntro_Active())
		return 0;
	if(!AndroidReadingLayout(&layout, panel, chapter, source))
		return 0;
	layout.source = source;
	if(PortraitPanel_IsStandaloneConfirmation(chapter))
	{
		MobileViewport_t story = Reading_StoryPicture(safe, gSdlPicW, gSdlPicH, AndroidControlsGap());
		if(story.width)
			layout.picture = story;
	}
	int drawPanel = chapter || source.width;
	int scene = !chapter || PortraitPanel_IsRouteChoice(chapter) || PortraitPanel_IsStandaloneConfirmation(chapter);
	if(layout.picture.width)
	{
		artwork = Reading_Artwork(window);
		if(scene)
			artwork = Reading_SceneArtwork(artwork);
		if(!artwork)
			return 0;
		if(scene)
		{
			backdrop = Reading_SceneBackdrop(artwork, output, layout.picture);
			artwork = Reading_FeatherLandscapeEdges(artwork, backdrop, output, layout.picture);
		}
		else if(PortraitPanel_IsOrientation(chapter))
			backdrop = Reading_SceneBackdrop(SettingsPanel_LandscapeBackdropArt(), output, layout.panel);
		if(!UpdateReadingTexture(&gReadingArtTexture, artwork, 1))
			return 0;
	}
	if(drawPanel)
	{
		if(!UpdateReadingTexture(&gReadingPanelTexture, panel, serial != gReadingSerial))
			return 0;
		SDL_SetTextureBlendMode(gReadingPanelTexture,
			source.width || PortraitPanel_IsConfirmation(chapter) || PortraitPanel_IsRouteChoice(chapter) ?
                SDL_BLENDMODE_BLEND : SDL_BLENDMODE_NONE);
		gReadingSerial = serial;
	}
	else
		layout.panel = (MobileViewport_t){0};
	artRect = (SDL_Rect){layout.picture.x, layout.picture.y, layout.picture.width, layout.picture.height};
	panelRect = (SDL_Rect){layout.panel.x, layout.panel.y, layout.panel.width, layout.panel.height};
	SDL_RenderSetScale(gSdlRen, 1.0f, 1.0f);
	SDL_RenderSetViewport(gSdlRen, NULL);
	if(backdrop && UpdateReadingTexture(&gReadingBackdropTexture, backdrop, 1))
		SDL_RenderCopy(gSdlRen, gReadingBackdropTexture, NULL, NULL);
	if(layout.picture.width)
		SDL_RenderCopy(gSdlRen, gReadingArtTexture, NULL, &artRect);
	if(drawPanel)
		SDL_RenderCopy(gSdlRen, gReadingPanelTexture, NULL, &panelRect);
	if(!HudLayout_Source(source) && source.height == gSdlPicH && panelRect.y > 0)
	{
		const SDL_Rect row = {0, 0, panel->w, 1};
		const SDL_Rect margin = {panelRect.x, 0, panelRect.w, panelRect.y};
		SDL_RenderCopy(gSdlRen, gReadingPanelTexture, &row, &margin);
	}
	int lower = panelRect.y + panelRect.h;
	if(!HudLayout_Source(source) && source.width && lower < output.height)
	{
		const SDL_Rect row = {0, panel->h - 1, panel->w, 1};
		const SDL_Rect margin = {panelRect.x, lower, panelRect.w, output.height - lower};
		SDL_RenderCopy(gSdlRen, gReadingPanelTexture, &row, &margin);
	}
	MobileViewport_t visiblePicture = PortraitPanel_IsCoverTitle(chapter) || PortraitPanel_IsSave(chapter) ||
		PortraitPanel_IsLandscapeFullBleed(chapter) ?
		layout.panel : layout.picture;
	if(visiblePicture.width)
		SetAndroidPicture(visiblePicture);
	SetReadingLayout(layout, chapter);
	if(getenv("BGI_PREVIEW_PRESENTATION"))
	{
		ReportAndroidPicture(visiblePicture);
		ReportNativeGameplay(layout);
	}
	gReadingVisible = 1;
	return 1;
}

static void DrawAndroidStartup(SDL_Texture* picture, MobileViewport_t output, MobileViewport_t fit)
{
	MobileViewport_t source[9], destination[9];
	int pieces = MobileViewport_StartupPieces(gSdlPicW, gSdlPicH, output, fit, source, destination);
	SDL_RenderSetScale(gSdlRen, 1.0f, 1.0f);
	SDL_RenderSetViewport(gSdlRen, NULL);
	for(int i = 0; i < pieces; ++i)
	{
		MobileViewport_t src = source[i], dst = destination[i];
		SDL_Rect sample = {src.x, src.y, src.width, src.height};
		SDL_Rect area = {dst.x, dst.y, dst.width, dst.height};
		SDL_RenderCopy(gSdlRen, picture, &sample, &area);
	}
	SetAndroidPicture(fit);
}

static void PresentAndroidFrame(void)
{
	/* GL ES back buffers are undefined after a swap. Repaint the whole
	 * logical picture on both engine blits and independent movie frames. */
	const int movie = gMoviePlaying, intro = StartupIntro_Active();
	uint32_t matte = intro && !movie ? gStartupMatte : 0;
	SDL_SetRenderDrawColor(gSdlRen, (uint8_t)(matte >> 16), (uint8_t)(matte >> 8), (uint8_t)matte, 255);
	SDL_RenderClear(gSdlRen);
	SDL_AtomicSet(&gMovieVisible, movie || intro);
	SDL_AtomicSet(&gNativeGameplayMenu, ActionMenu_NativeGameplay());
	SDL_AtomicSet(&gNativeBacklog, !movie && !intro && BacklogPanel_NativeTouchReady());
	if(!DrawReadingFrame())
	{
		MobileViewport_t safe = AndroidSafeOutput(), output = {0};
		SDL_GetRendererOutputSize(gSdlRen, &output.width, &output.height);
		MobileViewport_t fit = MobileViewport_Fit(gSdlPicW, gSdlPicH, safe);
		const Bmp_t* backdrop = NULL;
		const Bmp_t* scene = NULL;
		if((gMobileReading || gMobileJapanese) && !movie && !intro)
		{
			int gap = AndroidControlsGap();
			MobileViewport_t story = Reading_StoryPicture(safe, gSdlPicW, gSdlPicH, gap > 0 ? gap : safe.width / 36);
			if(story.width)
				fit = story;
			int pause = ActionMenu_NativeGameplay();
			if(pause)
				backdrop = Reading_NativeBackdrop(output, fit);
			scene = Reading_NativeSceneArtwork();
			if(!pause)
				backdrop = scene ? Reading_SceneBackdrop(scene, output, fit) : Reading_NativeBackdrop(output, fit);
		}
		else if(movie && safe.width < safe.height && gMovieTexture && gMovieBackdropReady)
		{
			static const Bmp_t moviePalette = {(uint8_t*)gMovieBackdrop, READING_BACKDROP_GRID * 4,
				READING_BACKDROP_GRID, READING_BACKDROP_GRID, PM_ARGB32, 4};
			backdrop = &moviePalette;
		}
		if(backdrop && UpdateReadingTexture(&gReadingBackdropTexture, backdrop, 1))
		{
			SDL_RenderSetScale(gSdlRen, 1.0f, 1.0f);
			SDL_RenderSetViewport(gSdlRen, NULL);
			SDL_RenderCopy(gSdlRen, gReadingBackdropTexture, NULL, NULL);
		}
		SetAndroidPicture(fit);
		if(gReadingVisible)
		{
			SetReadingLayout((ReadingLayout_t){0}, 0);
			gReadingVisible = 0;
		}
		SDL_Texture* picture = gTex;
		if(scene && backdrop)
		{
			scene = Reading_FeatherLandscapeEdges(scene, backdrop, output, fit);
			if(UpdateReadingTexture(&gReadingArtTexture, scene, 1))
			{
				SDL_SetTextureBlendMode(gReadingArtTexture, SDL_BLENDMODE_NONE);
				picture = gReadingArtTexture;
			}
		}
		if(picture && (!movie || !gMovieTexture || safe.width >= safe.height))
		{
			if(intro && !movie)
				DrawAndroidStartup(picture, output, fit);
			else
				SDL_RenderCopy(gSdlRen, picture, NULL, NULL);
			if(getenv("BGI_PREVIEW_PRESENTATION"))
				ReportAndroidPicture(fit);
		}
	}
	if(gMovieTexture && movie)
		SDL_RenderCopy(gSdlRen, gMovieTexture, NULL, &gMovieRect);
	SDL_RenderPresent(gSdlRen);
	if(getenv("BGI_PREVIEW_PRESENTATION"))
		ReportAndroidSurface();
}

void Sdl_UpdateMovie(void)
{
	MpegMovieFrame_t frame;
	int playing, uploaded = 0;
	if(!gSdlRen || !gSdlActive)
		return;
	if(MpegMovie_Lock(gMovieSerial, &frame, &playing))
	{
		if(!gMovieTexture || gMovieWidth != frame.width || gMovieHeight != frame.height)
		{
			DropMovieTexture();
			gMovieTexture = SDL_CreateTexture(gSdlRen, SDL_PIXELFORMAT_ARGB8888,
				SDL_TEXTUREACCESS_STREAMING, frame.width, frame.height);
			gMovieWidth = frame.width;
			gMovieHeight = frame.height;
		}
		if(gMovieTexture && SDL_UpdateTexture(gMovieTexture, NULL, frame.pixels, frame.pitch) == 0)
		{
			if(!gMovieSerial && getenv("BGI_PREVIEW_PRESENTATION"))
				fprintf(stderr, "preview: movie frame ready\n");
			gMovieSerial = frame.serial;
			gMovieRect = (SDL_Rect){frame.x, frame.y, frame.w, frame.h};
			const Bmp_t movie = {(uint8_t*)frame.pixels, frame.pitch, frame.width, frame.height, PM_ARGB32, 4};
			gMovieBackdropReady = Reading_MovieBackdrop(&movie, gMovieBackdrop);
			uploaded = 1;
		}
		MpegMovie_Unlock();
	}
	if(!playing && gMovieTexture)
	{
		DropMovieTexture();
		uploaded = 1;
	}
	if(uploaded)
		PresentAndroidFrame();
}

/* the window, renderer output, logical size, viewport and scale, for bgi.log */
static void Sdl_LogGeometry(const char* why)
{
	SDL_version v;
	int ww = 0, wh = 0, ow = 0, oh = 0, lw = 0, lh = 0;
	SDL_Rect vp;
	float sx = 0.0f, sy = 0.0f;
	SDL_GetVersion(&v);
	if(gSdlWin)
		SDL_GetWindowSize(gSdlWin, &ww, &wh);
	SDL_zero(vp);
	if(gSdlRen)
	{
		SDL_GetRendererOutputSize(gSdlRen, &ow, &oh);
		SDL_RenderGetLogicalSize(gSdlRen, &lw, &lh);
		SDL_RenderGetViewport(gSdlRen, &vp);
		SDL_RenderGetScale(gSdlRen, &sx, &sy);
	}
	fprintf(stderr,
		"sdl: android: geometry (%s): window %dx%d, output %dx%d, logical %dx%d, "
		"viewport %d,%d %dx%d, scale %.4f,%.4f, picture %dx%d, client %dx%d, "
		"fullscreen %d, sdl %d.%d.%d\n",
		why, ww, wh, ow, oh, lw, lh, vp.x, vp.y, vp.w, vp.h, sx, sy,
		gSdlPicW, gSdlPicH, gSdlClientW, gSdlClientH, gSdlFullscreen,
		v.major, v.minor, v.patch);
	fflush(stderr);
}
#endif

// ---- the video subsystem ------------------------------------------------------------------------

int Sdl_EnsureVideo(void)
{
	if(gSdlVideoUp)
		return 1;
	if(SDL_Init(SDL_INIT_VIDEO) != 0)
	{
		fprintf(stderr, "sdl: SDL_Init(SDL_INIT_VIDEO) failed: %s\n", SDL_GetError());
		return 0;
	}
#if defined(__ANDROID__)
	Sdl_ControllerStart();
#endif
	gSdlVideoUp = 1;
	return 1;
}

void Sdl_ShutdownVideo(void)
{
	if(!gSdlVideoUp)
		return;
	Sdl_ResetCursor();
#if defined(__ANDROID__)
	Sdl_ControllerStop();
#endif
	SDL_Quit();
	gSdlVideoUp = 0;
}

// ---- the picture texture ------------------------------------------------------------------------

static void DropTexture(void)
{
	if(gTex)
	{
		SDL_DestroyTexture(gTex);
		gTex = NULL;
	}
	gTexW = gTexH = 0;
	gTexFormat = 0;
}

/* the texture of the picture, in the engine's pixel format: 32-bit
 * 0x00RRGGBB as ARGB8888 (the alpha byte is not looked at: the texture is
 * copied without blending), 16-bit RGB555 as ARGB1555.  Recreated when the
 * picture or the format changes; a new streaming texture is blacked first
 * because its contents are undefined. */
static int EnsureTexture(int bpp)
{
	Uint32 fmt = bpp == 16 ? SDL_PIXELFORMAT_ARGB1555 : SDL_PIXELFORMAT_ARGB8888;
	int bytes = bpp == 16 ? 2 : 4;
	void* zero;
	if(!gSdlRen || gSdlPicW <= 0 || gSdlPicH <= 0)
		return 0;
	if(gTex && gTexW == gSdlPicW && gTexH == gSdlPicH && gTexFormat == fmt)
		return 1;
	DropTexture();
	gTex = SDL_CreateTexture(gSdlRen, fmt, SDL_TEXTUREACCESS_STREAMING, gSdlPicW, gSdlPicH);
	if(!gTex)
	{
		fprintf(stderr, "sdl: SDL_CreateTexture(%dx%d) failed: %s\n", gSdlPicW, gSdlPicH, SDL_GetError());
		return 0;
	}
	SDL_SetTextureBlendMode(gTex, SDL_BLENDMODE_NONE);
	gTexW = gSdlPicW;
	gTexH = gSdlPicH;
	gTexFormat = fmt;
	zero = calloc((size_t)gSdlPicW * (size_t)gSdlPicH, (size_t)bytes);
	if(zero)
	{
		SDL_UpdateTexture(gTex, NULL, zero, gSdlPicW * bytes);
		free(zero);
	}
	return 1;
}

// a buffer of at least `bytes`, grown as needed and kept; NULL when out of memory
static void* Scratch(size_t bytes)
{
	if(bytes > gScratchSize)
	{
		uint8_t* p = (uint8_t*)realloc(gScratch, bytes);
		if(!p)
			return NULL;
		gScratch = p;
		gScratchSize = bytes;
	}
	return gScratch;
}

// one source pixel of a surface as 0x00RRGGBB (16-bit surfaces are RGB555, expanded to 8 bits per channel)
static uint32_t SurfacePixel(const OsSurface_t* s, int x, int y)
{
	const uint8_t* row = (const uint8_t*)s->pixels + (ptrdiff_t)y * s->pitch;
	if(s->bpp == 16)
	{
		uint32_t v = ((const uint16_t*)row)[x];
		uint32_t r = (v >> 10) & 0x1f, g = (v >> 5) & 0x1f, b = v & 0x1f;
		return ((r << 3 | r >> 2) << 16) | ((g << 3 | g >> 2) << 8) | (b << 3 | b >> 2);
	}
	return ((const uint32_t*)row)[x] & 0xffffff;
}

/* The workhorse behind OS_BlitToWindow / OS_StretchToWindow: the
 * (srcX, srcY, srcW, srcH) rectangle of `s` at (dstX, dstY) with the size
 * dstW x dstH, in picture pixels, clipped to the picture and to `clip`
 * ({l, t, r, b}, exclusive, or NULL).  A rectangle of the source's own size
 * is uploaded row by row; a stretched one is resampled nearest-neighbour
 * (the engine's own display scaling already happens above this layer, so
 * this only covers the "90 F1"-style whole-picture stretch), with black
 * where the source rectangle reaches outside the surface.  The result is
 * copied into the picture texture and presented. */
static void Blit(const SdlDc_t* dc, int dstX, int dstY, int dstW, int dstH, const OsSurface_t* s, int srcX, int srcY,
	int srcW, int srcH, const int* clip)
{
	int l = 0, t = 0, r = gSdlPicW, b = gSdlPicH; // the destination, picture pixels
	int w, h, bytes;
	int sx0, sy0, direct;
	SDL_Rect dst;
#if defined(__ANDROID__)
	uint64_t t0 = AndroidProf_Us();
#endif

	if(!gSdlAlive || !gSdlRen || !s || !s->pixels || dstW <= 0 || dstH <= 0 || srcW <= 0 || srcH <= 0)
		return;
	if(s->bpp != 16 && s->bpp != 32)
		return;
	if(dc && dc->child >= 0)
		return; // the child windows have no surface of their own yet (unsupported.c)
	if(!EnsureTexture(s->bpp))
		return;
	if(clip)
	{
		if(clip[0] > l)
			l = clip[0];
		if(clip[1] > t)
			t = clip[1];
		if(clip[2] < r)
			r = clip[2];
		if(clip[3] < b)
			b = clip[3];
	}
	if(dstX > l)
		l = dstX;
	if(dstY > t)
		t = dstY;
	if(dstX + dstW < r)
		r = dstX + dstW;
	if(dstY + dstH < b)
		b = dstY + dstH;
	if(r <= l || b <= t)
		return;
	w = r - l;
	h = b - t;
	bytes = s->bpp == 16 ? 2 : 4;
	// the source rectangle of the visible part, when it lies inside the surface
	sx0 = srcX + (int)((int64_t)(l - dstX) * srcW / dstW);
	sy0 = srcY + (int)((int64_t)(t - dstY) * srcH / dstH);
	direct = dstW == srcW && dstH == srcH && sx0 >= 0 && sy0 >= 0 && sx0 + w <= s->width && sy0 + h <= s->height;
	dst.x = l;
	dst.y = t;
	dst.w = w;
	dst.h = h;
	if(direct)
	{ // 1:1: the rows go as they are
		const uint8_t* p = (const uint8_t*)s->pixels + (ptrdiff_t)sy0 * s->pitch + (ptrdiff_t)sx0 * bytes;
		if(SDL_UpdateTexture(gTex, &dst, p, s->pitch) != 0)
			return;
	}
	else
	{ // stretched: nearest neighbour, the source rectangle's pixels or black
		double fx = (double)srcW / dstW, fy = (double)srcH / dstH;
		uint8_t* buf = (uint8_t*)Scratch((size_t)w * (size_t)h * (size_t)bytes);
		int x, y;
		if(!buf)
			return;
		for(y = 0; y < h; y++)
		{
			int sy = srcY + (int)((t - dstY + y) * fy);
			if(sy >= srcY + srcH)
				sy = srcY + srcH - 1;
			for(x = 0; x < w; x++)
			{
				int sx = srcX + (int)((l - dstX + x) * fx);
				uint32_t rgb = 0;
				if(sx >= srcX + srcW)
					sx = srcX + srcW - 1;
				if(sx >= 0 && sx < s->width && sy >= 0 && sy < s->height)
					rgb = SurfacePixel(s, sx, sy);
				if(s->bpp == 16)
					((uint16_t*)buf)[(size_t)y * w + x] = (uint16_t)(0x8000u | ((rgb >> 19) & 0x1fu) << 10 | ((rgb >> 11) & 0x1fu) << 5 | ((rgb >> 3) & 0x1fu));
				else
					((uint32_t*)buf)[(size_t)y * w + x] = rgb;
			}
		}
		if(SDL_UpdateTexture(gTex, &dst, buf, w * bytes) != 0)
			return;
	}
#if defined(__ANDROID__)
	if(StartupIntro_Active())
	{
		/* The authored logo art can include black outer scanlines. Sample
		 * the flat background inside the artwork, including during fades. */
		int x = s->width / 16, y = s->height / 16;
		int right = s->width - x - 1, bottom = s->height - y - 1;
		gStartupMatte = StartupIntro_Matte(SurfacePixel(s, x, y), SurfacePixel(s, right, y),
			SurfacePixel(s, x, bottom), SurfacePixel(s, right, bottom));
	}
	PresentAndroidFrame();
#else
	SDL_RenderCopy(gSdlRen, gTex, &dst, &dst); // the same rectangle: the picture is the logical size
	SDL_RenderPresent(gSdlRen);
#endif
#if defined(__ANDROID__)
	{
		static uint64_t lastUs;
		static unsigned count;
		uint64_t now = AndroidProf_Us();
		uint64_t gap = lastUs ? now - lastUs : 0;
		uint64_t dt = now - t0;
		count++;
		lastUs = now;
		if(count == 1 || gap >= 50000 || dt >= 20000)
			AndroidProf_Log("blit #%u %dx%d gap %llu ms, update+present %llu us%s", count, w, h,
				(unsigned long long)(gap / 1000), (unsigned long long)dt, gap >= 50000 ? " GAP" : "");
	}
#endif
}

// ---- the device context -------------------------------------------------------------------------

// the "device context" is a token naming the window; nothing is acquired, so there is nothing to release
OsDc_t* OS_WindowGetDc(void)
{
	return gSdlAlive ? &gSdlMainDc : NULL;
}

void OS_WindowReleaseDc(OsDc_t* dc)
{
	BGI_UNUSED(dc);
}

// BitBlt: an unscaled copy of w x h pixels
void OS_BlitToWindow(OsDc_t* dc, int dstX, int dstY, int w, int h, const OsSurface_t* src, int srcX, int srcY)
{
	Blit(dc ? (const SdlDc_t*)dc : &gSdlMainDc, dstX, dstY, w, h, src, srcX, srcY, w, h, NULL);
}

// StretchDIBits of the whole surface; a clip rectangle also bounds the output
void OS_StretchToWindow(OsDc_t* dc, int dstX, int dstY, int dstW, int dstH, const OsSurface_t* src, const int* clip)
{
	if(!src)
		return;
	Blit(dc ? (const SdlDc_t*)dc : &gSdlMainDc, dstX, dstY, dstW, dstH, src, 0, 0, src->width, src->height, clip);
}

// the whole window black (the `paint` handler before the engine is up)
void Sdl_FillBlack(void)
{
	if(!gSdlRen)
		return;
	SDL_SetRenderDrawColor(gSdlRen, 0, 0, 0, 255);
	SDL_RenderClear(gSdlRen);
	SDL_RenderPresent(gSdlRen);
}

void OS_WindowFillBlack(void)
{
	Sdl_FillBlack();
}

// ---- geometry -----------------------------------------------------------------------------------

void Sdl_SyncClientSize(void)
{
	int w = 0, h = 0;
	if(!gSdlWin)
		return;
	SDL_GetWindowSize(gSdlWin, &w, &h);
	if(w > 0 && h > 0)
	{
		gSdlClientW = w;
		gSdlClientH = h;
	}
}

/* the picture as the logical size of the renderer: SDL does the scaling and
 * keeps the aspect, letterboxing the rest of the window, and redoes it on
 * every resize; the window is blacked so that nothing of the old picture is
 * left around it */
#if defined(__ANDROID__)
static int gSdlLogicalW, gSdlLogicalH;   // the logical size applied last
static int gSdlLogicalCW, gSdlLogicalCH; // and the client size it was applied for
static SDL_SpinLock gCutoutLock;
static int gCutoutInsets[4], gAppliedCutout[4];
static int gControlsWidth, gControlsHeight, gControlsGap;
static int AndroidControlsGap(void)
{
	SDL_AtomicLock(&gCutoutLock);
	int gap = gControlsGap;
	SDL_AtomicUnlock(&gCutoutLock);
	return gap;
}

static float gAndroidDensity = 1.0f;
static ReadingLayout_t gReadingLayout;
static uint32_t gReadingChapter;

int Sdl_GameplayControlsHidden(void)
{
	return 1;
}

uint32_t Sdl_ReadingChapter(void)
{
	return gReadingChapter; // SDL engine thread
}

int Sdl_PortraitDialogueVisible(void)
{
	return gReadingVisible && gReadingLayout.panel.width && !gReadingChapter &&
		(!HudLayout_Source(gReadingLayout.source) || HudLayout_PortraitSource(gReadingLayout.source));
}

int Sdl_IsBackdropPoint(int x, int y, int width, int height)
{
	int outputWidth, outputHeight;
	int hidden = !gReadingChapter && Reading_WindowHidden();
	if((!hidden && (!Reading_TapAnywhereEnabled() || !Sdl_PortraitDialogueVisible() ||
			gReadingLayout.source.height <= 0 || gReadingLayout.source.height >= gSdlPicH || width >= height)) ||
		width <= 0 || height <= 0 || x < 0 || x >= width || y < 0 || y >= height ||
		SDL_GetRendererOutputSize(gSdlRen, &outputWidth, &outputHeight) != 0)
		return 0;
	x = (int)((int64_t)x * outputWidth / width);
	y = (int)((int64_t)y * outputHeight / height);
	return !MobileViewport_PicturePoint(gAndroidFramePicture, 1, 1, &x, &y) &&
		(hidden ||
		!MobileViewport_PicturePoint(gReadingLayout.panel, 1, 1, &x, &y) &&
		!MobileViewport_PicturePoint(gReadingLayout.controls, 1, 1, &x, &y));
}

int Sdl_DockMenuVisible(void)
{
	MobileViewport_t source = gReadingLayout.source;
	return !gReadingChapter && Reading_DockMenuVisible(source);
}

int Sdl_ReadingDockSlot(unsigned x, unsigned y)
{
	MobileViewport_t source = gReadingLayout.source;
	if(gReadingChapter || x >= 65536 || y >= 65536)
		return -1;
	return Reading_DockSlotAt(source, source.x + (int)((int64_t)x * source.width / 65536),
		source.y + (int)((int64_t)y * source.height / 65536));
}

void Sdl_ReadingTapPoint(unsigned x, unsigned y, int* px, int* py)
{
	MobileViewport_t source = gReadingLayout.source;
	*px = source.width ? source.x + (int)((int64_t)x * source.width / 65536) : gSdlPicW / 2;
	*py = source.height ? source.y + (int)((int64_t)y * source.height / 65536) : gSdlPicH / 2;
	if(!gReadingChapter)
		Reading_DialoguePoint(source, px, py);
}

void Sdl_GameplayMenuTapPoint(unsigned x, unsigned y, int* px, int* py)
{
	int width = 0, height = 0;
	SDL_GetRendererOutputSize(gSdlRen, &width, &height);
	*px = (int)((int64_t)x * width / 65536);
	*py = (int)((int64_t)y * height / 65536);
	MobileViewport_t source = gReadingLayout.source;
	if(!source.width)
	{
		if(!MobileViewport_PicturePoint(gAndroidFramePicture, gSdlPicW, gSdlPicH, px, py))
			*px = *py = -1;
		return;
	}
	if(MobileViewport_PicturePoint(gReadingLayout.panel, source.width, source.height, px, py))
	{
		*px += source.x;
		*py += source.y;
	}
	else
		*px = *py = -1;
}

float Sdl_AndroidDensity(void)
{
	float density;
	SDL_AtomicLock(&gCutoutLock);
	density = gAndroidDensity;
	SDL_AtomicUnlock(&gCutoutLock);
	return density;
}

static int WritePreviewRect(const char* name, MobileViewport_t rect, const int* rows, int count)
{
	const char* files = SDL_AndroidGetInternalStoragePath();
	char path[1024], temporary[1024];
	if(files && snprintf(path, sizeof path, "%s/%s", files, name) < (int)sizeof path &&
		snprintf(temporary, sizeof temporary, "%s/%s.tmp", files, name) < (int)sizeof temporary)
	{
		FILE* report = fopen(temporary, "w");
		if(report)
		{
			fprintf(report, "%d %d %d %d", rect.x, rect.y, rect.width, rect.height);
			for(int row = 0; row < count; ++row)
				fprintf(report, " %d", rows[row]);
			fputc('\n', report);
			if(fclose(report) == 0)
				return rename(temporary, path) == 0;
		}
	}
	return 0;
}

static void ReportNativeGameplay(ReadingLayout_t layout)
{
	static MobileViewport_t reported;
	static int previous[3 * ACTION_MENU_MAX_ITEMS], previousCount;
	int points[3 * ACTION_MENU_MAX_ITEMS];
	int count = !HudLayout_Source(layout.source) && layout.source.height == gSdlPicH ? ActionMenu_GameplayPoints(points) : 0;
	MobileViewport_t picture = layout.panel;
	for(int i = 0; i < count; i += 3)
	{
		points[i + 1] = picture.x + (points[i + 1] - layout.source.x) * picture.width / layout.source.width;
		points[i + 2] = picture.y + (points[i + 2] - layout.source.y) * picture.height / layout.source.height;
	}
	if((count || previousCount) && (count != previousCount || memcmp(&picture, &reported, sizeof picture) ||
		memcmp(points, previous, count * sizeof *points)) &&
		WritePreviewRect("preview-native-gameplay", count ? picture : (MobileViewport_t){0}, points, count))
	{
		previousCount = count;
		reported = picture;
		memcpy(previous, points, count * sizeof *points);
	}
}

static void ReportAndroidPicture(MobileViewport_t picture)
{
	static MobileViewport_t last;
	static int reported;
	if((!reported || memcmp(&picture, &last, sizeof picture) != 0) &&
		WritePreviewRect("preview-picture", picture, NULL, 0))
	{
		last = picture;
		reported = 1;
	}
}

static void ReportAndroidSurface(void)
{
	static MobileViewport_t last;
	MobileViewport_t surface = {0};
	if(SDL_GetRendererOutputSize(gSdlRen, &surface.width, &surface.height) == 0 &&
		surface.width > 0 && surface.height > 0 && memcmp(&surface, &last, sizeof surface) != 0 &&
		WritePreviewRect("preview-surface", surface, NULL, 0))
		last = surface;
}

static const char* PreviewMenuReport(uint32_t serial)
{
	if(PortraitPanel_IsHudEditor(serial))
		return "preview-layout-editor";
	if(PortraitPanel_IsSettings(serial))
		return "preview-configuration";
	if(PortraitPanel_IsKeyConfig(serial))
		return "preview-key-config";
	if(PortraitPanel_IsConfirmation(serial))
		return "preview-confirmation";
	if(PortraitPanel_IsRouteChoice(serial))
		return "preview-route-choices";
	if(PortraitPanel_IsSave(serial))
		return "preview-save-panel";
	if(PortraitPanel_IsActionMenu(serial))
		return PortraitPanel_IsGameplayMenu(serial) ? "preview-gameplay-menu" : "preview-title-menu";
	return NULL;
}

static void ReportDockPreviewPoints(ReadingLayout_t layout, uint32_t chapter)
{
	static int previous[HUD_DOCK_PREVIEW_VALUES], previousCount;
	int points[HUD_DOCK_PREVIEW_VALUES];
	int count = chapter ? 0 : HudLayout_DockPreviewPoints(layout.source, points);
	for(int i = 0; i < count; i += 3)
	{
		points[i + 1] = layout.panel.x + points[i + 1] * layout.panel.width / layout.source.width;
		points[i + 2] = layout.panel.y + points[i + 2] * layout.panel.height / layout.source.height;
	}
	if((count != previousCount || memcmp(points, previous, count * sizeof *points)) &&
		WritePreviewRect("preview-dock-points", count ? layout.panel : (MobileViewport_t){0}, points, count))
	{
		previousCount = count;
		memcpy(previous, points, count * sizeof *points);
	}
}

static void SetReadingLayout(ReadingLayout_t layout, uint32_t chapter)
{
	int pictureChanged, panelChanged, sourceChanged;
	SDL_AtomicLock(&gCutoutLock);
	pictureChanged = memcmp(&gReadingLayout.picture, &layout.picture, sizeof layout.picture) != 0;
	uint32_t previous = gReadingChapter;
	panelChanged = previous != chapter || memcmp(&gReadingLayout.panel, &layout.panel, sizeof layout.panel) != 0;
	sourceChanged = memcmp(&gReadingLayout.source, &layout.source, sizeof layout.source) != 0;
	gReadingLayout = layout;
	gReadingChapter = chapter;
	SDL_AtomicUnlock(&gCutoutLock);
	MobilePad_SetScope(chapter);
	if(getenv("BGI_PREVIEW_PRESENTATION"))
	{
		ReportDockPreviewPoints(layout, chapter);
		if(pictureChanged)
			WritePreviewRect("preview-reading-picture", layout.picture, NULL, 0);
		if(panelChanged || sourceChanged)
		{
			MobileViewport_t source = layout.source;
			if(!HudLayout_Source(source) && source.height == gSdlPicH)
				source = (MobileViewport_t){0};
			int authored[4] = {source.x, source.y, source.width, source.height};
			WritePreviewRect("preview-dialogue-panel", source.width ? layout.panel : (MobileViewport_t){0},
				source.width ? authored : NULL, source.width ? 4 : 0);
			MobileViewport_t from, to;
			if(!chapter && Reading_DialogueToolbar(source.width, &from, &to))
			{
				int row[4] = {from.x, from.y, from.width, from.height};
				WritePreviewRect("preview-dialogue-toolbar", to, row, 4);
			}
			else
				WritePreviewRect("preview-dialogue-toolbar", (MobileViewport_t){0}, NULL, 0);
		}
		const char* oldReport = PreviewMenuReport(previous);
		const char* report = PreviewMenuReport(chapter);
		if(oldReport && (!report || strcmp(oldReport, report) != 0))
			WritePreviewRect(oldReport, (MobileViewport_t){0}, NULL, 0);
		static int lastConfirmationReady;
		int confirmation = PortraitPanel_IsConfirmation(chapter);
		int confirmationReady = confirmation && ConfirmationPanel_Ready();
		int confirmationChanged = lastConfirmationReady != confirmationReady;
		lastConfirmationReady = confirmationReady;
		if(report && (panelChanged || (confirmation && confirmationChanged)))
		{
			int actions[SAVE_PANEL_HIT_MAP];
			int count = 0;
			if(PortraitPanel_IsSave(chapter))
				count = SavePanel_HitMap(chapter, actions);
			else if(PortraitPanel_IsActionMenu(chapter))
				count = ActionMenu_Items(chapter, actions);
			MobileViewport_t area = ActionMenu_HitArea(chapter, layout.panel);
			if(PortraitPanel_IsRouteChoice(chapter))
				area = RouteChoice_HitArea(layout.panel);
			else if(confirmation && !confirmationReady)
				area = (MobileViewport_t){0};
			else if(PortraitPanel_IsSaveGridConfirmation(chapter))
				area = SavePanel_ConfirmationRegion(layout.panel);
			else if(chapter & CONFIRMATION_GAMEPLAY_FLAG && confirmation)
				area = ConfirmationPanel_Region(layout.panel);
			WritePreviewRect(report, area, actions, count);
		}
	}
}

static MobileViewport_t AndroidSafeOutput(void)
{
	MobileViewport_t output = {0};
	if(SDL_GetRendererOutputSize(gSdlRen, &output.width, &output.height) != 0)
		return (MobileViewport_t){0};
	MobileViewport_t safe = MobileViewport_Inset(output, gAppliedCutout[0], gAppliedCutout[1], gAppliedCutout[2], gAppliedCutout[3]);
	return MobileViewport_CenterLandscape(output, safe);
}

static int AndroidReadingLayout(ReadingLayout_t* layout, const Bmp_t* panel, uint32_t chapter, MobileViewport_t source)
{
	MobileViewport_t safe = AndroidSafeOutput();
	if(PortraitPanel_IsSettings(chapter) || PortraitPanel_IsCoverTitle(chapter) ||
		PortraitPanel_IsSaveGrid(chapter) || PortraitPanel_IsComposedConfirmation(chapter) ||
		PortraitPanel_IsBacklog(chapter) ||
		PortraitPanel_IsHudEditor(chapter) || PortraitPanel_IsLandscapeFullBleed(chapter))
	{
		MobileViewport_t output = {0};
		SDL_GetRendererOutputSize(gSdlRen, &output.width, &output.height);
		return PortraitPanel_Layout(layout, chapter, output, gSdlPicW, gSdlPicH, panel->w, panel->h, 0);
	}
	int width, height, gap;
	SDL_AtomicLock(&gCutoutLock);
	width = gControlsWidth;
	height = gControlsHeight;
	gap = gControlsGap;
	SDL_AtomicUnlock(&gCutoutLock);
	if(gap <= 0)
		gap = safe.width / 36;
	if(PortraitPanel_IsRouteChoice(chapter) && !HudLayout_Source(source))
		return RouteChoice_Layout(layout, safe, gSdlPicW, gSdlPicH, panel->w, panel->h, width, height, gap);
	if(HudLayout_Source(source))
	{
		int fitted = HudLayout_GameLayout(layout, safe, source, gap);
		if(fitted && !HudLayout_PortraitSource(source))
			layout->controls = MobileViewport_HandedControls(safe, layout->picture, width, height, height, gap,
				Reading_LeftHandControls());
		return fitted;
	}
	if(chapter)
		return PortraitPanel_Layout(layout, chapter, safe, gSdlPicW, gSdlPicH, panel->w, panel->h, gap);
	if(!Reading_AuthoredLayout(layout, safe, gSdlPicW, gSdlPicH, panel->w, panel->h, gap))
		return 0;
	MobileViewport_t story = Reading_StoryPicture(safe, gSdlPicW, gSdlPicH, gap);
	if(story.width)
		layout->picture = story;
	return 1;
}

JNIEXPORT void JNICALL Java_org_subahibi_mobile_PlayerActivity_nativeDisplayCutout(
	JNIEnv* env, jclass type, jint left, jint top, jint right, jint bottom)
{
	(void)env;
	(void)type;
	SDL_AtomicLock(&gCutoutLock);
	gCutoutInsets[0] = left;
	gCutoutInsets[1] = top;
	gCutoutInsets[2] = right;
	gCutoutInsets[3] = bottom;
	SDL_AtomicUnlock(&gCutoutLock);
}

JNIEXPORT jintArray JNICALL Java_org_subahibi_mobile_PlayerActivity_nativeTouchFeather(JNIEnv* env, jclass type)
{
	jint pixels[2 + TOUCH_FEATHER_MAX_PIXELS];
	int width, height;
	(void)type;
	if(!Reading_TouchFeatherEnabled() ||
		!TouchFeedback_Copy((uint32_t*)(pixels + 2), TOUCH_FEATHER_MAX_PIXELS, &width, &height))
		return NULL;
	pixels[0] = width;
	pixels[1] = height;
	jsize size = 2 + width * height;
	jintArray result = (*env)->NewIntArray(env, size);
	if(result)
		(*env)->SetIntArrayRegion(env, result, 0, size, pixels);
	return result;
}

JNIEXPORT jboolean JNICALL Java_org_subahibi_mobile_PlayerActivity_nativeTouchFeatherPose(
	JNIEnv* env, jclass type, jint elapsed, jfloatArray values)
{
	TouchFeatherPose_t pose;
	(void)type;
	if(StartupIntro_Active() || !TouchFeedback_Pose(elapsed, &pose))
		return JNI_FALSE;
	const jfloat frame[] = {pose.drop, pose.degrees, pose.opacity};
	(*env)->SetFloatArrayRegion(env, values, 0, 3, frame);
	return JNI_TRUE;
}

JNIEXPORT jintArray JNICALL Java_org_subahibi_mobile_PlayerActivity_nativePresentation(
	JNIEnv* env, jclass type, jint width, jint height, jint button_width, jint button_min_width,
	jint button_height, jint gap, jfloat density)
{
	static MobileViewport_t reportedControls;
	static int reported;
	int insets[4];
	int movie = SDL_AtomicGet(&gMovieVisible);
	uint32_t chapter;
	ReadingLayout_t layout;
	jintArray result;
	(void)type;
	SDL_AtomicLock(&gCutoutLock);
	memcpy(insets, gCutoutInsets, sizeof insets);
	gControlsWidth = button_width;
	gControlsHeight = button_height;
	gControlsGap = gap;
	gAndroidDensity = density > 0.0f ? density : 1.0f;
	layout = gReadingLayout;
	chapter = gReadingChapter;
	MobileViewport_t nativePicture = gAndroidFramePicture;
	SDL_AtomicUnlock(&gCutoutLock);
	if(movie)
	{
		layout = (ReadingLayout_t){0};
		chapter = 0;
	}
	else if(!layout.panel.width || (width >= height && !PortraitPanel_IsConfirmation(chapter) &&
		!PortraitPanel_IsOrientation(chapter) && !PortraitPanel_IsHudEditor(chapter) &&
		!PortraitPanel_IsRouteChoice(chapter) &&
		!PortraitPanel_IsLandscapeFullBleed(chapter) && !HudLayout_Source(layout.source)) ||
		layout.panel.x + layout.panel.width > width ||
		layout.panel.y + layout.panel.height > height)
	{
		MobileViewport_t output = {0, 0, width, height};
		MobileViewport_t region = MobileViewport_CenterLandscape(output,
			MobileViewport_Inset(output, insets[0], insets[1], insets[2], insets[3]));
		/* Every supported Subahibi edition uses a 4:3 authored scene. */
		MobileViewport_t picture = MobileViewport_Fit(4, 3, region);
		layout = (ReadingLayout_t){0};
		chapter = 0;
		layout.controls = MobileViewport_HandedControls(region, picture, button_width, button_min_width, button_height,
			gap, Reading_LeftHandControls());
	}
	if(Sdl_GameplayControlsHidden())
		layout.controls = (MobileViewport_t){0};
	if(getenv("BGI_PREVIEW_PRESENTATION") &&
		(!reported || memcmp(&reportedControls, &layout.controls, sizeof reportedControls) != 0) &&
		WritePreviewRect("preview-controls", layout.controls, NULL, 0))
	{
		fprintf(stderr, "preview: controls view=%dx%d insets=%d,%d,%d,%d width=%d/%d result=%d,%d,%d,%d\n",
			width, height, insets[0], insets[1], insets[2], insets[3], button_min_width, button_width,
			layout.controls.x, layout.controls.y, layout.controls.width, layout.controls.height);
		reportedControls = layout.controls;
		reported = 1;
	}
	result = (*env)->NewIntArray(env, 9);
	if(result)
	{
		uint32_t pointer = !movie && !chapter && SDL_AtomicGet(&gNativeGameplayMenu) ? SDL_GAMEPLAY_MENU_POINTER : chapter;
		if(pointer == SDL_GAMEPLAY_MENU_POINTER)
			layout.panel = (MobileViewport_t){0, 0, width, height};
		else if(!movie && !pointer && SDL_AtomicGet(&gNativeBacklog) && nativePicture.width > 0 &&
			nativePicture.height > 0 && nativePicture.x + nativePicture.width <= width &&
			nativePicture.y + nativePicture.height <= height)
		{
			pointer = BACKLOG_NATIVE_POINTER_SERIAL;
			layout.panel = nativePicture;
		}
		const jint values[9] = {layout.panel.x, layout.panel.y, layout.panel.width, layout.panel.height,
			layout.controls.x, layout.controls.y, layout.controls.width, layout.controls.height, (jint)pointer};
		(*env)->SetIntArrayRegion(env, result, 0, 9, values);
	}
	return result;
}

JNIEXPORT jboolean JNICALL Java_org_subahibi_mobile_PlayerActivity_nativeAllowsOtherAudio(JNIEnv* env, jclass type)
{
	(void)env;
	(void)type;
	return Reading_AllowsOtherAudio() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL Java_org_subahibi_mobile_PlayerActivity_nativeAudioPreferenceReady(JNIEnv* env, jclass type)
{
	(void)env;
	(void)type;
	return Reading_AudioPreferenceReady() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jint JNICALL Java_org_subahibi_mobile_PlayerActivity_nativeOrientation(JNIEnv* env, jclass type)
{
	(void)env;
	(void)type;
	return Reading_Orientation();
}

static void ApplySafeViewport(const int insets[4])
{
	MobileViewport_t size = {0, 0, 0, 0};
	MobileViewport_t safe, fit;
	if(!(insets[0] || insets[1] || insets[2] || insets[3]) ||
		SDL_GetRendererOutputSize(gSdlRen, &size.width, &size.height) != 0)
		return;
	safe = MobileViewport_Inset(size, insets[0], insets[1], insets[2], insets[3]);
	fit = MobileViewport_Fit(gSdlPicW, gSdlPicH, MobileViewport_CenterLandscape(size, safe));
	SetAndroidPicture(fit);
}

static void SetAndroidPicture(MobileViewport_t fit)
{
	SDL_Rect viewport = {fit.x, fit.y, fit.width, fit.height};
	if(fit.width <= 0 || fit.height <= 0)
		return;
	SDL_AtomicLock(&gCutoutLock);
	gAndroidFramePicture = fit;
	SDL_AtomicUnlock(&gCutoutLock);
	SDL_RenderSetScale(gSdlRen, 1.0f, 1.0f);
	if(SDL_RenderSetViewport(gSdlRen, &viewport) != 0 ||
		SDL_RenderSetScale(gSdlRen, (float)fit.width / gSdlPicW, (float)fit.height / gSdlPicH) != 0)
		SDL_RenderSetLogicalSize(gSdlRen, gSdlPicW, gSdlPicH);
}
#endif

void Sdl_ApplyLogical(void)
{
	if(!gSdlRen)
		return;
#if defined(__ANDROID__)
	int insets[4];
	SDL_AtomicLock(&gCutoutLock);
	memcpy(insets, gCutoutInsets, sizeof insets);
	SDL_AtomicUnlock(&gCutoutLock);
	/* one apply per surface state: repeated window events would otherwise
	 * black the window again for the same logical size */
	if(gSdlLogicalW == gSdlPicW && gSdlLogicalH == gSdlPicH &&
		gSdlLogicalCW == gSdlClientW && gSdlLogicalCH == gSdlClientH &&
		memcmp(insets, gAppliedCutout, sizeof insets) == 0)
	{
		Sdl_LogGeometry("logical size unchanged"); // the cache skipped the apply
		return;
	}
	gSdlLogicalW = gSdlPicW;
	gSdlLogicalH = gSdlPicH;
	gSdlLogicalCW = gSdlClientW;
	gSdlLogicalCH = gSdlClientH;
	memcpy(gAppliedCutout, insets, sizeof insets);
#endif
	SDL_RenderSetLogicalSize(gSdlRen, gSdlPicW, gSdlPicH);
#if defined(__ANDROID__)
	ApplySafeViewport(insets);
#endif
	Sdl_FillBlack();
#if defined(__ANDROID__)
	Sdl_LogGeometry("logical size applied");
#endif
}

// a float to an int, rounding to the nearer one on both sides of zero
static int RoundF(float v)
{
	return (int)(v < 0 ? v - 0.5f : v + 0.5f);
}

void Sdl_WindowToPicture(float wx, float wy, int* px, int* py)
{
	float lx = wx, ly = wy;
	if(gSdlRen)
		SDL_RenderWindowToLogical(gSdlRen, (int)wx, (int)wy, &lx, &ly);
	*px = RoundF(lx);
	*py = RoundF(ly);
#if defined(__ANDROID__)
	/* a point in the letterbox around the picture is not a picture
	 * coordinate: clamp a tap there to the nearest picture pixel */
	if(*px < 0)
		*px = 0;
	else if(*px >= gSdlPicW)
		*px = gSdlPicW - 1;
	if(*py < 0)
		*py = 0;
	else if(*py >= gSdlPicH)
		*py = gSdlPicH - 1;
#endif
}

void Sdl_PictureToWindow(float px, float py, int* wx, int* wy)
{
	int x = RoundF(px), y = RoundF(py);
	if(gSdlRen)
		SDL_RenderLogicalToWindow(gSdlRen, px, py, &x, &y);
	*wx = x;
	*wy = y;
}

// GetWindowRect: the frame's rectangle on the screen; in full screen the picture at (0, 0)
void OS_WindowGetRect(int* x, int* y, int* w, int* h)
{
	int fw = 0, fh = 0;
	if(!gSdlWin)
	{
		*x = *y = 0;
		*w = gSdlClientW;
		*h = gSdlClientH;
		return;
	}
	if(gSdlFullscreen)
	{
		*x = *y = 0;
		*w = gSdlPicW;
		*h = gSdlPicH;
		return;
	}
	SDL_GetWindowPosition(gSdlWin, x, y);
	OS_FrameMetrics(&fw, &fh);
	*w = gSdlClientW + fw;
	*h = gSdlClientH + fh;
}

// ---- creation -----------------------------------------------------------------------------------

/* Create the main window, hidden: the client size the engine asked for, the
 * title as OsCommon_MainTitle spells it, a renderer with the picture as its
 * logical size and the arrow cursor.  Raises `created`.  0 without a video
 * device or when a window exists already. */
int OS_WindowCreate(const OsWindowDesc_t* d)
{
	char title[0x400], utf8[0x400];
	Uint32 flags = SDL_WINDOW_HIDDEN | SDL_WINDOW_ALLOW_HIGHDPI;
	int x, y;
	if(!d || gSdlWin)
		return 0;
	if(!Sdl_EnsureVideo())
		return 0;
	OS_ScreenSize(&gSdlScreenW, &gSdlScreenH);
	gSdlClientW = d->width > 0 ? d->width : 800;
	gSdlClientH = d->height > 0 ? d->height : 600;
	gSdlPicW = gSdlClientW;
	gSdlPicH = gSdlClientH;
	OsCommon_MainTitle(title, sizeof title, d->title);
	OsPosix_SjisToUtf8(title, utf8, sizeof utf8);
	x = d->x;
	y = d->y;
	if(x < -32000 || y < -32000) // a nonsense position (negative magic values): let the window manager place it
		x = y = SDL_WINDOWPOS_UNDEFINED;
#if defined(__ANDROID__)
	/* A phone has one window, always full screen: the size the engine asks
	 * for is only the picture size, which the renderer scales onto the
	 * display with the aspect kept. */
	SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight Portrait PortraitUpsideDown");
	flags = SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_ALLOW_HIGHDPI | SDL_WINDOW_RESIZABLE;
	x = y = SDL_WINDOWPOS_UNDEFINED;
#endif
	gSdlWin = SDL_CreateWindow(utf8, x, y, gSdlClientW, gSdlClientH, flags);
	if(!gSdlWin)
	{
		fprintf(stderr, "sdl: SDL_CreateWindow failed: %s\n", SDL_GetError());
		return 0;
	}
	// bilinear when the picture is scaled into the window (the engine draws at the picture's size)
	SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
	gSdlRen = SDL_CreateRenderer(gSdlWin, -1, SDL_RENDERER_ACCELERATED);
	if(!gSdlRen)
		gSdlRen = SDL_CreateRenderer(gSdlWin, -1, 0); // software
	if(!gSdlRen)
	{
		fprintf(stderr, "sdl: SDL_CreateRenderer failed: %s\n", SDL_GetError());
		SDL_DestroyWindow(gSdlWin);
		gSdlWin = NULL;
		return 0;
	}
	SDL_SetRenderDrawColor(gSdlRen, 0, 0, 0, 255);
	gSdlMainDc.child = -1;
	gSdlAlive = 1;
	gSdlShown = 0;
	gSdlActive = 0;
	gSdlMinimized = 0;
#if defined(__ANDROID__)
	gSdlFullscreen = 1; // the window covers the display, whatever the engine switches to
#else
	gSdlFullscreen = 0;
#endif
	gSdlCloseRequested = gSdlQuitPosted = 0;
	memset(gSdlKeys, 0, sizeof gSdlKeys);
	Sdl_CursorApply();
#if defined(__ANDROID__)
	Sdl_SyncClientSize(); // the full-screen size SDL really got, in points
#endif
	Sdl_ApplyLogical();
	if(gSdlHandlers.created)
		gSdlHandlers.created();
	return 1;
}

/* DestroyWindow: the texture, the renderer and the window go, then SDL
 * itself (nothing else in the engine draws after this); `destroyed` is
 * raised before the return, as WM_DESTROY is */
void OS_WindowDestroy(void)
{
	if(!gSdlWin)
		return;
	DropTexture();
#if defined(__ANDROID__)
	DropMovieTexture();
	SDL_DestroyTexture(gReadingPanelTexture);
	SDL_DestroyTexture(gReadingArtTexture);
	SDL_DestroyTexture(gReadingBackdropTexture);
	gReadingPanelTexture = gReadingArtTexture = gReadingBackdropTexture = NULL;
	SetReadingLayout((ReadingLayout_t){0}, 0);
	gReadingVisible = 0;
#endif
	if(gSdlRen)
	{
		SDL_DestroyRenderer(gSdlRen);
		gSdlRen = NULL;
	}
	SDL_DestroyWindow(gSdlWin);
	gSdlWin = NULL;
	Sdl_ShutdownVideo();
	gSdlAlive = 0;
	gSdlShown = 0;
	gSdlActive = 0;
	gSdlMinimized = 0;
	gSdlFullscreen = 0;
	if(gSdlHandlers.destroyed)
		gSdlHandlers.destroyed();
}

int OS_WindowAlive(void)
{
	return gSdlAlive;
}

// show (raised) or hide the window
void OS_WindowShow(int show)
{
	if(!gSdlWin)
		return;
	if(show)
	{
		SDL_ShowWindow(gSdlWin);
		SDL_RaiseWindow(gSdlWin);
		gSdlShown = 1;
		Sdl_SyncClientSize();
		Sdl_ApplyLogical();
	}
	else
	{
		SDL_HideWindow(gSdlWin);
		gSdlShown = 0;
	}
}

// the title with " - OpenBGI" appended; NULL leaves "OpenBGI" alone, as SetWindowTextA(NULL) clears the text
void OS_WindowSetTitle(const char* t)
{
	char title[0x400], utf8[0x400];
	if(!gSdlWin)
		return;
	OsCommon_MainTitle(title, sizeof title, t);
	OsPosix_SjisToUtf8(title, utf8, sizeof utf8);
	SDL_SetWindowTitle(gSdlWin, utf8);
}

// move the frame's corner to (x, y); ignored in full screen
void OS_WindowMove(int x, int y)
{
#if defined(__ANDROID__)
	/* the window covers the display: its position is not the engine's */
	BGI_UNUSED(x);
	BGI_UNUSED(y);
#else
	if(!gSdlWin || gSdlFullscreen)
		return;
	SDL_SetWindowPosition(gSdlWin, x, y);
#endif
}

int OS_WindowMinimized(void)
{
	return gSdlMinimized;
}

int OS_WindowActive(void)
{
	return gSdlActive;
}

// iconify; the window event SDL_WINDOWEVENT_MINIMIZED reports it
void OS_WindowMinimize(void)
{
	if(gSdlWin)
		SDL_MinimizeWindow(gSdlWin);
}

// like posting WM_CLOSE: `close_request` from the next pump
void OS_WindowClose(void)
{
	gSdlCloseRequested = 1;
}

/* SIGTERM / SIGINT (process.c): the quit the window manager's close would
 * post once the engine agreed to it (gSdlHandlers.quit), so that an
 * unattended run ends through the engine's own shutdown (and writes
 * BGI_OPSTAT).  Only a flag is set: the pump raises the event.  This runs in
 * a signal handler, so nothing of SDL may be touched here. */
void OsPosix_RequestClose(void)
{
	gSdlQuitPosted = 1;
}

// no IME status window to show or hide: SDL has no input method of its own
void OS_ImeStatus(int open)
{
	BGI_UNUSED(open);
}

// ---- display modes ------------------------------------------------------------------------------

/* no mode switch: the requested mode is remembered (window.c's scaling shows
 * the picture centred on the desktop) and the depth is ignored; 1 when the
 * size is usable */
int OS_DisplaySetMode(int fullscreen, int w, int h, int bpp)
{
	BGI_UNUSED(fullscreen);
	BGI_UNUSED(bpp);
	if(w <= 0 || h <= 0)
		return 0;
	return 1;
}

// nothing was switched, so there is nothing to restore
void OS_DisplayRestore(void)
{
}

// the window over the whole desktop with the picture scaled onto it
void OS_WindowSetFullscreen(int modeW, int modeH)
{
	if(!gSdlWin)
		return;
	OS_ScreenSize(&gSdlScreenW, &gSdlScreenH);
	gSdlFullscreen = 1;
#if defined(__ANDROID__)
	SetPicture(modeW, modeH);
#else
	BGI_UNUSED(modeW);
	BGI_UNUSED(modeH);
	SDL_SetWindowFullscreen(gSdlWin, SDL_WINDOW_FULLSCREEN_DESKTOP);
#endif
	Sdl_SyncClientSize();
	Sdl_ApplyLogical();
}

// back to (or still) a framed window of clientW x clientH at the outer origin (x, y)
void OS_WindowSetWindowed(int x, int y, int clientW, int clientH)
{
#if defined(__ANDROID__)
	/* there is no windowed mode on a phone: the window keeps the display's
	 * size and the picture is scaled onto it, centred and letterboxed */
	BGI_UNUSED(x);
	BGI_UNUSED(y);
	if(!gSdlWin)
		return;
	SetPicture(clientW, clientH);
	Sdl_SyncClientSize();
	Sdl_ApplyLogical();
#else
	if(!gSdlWin)
		return;
	if(gSdlFullscreen)
	{
		gSdlFullscreen = 0;
		SDL_SetWindowFullscreen(gSdlWin, 0);
	}
	SetPicture(clientW, clientH);
	gSdlClientW = clientW > 0 ? clientW : gSdlClientW;
	gSdlClientH = clientH > 0 ? clientH : gSdlClientH;
	SDL_SetWindowSize(gSdlWin, gSdlClientW, gSdlClientH);
	SDL_SetWindowPosition(gSdlWin, x, y);
	Sdl_SyncClientSize();
	Sdl_ApplyLogical();
#endif
}

// the picture the engine draws: the renderer's logical size (scaled into a client area of another size)
static void SetPicture(int w, int h)
{
	if(w <= 0 || h <= 0)
		return;
	if(gSdlPicW == w && gSdlPicH == h)
		return;
	gSdlPicW = w;
	gSdlPicH = h;
	DropTexture(); // it is of the picture's size
	Sdl_ApplyLogical();
}
