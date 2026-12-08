/*
 * This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * window.c - the Apple back end's main window: an image of the client area
 *            that the application draws (with Metal), the input the
 *            application queues, the cursor and key state, the dialogs,
 *            and the stubs of what a phone, a tablet, a TV or a headset
 *            has no counterpart for
 *
 * There is no window system between the engine and the screen: the
 * engine's presents (OS_BlitToWindow, OS_StretchToWindow) write into
 * gAppleFrame, an image of the client size (the display mode's size in full
 * screen), and the application uploads it whenever gAppleFrameSerial
 * changed (AppleHost_LockFrame, host.c) and scales it to the screen.  The
 * client area therefore always starts at (0, 0) of the "screen": client
 * and screen coordinates are the same.
 *
 * Input reaches the queue from the application's thread (host.c) and the
 * engine thread takes one message per OS_PumpMessages, as the original's
 * PeekMessage loop does.  Child windows ("B0 1x") and the text entry
 * ("B0 2x") do not exist here: their functions fail or do nothing, which
 * the engine reports the way it reports a window it could not create;
 * SubarashikihibiHD uses neither.  Message boxes go to the application
 * (AppleHost_SetMessageBoxHandler).
 */
#include "bgi/display.h"
#include "apple_internal.h"
#include "bgi/gfx.h"
#include "bgi/gfx/hud_layout.h"
#include "bgi/gfx/reading.h"
#include "bgi/gfx/scene_edges.h"
#include "bgi/gfx/portrait_panel.h"
#include "bgi/gfx/backlog_panel.h"
#include "bgi/input.h"
#include "bgi/mobile_pad.h"
#include "bgi/movie_mpeg.h"
#include "bgi/sys.h"

#include <stdatomic.h>
#include <stdlib.h>

pthread_mutex_t gAppleFrameLock = PTHREAD_MUTEX_INITIALIZER;
uint32_t* gAppleFrame;
int gAppleFrameW, gAppleFrameH;
uint32_t gAppleFrameSerial;
int gAppleStartupIntroFrame;
static atomic_int gPortraitReading;
static atomic_int gGameplayMenuActive;
static atomic_int gNativeBacklogActive;
static atomic_int gReadingWindowHidden;
static MobileViewport_t gReadingOutput, gReadingSafe;
static int gReadingGap;
static uint32_t* gReadingArt;
static uint32_t* gReadingPanel;
static uint32_t* gReadingBackdrop;
static int gReadingBackdropWidth, gReadingBackdropHeight;
static size_t gReadingArtCapacity, gReadingPanelCapacity, gReadingBackdropCapacity;
static uint32_t gReadingSerial;
static uint32_t gReadingChapter;
static MobileViewport_t gDialogueSource, gStoryPicture, gStorySafe;
static int gReadingWidth, gReadingHeight;
static int gReadingFallback;

static OsEventHandlers_t gH;                      // the engine's callbacks (OS_SetEventHandlers)
static int gAlive, gShown, gActive = 1;           // the window exists / is visible / has the focus
static int gAppleFullscreen;                      // the Apple window covers a display mode
static int gClientW = 800, gClientH = 600;        // the windowed client size
static int gModeW, gModeH;                        // the display mode of full screen (0 = none yet)
static int gCursorCount;                          // the ShowCursor counter (shown at >= 0)
static volatile int gQuitPosted;                  // OS_PostQuit, delivered by the next pump
static volatile int gCloseRequested;              // OS_WindowClose
static uint8_t gKeys[256];                        // 1 per virtual key held down
static int gMouseX, gMouseY;                      // the pointer in client pixels
static int gLastClickBtn = -1;                    // double-click detection: the last press's button,
static uint32_t gLastClickTime;                   // its time,
static int gLastClickX, gLastClickY;              // and its place
static int gDc;                                   // the one device context: its address is the handle

// the virtual keys of the mouse buttons: VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2
static const int kButtonVk[5] = {0x01, 0x02, 0x04, 0x05, 0x06};

// ---- the event queue ------------------------------------------------------------------------

typedef struct AppleEvent
{
	int type, a, b, c, d;
	char padName[96];
} AppleEvent_t;

#define QUEUE_SIZE 1024
static AppleEvent_t gQueue[QUEUE_SIZE];
static int gQueueHead, gQueueTail; // read at head, written at tail
static pthread_mutex_t gQueueLock = PTHREAD_MUTEX_INITIALIZER;
static atomic_int gAcceptInput = 1;
static atomic_int gAcceptPad;
static int gPadOverflow;

static int IsInput(int type)
{
	return type >= APPLE_EV_KEY && type <= APPLE_EV_PAD_TOUCH;
}

static int IsPadState(int type)
{
	return type == APPLE_EV_PAD_BUTTON || type == APPLE_EV_PAD_AXIS;
}

/* The host calls this with the queue locked. A pad release from a covered
 * view or disconnected device must not reach the next input owner. */
static void DiscardPadEvents(int id)
{
	int read, write = gQueueHead;
	for(read = gQueueHead; read != gQueueTail; read = (read + 1) % QUEUE_SIZE)
	{
		const AppleEvent_t* event = &gQueue[read];
		if(!IsPadState(event->type) || (id > 0 && event->a != id))
		{
			gQueue[write] = *event;
			write = (write + 1) % QUEUE_SIZE;
		}
	}
	gQueueTail = write;
}

static void PushEvent(int type, int a, int b, int c, int d, const char* padName)
{
	int next;
	pthread_mutex_lock(&gQueueLock);
	if(type == APPLE_EV_ACTIVATE)
	{
		gAcceptInput = a != 0;
		if(!a)
		{
			/* Preserve close and repaint requests while dropping input
			 * that the engine has yet to consume. */
			int read, write = gQueueHead;
			for(read = gQueueHead; read != gQueueTail; read = (read + 1) % QUEUE_SIZE)
				if(!IsInput(gQueue[read].type))
				{
					gQueue[write] = gQueue[read];
					write = (write + 1) % QUEUE_SIZE;
				}
			gQueueTail = write;
		}
	}
	if(type == APPLE_EV_PAD_AVAILABLE)
	{
		gAcceptPad = a;
		if(!a)
			DiscardPadEvents(0);
	}
	else if(type == APPLE_EV_PAD_DISCONNECT)
		DiscardPadEvents(a);
	else if(type == APPLE_EV_PAD_TOUCH)
		DiscardPadEvents(0);
	if((!gAcceptInput && IsInput(type)) || (!gAcceptPad && IsPadState(type)))
	{
		pthread_mutex_unlock(&gQueueLock);
		return;
	}
	if(type == APPLE_EV_MOVE && gQueueTail != gQueueHead)
	{ // coalesce consecutive moves: only the newest position matters
		int last = (gQueueTail + QUEUE_SIZE - 1) % QUEUE_SIZE;
		if(gQueue[last].type == APPLE_EV_MOVE)
		{
			gQueue[last].a = a;
			gQueue[last].b = b;
			pthread_mutex_unlock(&gQueueLock);
			return;
		}
	}
	next = (gQueueTail + 1) % QUEUE_SIZE;
	if(next != gQueueHead)
	{
		gQueue[gQueueTail].type = type;
		gQueue[gQueueTail].a = a;
		gQueue[gQueueTail].b = b;
		gQueue[gQueueTail].c = c;
		gQueue[gQueueTail].d = d;
		if(type == APPLE_EV_PAD_CONNECT)
			snprintf(gQueue[gQueueTail].padName, sizeof gQueue[gQueueTail].padName, "%s", padName ? padName : "");
		gQueueTail = next;
	}
	else if(IsPadState(type) || type == APPLE_EV_PAD_TOUCH || type == APPLE_EV_PAD_AVAILABLE ||
		type == APPLE_EV_PAD_DISCONNECT)
	{
		/* A dropped release would otherwise leave a button or stick held. */
		DiscardPadEvents(0);
		gPadOverflow = 1;
	}
	pthread_mutex_unlock(&gQueueLock);
}

void AppleWindow_PushEvent(int type, int a, int b, int c, int d)
{
	PushEvent(type, a, b, c, d, NULL);
}

void AppleWindow_PushPadConnect(int id, const char* name)
{
	PushEvent(APPLE_EV_PAD_CONNECT, id, 0, 0, 0, name);
}

static int PopEvent(AppleEvent_t* out)
{
	int ok = 0;
	pthread_mutex_lock(&gQueueLock);
	if(gPadOverflow)
	{
		gPadOverflow = 0;
		*out = (AppleEvent_t){.type = APPLE_EV_PAD_AVAILABLE};
		ok = 1;
	}
	else if(gQueueHead != gQueueTail)
	{
		*out = gQueue[gQueueHead];
		gQueueHead = (gQueueHead + 1) % QUEUE_SIZE;
		ok = 1;
	}
	pthread_mutex_unlock(&gQueueLock);
	return ok;
}

void AppleWindow_Reset(void)
{
	pthread_mutex_lock(&gQueueLock);
	gQueueHead = gQueueTail = 0;
	gAcceptPad = 0;
	gPadOverflow = 0;
	pthread_mutex_unlock(&gQueueLock);
	pthread_mutex_lock(&gAppleFrameLock);
	free(gReadingArt);
	free(gReadingPanel);
	free(gReadingBackdrop);
	gReadingArt = gReadingPanel = gReadingBackdrop = NULL;
	gReadingArtCapacity = gReadingPanelCapacity = gReadingBackdropCapacity = 0;
	gReadingWidth = gReadingHeight = 0;
	gReadingFallback = gReadingBackdropWidth = gReadingBackdropHeight = 0;
	gStoryPicture = (MobileViewport_t){0};
	gReadingSerial = 0;
	pthread_mutex_unlock(&gAppleFrameLock);
	gQuitPosted = gCloseRequested = 0;
	memset(gKeys, 0, sizeof gKeys);
	gActive = gAcceptInput;
}

void AppleHost_SetReadingViewport(MobileViewport_t output, MobileViewport_t safe, int gap)
{
	pthread_mutex_lock(&gAppleFrameLock);
	int changed = memcmp(&gReadingOutput, &output, sizeof output) ||
		memcmp(&gReadingSafe, &safe, sizeof safe) || gReadingGap != gap;
	gReadingOutput = output;
	gReadingSafe = safe;
	gReadingGap = gap;
	atomic_store(&gPortraitReading, output.width > 0 && output.width < output.height);
	pthread_mutex_unlock(&gAppleFrameLock);
	if(changed)
		AppleWindow_PushEvent(APPLE_EV_PAINT, 0, 0, 0, 0);
}

void AppleHost_ConfigScroll(uint32_t serial, int delta)
{
	AppleWindow_PushEvent(APPLE_EV_CONFIG_SCROLL, (int)serial, delta, 0, 0);
}

void AppleHost_ConfigPointer(uint32_t serial, int phase, int x, int y)
{
	AppleWindow_PushEvent(APPLE_EV_CONFIG_POINTER, (int)serial, phase, x, y);
}

void AppleHost_HudPinch(uint32_t serial, int phase, int x, int y, int span)
{
	int packed = (BGI_MAX(0, BGI_MIN(1048576, span)) << 3) | (phase & 7);
	AppleWindow_PushEvent(APPLE_EV_HUD_PINCH, (int)serial, packed, x, y);
}

void AppleHost_ChapterTap(uint32_t serial, int x, int y)
{
	AppleWindow_PushEvent(APPLE_EV_CHAPTER, (int)serial, x, y, 0);
}

void AppleWindow_AddReadingFrame(AppleHostFrame_t* out)
{
	if(gReadingFallback)
		out->pixels = gReadingArt;
	out->readingArt = gReadingWidth > 0 ? gReadingArt : NULL;
	out->readingPanel = gReadingWidth > 0 ? gReadingPanel : NULL;
	out->dialogueSource = gReadingWidth > 0 ? gDialogueSource : (MobileViewport_t){0};
	out->storyPicture = gStoryPicture;
	out->storySafe = gStorySafe;
	out->readingBackdropWidth = gReadingBackdropWidth;
	out->readingBackdropHeight = gReadingBackdropHeight;
	out->readingBackdrop = gReadingBackdropWidth ? gReadingBackdrop : NULL;
	out->readingWidth = gReadingWidth;
	out->readingHeight = gReadingHeight;
	out->readingChapter = gReadingWidth > 0 ? gReadingChapter : 0;
}

static int CopyReadingBitmap(uint32_t** target, size_t* capacity, const Bmp_t* bitmap)
{
	size_t size = (size_t)bitmap->w * (size_t)bitmap->h;
	if(bitmap->bpp != 4)
		return 0;
	if(size > *capacity)
	{
		uint32_t* storage = (uint32_t*)realloc(*target, size * sizeof(uint32_t));
		if(!storage)
			return 0;
		*target = storage;
		*capacity = size;
	}
	for(int y = 0; y < bitmap->h; y++)
		memcpy(*target + (size_t)y * bitmap->w, bitmap->pixels + (size_t)y * bitmap->pitch,
			(size_t)bitmap->w * sizeof(uint32_t));
	return 1;
}

/* The engine thread prepares both images. Only the copied, locked surfaces
 * cross to the Metal view, never a live window or a text wait. */
static void PublishReadingLocked(void)
{
	uint32_t serial, chapter = 0;
	DispObj_t* window;
	const Bmp_t* panel = NULL;
	MobileViewport_t source = {0};
	PortraitPanel_Viewport(gReadingOutput, gReadingSafe, gReadingGap);
	atomic_store(&gGameplayMenuActive, ActionMenu_NativeGameplay());
	if(!gMoviePlaying && !gAppleStartupIntroFrame)
		panel = Reading_Panel(&serial, &window, &chapter, &source);
	atomic_store(&gNativeBacklogActive, !chapter && !gMoviePlaying && !gAppleStartupIntroFrame &&
		BacklogPanel_NativeTouchReady());
	atomic_store(&gReadingWindowHidden, !chapter && !gMoviePlaying &&
		!gAppleStartupIntroFrame && Reading_WindowHidden());
	const Bmp_t* art = panel ? Reading_Artwork(window) : NULL;
	int route = PortraitPanel_IsRouteChoice(chapter);
	int scene = !chapter || route || PortraitPanel_IsStandaloneConfirmation(chapter);
	if(panel && scene)
		art = Reading_SceneArtwork(art);
	gReadingWidth = gReadingHeight = 0;
	gReadingFallback = 0;
	gReadingBackdropWidth = gReadingBackdropHeight = 0;
	gStoryPicture = (MobileViewport_t){0};
	MobileViewport_t picture = MobileViewport_Fit(gAppleFrameW, gAppleFrameH, gReadingSafe);
	ReadingLayout_t layout;
	if(panel && route && HudLayout_Source(source) && HudLayout_GameLayout(&layout, gReadingSafe, source, gReadingGap))
		picture = layout.picture;
	else if(panel && route && RouteChoice_Layout(&layout, gReadingSafe, gAppleFrameW, gAppleFrameH,
		panel->w, panel->h, 0, 0, gReadingGap))
		picture = layout.picture;
	else if(panel && !chapter && (HudLayout_Source(source) ?
		HudLayout_GameLayout(&layout, gReadingSafe, source, gReadingGap) :
		Reading_AuthoredLayout(&layout, gReadingSafe, gAppleFrameW, gAppleFrameH, panel->w, panel->h, gReadingGap)))
		picture = layout.picture;
	const Bmp_t* backdrop = NULL;
	if(!gMoviePlaying && !gAppleStartupIntroFrame)
	{
		if((!chapter || PortraitPanel_IsStandaloneConfirmation(chapter)) && !HudLayout_Source(source))
		{
			gStoryPicture = Reading_StoryPicture(gReadingSafe, gAppleFrameW, gAppleFrameH, gReadingGap);
			gStorySafe = gReadingSafe;
			if(gStoryPicture.width)
				picture = gStoryPicture;
		}
		if(!panel)
		{
			int pause = ActionMenu_NativeGameplay();
			if(pause)
				backdrop = Reading_NativeBackdrop(gReadingOutput, picture);
			art = Reading_NativeSceneArtwork();
			if(!pause)
				backdrop = art ? Reading_SceneBackdrop(art, gReadingOutput, picture) : Reading_NativeBackdrop(gReadingOutput, picture);
		}
		else if(scene || (PortraitPanel_IsOrientation(chapter) && !PortraitPanel_IsLandscapeFullBleed(chapter)))
			backdrop = Reading_SceneBackdrop(scene ? art : SettingsPanel_LandscapeBackdropArt(), gReadingOutput, picture);
	}
	if(backdrop && CopyReadingBitmap(&gReadingBackdrop, &gReadingBackdropCapacity, backdrop))
	{
		gReadingBackdropWidth = backdrop->w;
		gReadingBackdropHeight = backdrop->h;
	}
	if(!panel)
	{
		if(art && backdrop && art->w == gAppleFrameW && art->h == gAppleFrameH)
		{
			art = Reading_FeatherLandscapeEdges(art, backdrop, gReadingOutput, picture);
			gReadingFallback = CopyReadingBitmap(&gReadingArt, &gReadingArtCapacity, art);
		}
		return;
	}
	if(scene)
		art = Reading_FeatherLandscapeEdges(art, backdrop, gReadingOutput, picture);
	if(!art || art->w != gAppleFrameW || art->h != gAppleFrameH ||
		!CopyReadingBitmap(&gReadingArt, &gReadingArtCapacity, art))
		return;
	if(serial != gReadingSerial || !gReadingPanel)
	{
		if(!CopyReadingBitmap(&gReadingPanel, &gReadingPanelCapacity, panel))
			return;
		if(source.width || PortraitPanel_IsConfirmation(chapter) || route)
		{
			/* Metal's blend pipeline expects premultiplied colors. */
			for(size_t i = 0, count = (size_t)panel->w * panel->h; i < count; ++i)
			{
				unsigned alpha = gReadingPanel[i] >> 24, pixel = alpha << 24;
				for(int shift = 0; shift < 24; shift += 8)
					pixel |= (((gReadingPanel[i] >> shift & 255u) * alpha + 127) / 255) << shift;
				gReadingPanel[i] = pixel;
			}
		}
		gReadingSerial = serial;
	}
	gReadingWidth = panel->w;
	gReadingHeight = panel->h;
	gReadingChapter = chapter;
	gDialogueSource = source;
}

int AppleHost_NativeBacklogActive(void)
{
	return atomic_load(&gNativeBacklogActive);
}

int AppleHost_GameplayMenuActive(void)
{
	return atomic_load(&gGameplayMenuActive);
}

int AppleHost_ReadingWindowHidden(void)
{
	return atomic_load(&gReadingWindowHidden);
}

// ---- the window ----------------------------------------------------------------------------------

// the window image takes the size the engine presents at: the mode in full screen, else the client size
static void ApplySize(void)
{
	int w = gAppleFullscreen && gModeW > 0 ? gModeW : gClientW;
	int h = gAppleFullscreen && gModeH > 0 ? gModeH : gClientH;
	pthread_mutex_lock(&gAppleFrameLock);
	if(!gAppleFrame || w != gAppleFrameW || h != gAppleFrameH)
	{
		free(gAppleFrame);
		gAppleFrame = (uint32_t*)calloc((size_t)w * h, 4);
		gAppleFrameW = gAppleFrame ? w : 0;
		gAppleFrameH = gAppleFrame ? h : 0;
		gReadingWidth = gReadingHeight = 0;
		gReadingFallback = gReadingBackdropWidth = gReadingBackdropHeight = 0;
		gStoryPicture = (MobileViewport_t){0};
		gAppleFrameSerial++;
	}
	pthread_mutex_unlock(&gAppleFrameLock);
}

int OS_WindowCreate(const OsWindowDesc_t* d)
{
	if(gAlive)
		return 0;
	gClientW = d->width;
	gClientH = d->height;
	gAlive = 1;
	gShown = 0;
	gAppleFullscreen = 0;
	memset(gKeys, 0, sizeof gKeys);
	ApplySize();
	if(gH.created)
		gH.created();
	return 1;
}

void OS_WindowDestroy(void)
{
	if(!gAlive)
		return;
	gAlive = 0;
	gShown = 0;
	if(gH.destroyed)
		gH.destroyed();
}

int OS_WindowAlive(void)
{
	return gAlive;
}

// a show queues the activation and a paint, as the desktop sends them
void OS_WindowShow(int show)
{
	if(!gAlive)
		return;
	gShown = show != 0;
	if(show)
	{
		if(gH.activate)
			gH.activate(gActive);
		AppleWindow_PushEvent(APPLE_EV_PAINT, 0, 0, 0, 0);
	}
}

void OS_WindowSetTitle(const char* t)
{
	BGI_UNUSED(t); // the application shows its own name
}

void OS_WindowMove(int x, int y)
{
	BGI_UNUSED(x);
	BGI_UNUSED(y);
}

void OS_WindowGetRect(int* x, int* y, int* w, int* h)
{
	*x = 0;
	*y = 0;
	*w = gAppleFullscreen ? gModeW : gClientW;
	*h = gAppleFullscreen ? gModeH : gClientH;
}

int OS_WindowMinimized(void)
{
	return 0;
}

int OS_WindowActive(void)
{
	return gActive;
}

void OS_WindowMinimize(void)
{
}

void OS_WindowClose(void)
{
	gCloseRequested = 1;
}

// SIGTERM / SIGINT of the POSIX process code: the same as the close box
void OsPosix_RequestClose(void)
{
	gCloseRequested = 1;
}

/* The "desktop": a 1920 x 1080 screen, larger than the game's 1280 x 960 in
 * both directions, so the boot program sizes its window to the full
 * picture (it shrinks it to the desktop otherwise); the application
 * scales that picture to the real screen. */
void OS_ScreenSize(int* w, int* h)
{
	*w = 1920;
	*h = 1080;
}

void OS_FrameMetrics(int* fw, int* fh)
{
	*fw = *fh = 0;
}

int OS_FrameTop(void)
{
	return 0;
}

void OS_ImeStatus(int open)
{
	BGI_UNUSED(open);
}

// no mode is switched: the size is kept for the window image of full screen
int OS_DisplaySetMode(int fullscreen, int w, int h, int bpp)
{
	BGI_UNUSED(fullscreen);
	BGI_UNUSED(bpp);
	if(w <= 0 || h <= 0)
		return 0;
	gModeW = w;
	gModeH = h;
	return 1;
}

void OS_DisplayRestore(void)
{
}

void OS_WindowSetFullscreen(int modeW, int modeH)
{
	gModeW = modeW;
	gModeH = modeH;
	gAppleFullscreen = 1;
	ApplySize();
}

void OS_WindowSetWindowed(int x, int y, int clientW, int clientH)
{
	BGI_UNUSED(x);
	BGI_UNUSED(y);
	gAppleFullscreen = 0;
	gClientW = clientW;
	gClientH = clientH;
	ApplySize();
}

// ---- presenting ----------------------------------------------------------------------------------

// one source pixel as 0x00RRGGBB (16-bit surfaces are RGB555, each 5-bit channel widened to 8)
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

/* The source rectangle (srcX, srcY, srcW x srcH of the surface) to the
 * destination rectangle of the window image, clipped to `clip` ({l, t, r,
 * b}, right / bottom exclusive; NULL for none) and to the image: a row copy
 * when the sizes match (the usual case: the back buffer is the client
 * size), nearest neighbour otherwise (the GPU filters the final scaling).
 * Source pixels outside the surface read as black. */
static void BlitSurface(int dstX, int dstY, int dstW, int dstH, const OsSurface_t* s, int srcX, int srcY, int srcW,
	int srcH, const int* clip)
{
	int cl = 0, ct = 0, cr, cb, x, y;
	if(!gAlive || dstW <= 0 || dstH <= 0 || srcW <= 0 || srcH <= 0 || !s->pixels)
		return;
	pthread_mutex_lock(&gAppleFrameLock);
	if(!gAppleFrame)
	{
		pthread_mutex_unlock(&gAppleFrameLock);
		return;
	}
	cr = gAppleFrameW;
	cb = gAppleFrameH;
	if(clip)
	{
		cl = BGI_MAX(cl, clip[0]);
		ct = BGI_MAX(ct, clip[1]);
		cr = BGI_MIN(cr, clip[2]);
		cb = BGI_MIN(cb, clip[3]);
	}
	cl = BGI_MAX(cl, dstX);
	ct = BGI_MAX(ct, dstY);
	cr = BGI_MIN(cr, dstX + dstW);
	cb = BGI_MIN(cb, dstY + dstH);
	if(cr > cl && cb > ct)
	{
		if(srcW == dstW && srcH == dstH)
		{
			for(y = ct; y < cb; y++)
			{
				int sy = srcY + (y - dstY);
				int sx0 = srcX + (cl - dstX);
				uint32_t* o = gAppleFrame + (size_t)y * gAppleFrameW + cl;
				if(sy < 0 || sy >= s->height)
				{
					memset(o, 0, (size_t)(cr - cl) * 4);
					continue;
				}
				if(s->bpp == 32 && sx0 >= 0 && sx0 + (cr - cl) <= s->width)
				{ // the common case: straight 32-bit rows
					const uint32_t* row = (const uint32_t*)((const uint8_t*)s->pixels + (ptrdiff_t)sy * s->pitch) + sx0;
					memcpy(o, row, (size_t)(cr - cl) * 4);
					continue;
				}
				for(x = 0; x < cr - cl; x++)
				{
					int sx = sx0 + x;
					o[x] = sx >= 0 && sx < s->width ? SurfacePixel(s, sx, sy) : 0;
				}
			}
		}
		else
		{
			for(y = ct; y < cb; y++)
			{
				int sy = srcY + (int)((int64_t)(y - dstY) * srcH / dstH);
				uint32_t* o = gAppleFrame + (size_t)y * gAppleFrameW;
				for(x = cl; x < cr; x++)
				{
					int sx = srcX + (int)((int64_t)(x - dstX) * srcW / dstW);
					o[x] = sx >= 0 && sx < s->width && sy >= 0 && sy < s->height ? SurfacePixel(s, sx, sy) : 0;
				}
			}
		}
		gAppleFrameSerial++;
		gAppleStartupIntroFrame = StartupIntro_Active();
		PublishReadingLocked();
	}
	uint32_t scope = gReadingWidth > 0 ? gReadingChapter : 0;
	pthread_mutex_unlock(&gAppleFrameLock);
	MobilePad_SetScope(scope);
}

OsDc_t* OS_WindowGetDc(void)
{
	return gAlive ? &gDc : NULL;
}

void OS_WindowReleaseDc(OsDc_t* dc)
{
	BGI_UNUSED(dc);
}

void OS_BlitToWindow(OsDc_t* dc, int dstX, int dstY, int w, int h, const OsSurface_t* src, int srcX, int srcY)
{
	if(dc && dc != (OsDc_t*)&gDc)
		return; // a child window's context: none exist
	BlitSurface(dstX, dstY, w, h, src, srcX, srcY, w, h, NULL);
}

void OS_StretchToWindow(OsDc_t* dc, int dstX, int dstY, int dstW, int dstH, const OsSurface_t* src, const int* clip)
{
	if(dc && dc != (OsDc_t*)&gDc)
		return;
	BlitSurface(dstX, dstY, dstW, dstH, src, 0, 0, src->width, src->height, clip);
}

void OS_WindowFillBlack(void)
{
	pthread_mutex_lock(&gAppleFrameLock);
	if(gAppleFrame)
	{
		memset(gAppleFrame, 0, (size_t)gAppleFrameW * gAppleFrameH * 4);
		gAppleStartupIntroFrame = StartupIntro_Active();
		gReadingWidth = gReadingHeight = 0;
		gReadingFallback = gReadingBackdropWidth = gReadingBackdropHeight = 0;
		gStoryPicture = (MobileViewport_t){0};
		gAppleFrameSerial++;
	}
	pthread_mutex_unlock(&gAppleFrameLock);
}

// ---- cursor and keys ------------------------------------------------------------------------------

void OS_CursorSetShape(int shape)
{
	BGI_UNUSED(shape); // the application draws its own cursor
}

void OS_CursorShow(int show)
{
	gCursorCount += show ? 1 : -1;
}

void OS_CursorGetPos(int* x, int* y)
{
	*x = gMouseX;
	*y = gMouseY;
}

void OS_CursorSetPos(int x, int y)
{
	gMouseX = x; // the engine moves the "cursor" onto a button for the keyboard; nothing to show
	gMouseY = y;
}

void OS_ScreenToClient(int* x, int* y)
{
	BGI_UNUSED(x);
	BGI_UNUSED(y); // the client area is the screen
}

void OS_ClientToScreen(int* x, int* y)
{
	BGI_UNUSED(x);
	BGI_UNUSED(y);
}

int OS_MouseButtonsSwapped(void)
{
	return 0;
}

int OS_KeyState(int vk)
{
	return gKeys[vk & 0xff] ? 1 : 0;
}

void OS_KeyboardState(uint8_t out[256])
{
	int i;
	for(i = 0; i < 256; i++)
		out[i] = gKeys[i] ? 0x80 : 0;
}

/* a key or a button changed: VK_SHIFT / VK_CONTROL / VK_MENU follow their
 * left and right variants as on Windows */
static void SetKey(int vk, int down)
{
	gKeys[vk & 0xff] = (uint8_t)(down != 0);
	if(vk == 0xa0 || vk == 0xa1)
		gKeys[0x10] = gKeys[0xa0] | gKeys[0xa1];
	if(vk == 0xa2 || vk == 0xa3)
		gKeys[0x11] = gKeys[0xa2] | gKeys[0xa3];
	if(vk == 0xa4 || vk == 0xa5)
		gKeys[0x12] = gKeys[0xa4] | gKeys[0xa5];
}

// ---- child windows, text entry: none --------------------------------------------------------------

OsChild_t* OS_ChildCreate(int index, const char* title, int x, int y, int outerW, int outerH)
{
	BGI_UNUSED(index);
	BGI_UNUSED(title);
	BGI_UNUSED(x);
	BGI_UNUSED(y);
	BGI_UNUSED(outerW);
	BGI_UNUSED(outerH);
	return NULL;
}

void OS_ChildClose(OsChild_t* c)
{
	BGI_UNUSED(c);
}

void OS_ChildShow(OsChild_t* c, int show)
{
	BGI_UNUSED(c);
	BGI_UNUSED(show);
}

void OS_ChildSetTitle(OsChild_t* c, const char* title)
{
	BGI_UNUSED(c);
	BGI_UNUSED(title);
}

void OS_ChildMove(OsChild_t* c, int x, int y, int outerW, int outerH)
{
	BGI_UNUSED(c);
	BGI_UNUSED(x);
	BGI_UNUSED(y);
	BGI_UNUSED(outerW);
	BGI_UNUSED(outerH);
}

void OS_ChildGetPos(OsChild_t* c, int* x, int* y)
{
	BGI_UNUSED(c);
	*x = *y = 0;
}

OsDc_t* OS_ChildGetDc(OsChild_t* c)
{
	BGI_UNUSED(c);
	return NULL;
}

void OS_ChildReleaseDc(OsChild_t* c, OsDc_t* dc)
{
	BGI_UNUSED(c);
	BGI_UNUSED(dc);
}

void OS_EditShow(int show)
{
	BGI_UNUSED(show);
}

void OS_EditMove(int x, int y, int w, int h)
{
	BGI_UNUSED(x);
	BGI_UNUSED(y);
	BGI_UNUSED(w);
	BGI_UNUSED(h);
}

void OS_EditSetFont(const char* face, int size)
{
	BGI_UNUSED(face);
	BGI_UNUSED(size);
}

void OS_EditLimitText(int maxChars)
{
	BGI_UNUSED(maxChars);
}

void OS_EditSetText(const char* t)
{
	BGI_UNUSED(t);
}

void OS_EditSelectAll(void)
{
}

void OS_EditFocus(int toEdit)
{
	BGI_UNUSED(toEdit);
}

int OS_EditGetText(char* buf, size_t n)
{
	if(n)
		buf[0] = 0;
	return 0;
}

void OS_EditSetColour(uint32_t rgb)
{
	BGI_UNUSED(rgb);
}

void OS_EditRefresh(void)
{
}

void OS_EditDestroy(void)
{
}

void OS_EditRejectAscii(int reject)
{
	BGI_UNUSED(reject);
}

int OS_EditImeOpen(void)
{
	return 0;
}

// ---- dialogs ----------------------------------------------------------------------------------------

/* The default answer when no application handler exists: the default
 * button of the box (the second one with MB_DEFBUTTON2). */
static int DefaultButton(uint32_t flags)
{
	int second = (flags & OS_MB_DEFBUTTON2) != 0;
	switch(flags & 0xf)
	{
		case OS_MB_OKCANCEL: return second ? OS_IDCANCEL : OS_IDOK;
		case OS_MB_YESNO: return second ? OS_IDNO : OS_IDYES;
		case OS_MB_RETRYCANCEL: return second ? OS_IDCANCEL : OS_IDRETRY;
		default: return OS_IDOK;
	}
}

int OS_MessageBox(const char* text, const char* caption, uint32_t flags)
{
	char t[0x1000], c[0x400];
	int r;
	AppleText_ToUtf8(text, t, sizeof t);
	AppleText_ToUtf8(caption, c, sizeof c);
	fprintf(stderr, "bgi: message box \"%s\": %s\n", c, t);
	r = AppleHost_AskMessageBox(t, c, flags);
	return r < 0 ? DefaultButton(flags) : r;
}

int OS_DialogInput1(const char* title, const char* initial, int maxLen, char* out)
{
	BGI_UNUSED(title);
	BGI_UNUSED(initial);
	BGI_UNUSED(maxLen);
	BGI_UNUSED(out);
	return 0;
}

int OS_DialogInput2(const char* title, const char* label1, const char* initial1, int maxLen1, char* out1,
	const char* label2, const char* initial2, int maxLen2, char* out2)
{
	BGI_UNUSED(title);
	BGI_UNUSED(label1);
	BGI_UNUSED(initial1);
	BGI_UNUSED(maxLen1);
	BGI_UNUSED(out1);
	BGI_UNUSED(label2);
	BGI_UNUSED(initial2);
	BGI_UNUSED(maxLen2);
	BGI_UNUSED(out2);
	return 0;
}

int OS_DialogProfile(char* surname, char* givenName, char* nickname, char* pronoun, int32_t* month, int32_t* day)
{
	BGI_UNUSED(surname);
	BGI_UNUSED(givenName);
	BGI_UNUSED(nickname);
	BGI_UNUSED(pronoun);
	BGI_UNUSED(month);
	BGI_UNUSED(day);
	return 0;
}

int OS_FileDialog(int save, char* path, size_t n, const char* filter, const char* defExt, const char* initialDir, const char* title)
{
	BGI_UNUSED(save);
	BGI_UNUSED(path);
	BGI_UNUSED(n);
	BGI_UNUSED(filter);
	BGI_UNUSED(defExt);
	BGI_UNUSED(initialDir);
	BGI_UNUSED(title);
	return 0;
}

int OS_BrowseFolder(char* path, size_t n, const char* title, const char* initial)
{
	BGI_UNUSED(path);
	BGI_UNUSED(n);
	BGI_UNUSED(title);
	BGI_UNUSED(initial);
	return 0;
}

// the launcher is the application's own screen: the engine never shows one here
int OS_LauncherDialog(OsLauncher_t* l)
{
	BGI_UNUSED(l);
	return -1;
}

int OS_ClipboardSetText(const char* text)
{
	BGI_UNUSED(text);
	return 0;
}

// no second window: the debugger, when asked for, draws over the game
int OS_DebugWindowOpen(int w, int h, const char* title)
{
	BGI_UNUSED(w);
	BGI_UNUSED(h);
	BGI_UNUSED(title);
	return 0;
}

void OS_DebugWindowClose(void)
{
}

int OS_DebugWindowAlive(void)
{
	return 0;
}

void OS_DebugWindowPresent(const OsSurface_t* s)
{
	BGI_UNUSED(s);
}

// ---- the message pump ---------------------------------------------------------------------------------

void OS_SetEventHandlers(const OsEventHandlers_t* h)
{
	gH = *h;
}

void OS_PostQuit(void)
{
	gQuitPosted = 1;
}

void OS_DragAccept(int accept)
{
	BGI_UNUSED(accept);
}

/* one queued event to the engine's callback, with the key and pointer
 * state kept up to date; a press of the same button within 400 ms and 4
 * pixels of the previous one raises `double_click` first, as Windows sends
 * WM_?BUTTONDBLCLK before the press; a focus loss releases every key */
static void Deliver(const AppleEvent_t* e)
{
	if((!gAcceptInput && IsInput(e->type)) || (!gAcceptPad && IsPadState(e->type)))
		return;
	switch(e->type)
	{
		case APPLE_EV_KEY:
			if(HudLayout_Active())
			{
				if(!e->b)
					SetKey(e->a, 0);
				else if(e->a == 0x1b)
					HudLayout_Back();
				break;
			}
			SetKey(e->a, e->b);
			if(e->b && gH.key_down)
				gH.key_down(e->a, 0);
			else if(!e->b && gH.key_up)
				gH.key_up(e->a);
			break;
		case APPLE_EV_MOVE:
			if(HudLayout_Active())
				break;
			gMouseX = e->a;
			gMouseY = e->b;
			if(!gReadingChapter && HudLayout_Source(gDialogueSource))
				Reading_LandscapeDockPoint(&gMouseX, &gMouseY);
			if(gH.mouse_move)
				gH.mouse_move(gMouseX, gMouseY);
			break;
		case APPLE_EV_BUTTON:
			if(HudLayout_Active())
			{
				if(!e->b && e->a >= 0 && e->a < 5)
					SetKey(kButtonVk[e->a], 0);
				break;
			}
			gMouseX = e->c;
			gMouseY = e->d;
			if(!gReadingChapter && HudLayout_Source(gDialogueSource))
				Reading_LandscapeDockPoint(&gMouseX, &gMouseY);
			if(e->a >= 0 && e->a < 5)
				SetKey(kButtonVk[e->a], e->b);
			if(e->b)
			{
				uint32_t now = OS_TicksMs();
				if(e->a <= 1 && gLastClickBtn == e->a && now - gLastClickTime < 400 && BGI_ABS(e->c - gLastClickX) < 4 &&
					BGI_ABS(e->d - gLastClickY) < 4)
				{
					if(gH.double_click)
						gH.double_click(e->a);
					gLastClickBtn = -1;
				}
				else
				{
					gLastClickBtn = e->a;
					gLastClickTime = now;
					gLastClickX = e->c;
					gLastClickY = e->d;
				}
			}
			if(gH.mouse_button)
				gH.mouse_button(e->a, e->b, gMouseX, gMouseY);
			break;
		case APPLE_EV_STARTUP_INTRO_TAP:
			if(StartupIntro_Active())
				StartupIntro_Tap(0, e->a, e->b, 36);
			else
				Window_AdvanceMobileMovie();
			break;
		case APPLE_EV_READING_GESTURE:
			if(e->a == READING_HOLD_END)
				Input_HoldTouchSkip(0);
			else if(e->a == READING_GALLERY_ADVANCE)
			{
				if(gActive && !gMoviePlaying && !gReadingChapter && ExtrasPanel_CgViewerActive() && gH.mouse_button)
				{
					int x = gAppleFrameW / 2, y = gAppleFrameH / 2;
					gH.mouse_button(0, 1, x, y);
					gH.mouse_button(0, 0, x, y);
				}
			}
			else if(gActive && !gMoviePlaying && !gReadingChapter && Reading_GestureAllowed(e->b, e->c))
			{
				if(e->a == READING_HOLD_START)
					Reading_BeginHold();
				else if(e->a == READING_BACKLOG && gH.mouse_wheel)
					gH.mouse_wheel(120);
				else if(e->a == READING_NEXT && gH.mouse_button)
				{
					gH.mouse_button(0, 1, e->b, e->c);
					gH.mouse_button(0, 0, e->b, e->c);
				}
			}
			break;
		case APPLE_EV_WHEEL:
			if(!HudLayout_Active() && gH.mouse_wheel)
				gH.mouse_wheel(e->a);
			break;
		case APPLE_EV_CHAPTER:
			if((atomic_load(&gPortraitReading) || PortraitPanel_IsConfirmation((uint32_t)e->a) ||
				PortraitPanel_IsRouteChoice((uint32_t)e->a) ||
				PortraitPanel_IsOrientation((uint32_t)e->a) || PortraitPanel_IsLandscapeFullBleed((uint32_t)e->a)) &&
				!gMoviePlaying && gReadingWidth > 0 &&
				(uint32_t)e->a == gReadingChapter)
				PortraitPanel_Tap((uint32_t)e->a, e->b, e->c);
			break;
		case APPLE_EV_CONFIG_SCROLL:
			if(PortraitPanel_IsSaveGrid((uint32_t)e->a) && !gMoviePlaying && (uint32_t)e->a == gReadingChapter)
				SavePanel_Wheel((uint32_t)e->a, e->b / 64);
			else if(PortraitPanel_IsExtras((uint32_t)e->a) && !gMoviePlaying && (uint32_t)e->a == gReadingChapter)
				ExtrasPanel_Wheel((uint32_t)e->a, e->b / 64);
			else if(atomic_load(&gPortraitReading) && !gMoviePlaying && gReadingWidth > 0 &&
				(uint32_t)e->a == gReadingChapter)
				SettingsPanel_Scroll((uint32_t)e->a, e->b);
			break;
		case APPLE_EV_CONFIG_POINTER:
			if((uint32_t)e->a == BACKLOG_NATIVE_POINTER_SERIAL && !gMoviePlaying)
				BacklogPanel_Pointer((uint32_t)e->a, e->b, e->c, e->d);
			else if(!e->a && !gMoviePlaying && ActionMenu_NativeGameplay())
			{
				if(e->b == CONFIG_POINTER_CLICK)
				{
					ActionMenu_GameplayPointerDetails(CONFIG_POINTER_UP, e->c, e->d);
					if(!ActionMenu_GameplayActivate(e->c, e->d) && gH.mouse_button)
					{
						gH.mouse_button(0, 1, e->c, e->d);
						gH.mouse_button(0, 0, e->c, e->d);
					}
				}
				else
					ActionMenu_GameplayPointerDetails(e->b, e->c, e->d);
			}
			else if((atomic_load(&gPortraitReading) || PortraitPanel_IsHudEditor((uint32_t)e->a) ||
				PortraitPanel_IsConfirmation((uint32_t)e->a) || PortraitPanel_IsRouteChoice((uint32_t)e->a) ||
				PortraitPanel_IsLandscapeFullBleed((uint32_t)e->a)) &&
				!gMoviePlaying && gReadingWidth > 0 &&
				(uint32_t)e->a == gReadingChapter)
				PortraitPanel_Pointer((uint32_t)e->a, e->b, e->c, e->d);
			break;
		case APPLE_EV_HUD_PINCH:
			if(!gMoviePlaying && (uint32_t)e->a == gReadingChapter)
				HudLayout_Pinch((uint32_t)e->a, e->b & 7, e->c, e->d, e->b >> 3);
			break;
		case APPLE_EV_PAD_BUTTON:
			MobilePad_Button(e->a, e->b, e->c);
			break;
		case APPLE_EV_PAD_AXIS:
			MobilePad_Axis(e->a, e->b, e->c);
			break;
		case APPLE_EV_PAD_TOUCH:
			MobilePad_Touch();
			break;
		case APPLE_EV_PAD_CONNECT:
			MobilePad_Connect(e->a, e->padName);
			break;
		case APPLE_EV_PAD_DISCONNECT:
			MobilePad_Disconnect(e->a);
			break;
		case APPLE_EV_PAD_AVAILABLE:
			if(!e->a)
				MobilePad_Suspend();
			break;
		case APPLE_EV_ACTIVATE:
			gActive = e->a;
			if(!e->a)
			{
				memset(gKeys, 0, sizeof gKeys);
				gLastClickBtn = -1;
				Input_ClearStates();
				MobilePad_Suspend();
				ActionMenu_GameplayPointerDetails(CONFIG_POINTER_CANCEL, -1, -1);
				PortraitPanel_Pointer(gReadingChapter, CONFIG_POINTER_CANCEL, 0, 0);
				BacklogPanel_Pointer(BACKLOG_NATIVE_POINTER_SERIAL, CONFIG_POINTER_CANCEL, 0, 0);
				HudLayout_Pinch(gReadingChapter, CONFIG_POINTER_CANCEL, 0, 0, 0);
			}
			if(gH.activate)
				gH.activate(e->a);
			if(e->a && gH.paint)
				gH.paint(); // coming back to the front: the picture is redrawn
			break;
		case APPLE_EV_CLOSE:
			if(gH.close_request)
				gH.close_request();
			break;
		case APPLE_EV_SAVE_TRANSFER_QUIT:
			OS_PostQuit();
			break;
		case APPLE_EV_PAINT:
			if(gH.paint)
				gH.paint();
			break;
		case APPLE_EV_AUDIO_RESUME:
			if(gAcceptInput)
				AppleAudio_Resume();
			break;
		default: break;
	}
}

int OS_PumpMessages(void)
{
	AppleEvent_t e;
	if(gQuitPosted)
	{
		gQuitPosted = 0;
		if(gH.quit)
			gH.quit();
		return 1;
	}
	if(gCloseRequested)
	{
		gCloseRequested = 0;
		if(gH.close_request)
			gH.close_request();
		return 1;
	}
	if(MpegMovie_TakeCompletion())
	{
		if(gH.movie_event)
			gH.movie_event(1);
		return 1;
	}
	if(!PopEvent(&e))
		return 0;
	Deliver(&e);
	return 1;
}
