/*
 * This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * events.c - the event pump of the SDL back end: SDL events turned into the
 *            engine's OsEventHandlers_t callbacks, and the clipboard
 *            (inc/bgi/os.h)
 *
 * OS_PumpMessages takes one event per call, as the POSIX back end takes one
 * X event, and routes it: keys become key_down / syskey / key_up (Alt+key,
 * F10 and Alt itself are the "system" keys Windows delivers separately),
 * the mouse becomes mouse_move / mouse_button / double_click / mouse_wheel
 * with the position mapped into picture pixels, and the window events become
 * activate, sized, paint, close_request and display_change.  The key and
 * button state OS_KeyState reports is kept here through Sdl_NoteKey (sys.c).
 *
 * SDL's scancodes are used rather than its key symbols, so that a press is
 * the same virtual key whatever the layout's punctuation does (Shift+1 is
 * still VK '1', as on Windows); the punctuation keys get the VK_OEM_* codes
 * of a US layout, and the Japanese keys the codes of a JIS keyboard.
 */
#include "bgi/display.h"
#include "sdl_internal.h"
#include "bgi/keyboard.h"
#include "bgi/mobile_pad.h"
#if defined(__ANDROID__)
#include <jni.h>
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <unistd.h>
#include "bgi/gfx.h"
#include "bgi/gfx/portrait_panel.h"
#include "bgi/gfx/backlog_panel.h"
#include "bgi/gfx/hud_layout.h"
#include "bgi/input.h"
#include "bgi/gfx/reading.h"
#include "bgi/mobile_viewport.h"
#include "bgi/movie_mpeg.h"
#include "bgi/save_transfer.h"
#include "bgi/sys.h"
#endif

#include <string.h>

OsEventHandlers_t gSdlHandlers; // the engine's callbacks; every pointer is checked before the call

static int gDragAccept; // OS_DragAccept: whether `drop_file` is raised

#if defined(__ANDROID__)
static atomic_int gSaveTransferQuit;

void Sdl_RequestSaveTransferQuit(void)
{
	atomic_store(&gSaveTransferQuit, 1);
}
#endif

void OS_SetEventHandlers(const OsEventHandlers_t* h)
{
	gSdlHandlers = *h;
}

void OS_PostQuit(void)
{
	gSdlQuitPosted = 1; // the next pump raises `quit`
}

// drag and drop of files onto the window (SDL_DROPFILE)
void OS_DragAccept(int accept)
{
	gDragAccept = accept;
}

// SetClipboardData(CF_TEXT): the text as UTF-8, which is what SDL hands other programs
int OS_ClipboardSetText(const char* sjis)
{
	char utf8[0x2000];
	OsPosix_SjisToUtf8(sjis ? sjis : "", utf8, sizeof utf8);
	return SDL_SetClipboardText(utf8) == 0;
}

// ---- touch (Android) ----------------------------------------------------------------------------

#if defined(__ANDROID__)

/* Touch input.  One finger is the pointer: a tap is the left button, a long
 * press or a two-finger tap the right one, and a mostly vertical swipe the
 * wheel.  SDL's touch-to-mouse synthesis is off: it presses the left button
 * as soon as a finger goes down, before a tap can be told from a long press
 * or a two-finger tap.
 *
 * The engine polls the pointer once per frame, so a click is sent in two
 * parts: the press TOUCH_PRESS_MS after the finger went down, the release
 * TOUCH_HOLD_MS after the press.  OS_PumpMessages sends what is due and the
 * polled state follows the same calls.
 *
 * Back opens the menu, which is the right-button action in src/sys/window.c. */

#define TOUCH_TAP_MS     500  // a press held this long without movement is a long press
#define TOUCH_MOVE_DP     6   // movement beyond this is no longer a tap
#define TOUCH_SWIPE_DP   40   // vertical movement per wheel notch, as on iOS
#define CONFIG_SCROLL_UNITS_PER_NOTCH (120 * 64)
#define TOUCH_SWIPE_AXIS 3    // |dy| * 2 > |dx| * TOUCH_SWIPE_AXIS makes a swipe vertical
#define TOUCH_PRESS_MS   40   // the pointer rests this long (about two frames) before a press
#define TOUCH_HOLD_MS    80   // and the button stays down at least this long

static int gTouchFingers;                 // fingers down
static int gTouchPrimary;                 // the first finger's id (-1 when none)
static uint32_t gTouchStart;              // when it went down
static int gTouchStartX, gTouchStartY;    // where it went down, picture pixels
static int gTouchLastX, gTouchLastY;      // and where it is now
static int gTouchLeftDown;                // the left button is down (a drag)
static int gTouchMoved;                   // the finger left the tap area
static int gTouchTwo;                     // a second finger joined
static int gTouchUsed;                    // a gesture was sent (no tap on the release)
static int gTouchLongFired;               // the long press opened the right button
static float gTouchScaleX, gTouchScaleY;   // normalized surface motion to Android dp
static float gTouchTravelX, gTouchTravelY;
static float gTouchScroll;                // vertical movement banked for the wheel
static int gTouchWheel;                   // a recognized vertical gesture stays a swipe
static int gTouchUi;                      // this gesture is the corner button, not the game
static int gTouchCgViewer;
static int gTouchMovie;
static int gTouchIntro;                   // consumes the whole gesture across title handoff
static int gSdlPointerX = -1, gSdlPointerY = -1; // the last pointer position, picture pixels

/* The in-game button row (Skip, Auto, Save, Load, Log, ...) is hover-driven,
 * not a menu: iconmngr._bp keeps its 1026 x 64 window at (217, 950) - a 10 px
 * sliver at the bottom edge - and slides it up to (217, 896) while the
 * pointer is inside that strip (sub_0864).  A mouse holds it up by resting
 * there; a finger cannot, because it has to lift to let go.  A small button
 * in the picture's top-right corner (drawn by the renderer, on top of the
 * picture, not into the engine's texture) pins the polled pointer to a point
 * of the strip, so the engine's own hover keeps the row up; tapping the
 * button again lets the pointer go and the row slides back down.  While a
 * finger is down the pointer is the finger again, so the row's buttons are
 * clicked where they are. */
static int gGameplayMenuHover;
static int gPreviewOpening;
static SDL_atomic_t gReadingScroll;
static SDL_SpinLock gChapterTapLock;
static uint32_t gChapterTapSerial;
static int gChapterTapX, gChapterTapY;
static uint32_t gConfigScrollSerial;
static int gConfigScroll;
typedef struct ConfigPointerEvent
{
	uint32_t serial;
	int phase, x, y, span;
} ConfigPointerEvent_t;
static ConfigPointerEvent_t gConfigPoints[16];
static unsigned gConfigPointCount;
static int gReadingClick, gRawSwipe;
static int gReadingGesture, gReadingGestureX, gReadingGestureY;
static uint32_t gReadingPosition;
typedef struct BackdropTap
{
	int downX, downY, x, y, width, height;
} BackdropTap_t;
static BackdropTap_t gBackdropTap;
static int gReadingPressPhase = -1;
static int gReadingPressX, gReadingPressY;
static SDL_atomic_t gDialogueChord;
static SDL_atomic_t gDialogueChordTap;

JNIEXPORT void JNICALL Java_org_subahibi_mobile_PlayerActivity_nativeChapterTap(
	JNIEnv* env, jclass type, jint serial, jint x, jint y)
{
	(void)env;
	(void)type;
	SDL_AtomicLock(&gChapterTapLock);
	gChapterTapSerial = (uint32_t)serial;
	gChapterTapX = x;
	gChapterTapY = y;
	SDL_AtomicUnlock(&gChapterTapLock);
}

JNIEXPORT void JNICALL Java_org_subahibi_mobile_PlayerActivity_nativeReadingTap(
	JNIEnv* env, jclass type, jint button, jint x, jint y)
{
	(void)env;
	(void)type;
	SDL_AtomicLock(&gChapterTapLock);
	gReadingPosition = ((uint32_t)x & 65535u) << 16 | ((uint32_t)y & 65535u);
	gReadingClick = button == 1 ? 2 : 1;
	SDL_AtomicUnlock(&gChapterTapLock);
}

JNIEXPORT void JNICALL Java_org_subahibi_mobile_PlayerActivity_nativeBackdropTap(
	JNIEnv* env, jclass type, jint downX, jint downY, jint x, jint y, jint width, jint height)
{
	(void)env;
	(void)type;
	SDL_AtomicLock(&gChapterTapLock);
	gBackdropTap = (BackdropTap_t){downX, downY, x, y, width, height};
	SDL_AtomicUnlock(&gChapterTapLock);
}

JNIEXPORT void JNICALL Java_org_subahibi_mobile_PlayerActivity_nativeDialogueChord(
	JNIEnv* env, jclass type, jint phase)
{
	(void)env;
	(void)type;
	if(phase == 1)
		SDL_AtomicSet(&gDialogueChordTap, 1);
	else
		SDL_AtomicSet(&gDialogueChord, phase == 0);
}

JNIEXPORT void JNICALL Java_org_subahibi_mobile_PlayerActivity_nativeReadingPress(
	JNIEnv* env, jclass type, jint phase, jint x, jint y)
{
	(void)env;
	(void)type;
	SDL_AtomicLock(&gChapterTapLock);
	if(phase != 2 || gReadingPressPhase != 1)
	{
		gReadingPressPhase = phase;
		gReadingPressX = x;
		gReadingPressY = y;
	}
	SDL_AtomicUnlock(&gChapterTapLock);
}

static void QueueReadingGesture(int action, int x, int y)
{
	SDL_AtomicLock(&gChapterTapLock);
	gReadingGesture = action;
	gReadingGestureX = x;
	gReadingGestureY = y;
	SDL_AtomicUnlock(&gChapterTapLock);
}

JNIEXPORT jboolean JNICALL Java_org_subahibi_mobile_PlayerActivity_nativeReadingHold(
	JNIEnv* env, jclass type, jint x, jint y)
{
	(void)env;
	(void)type;
	QueueReadingGesture(READING_HOLD_START, x, y);
	return JNI_TRUE;
}

JNIEXPORT jboolean JNICALL Java_org_subahibi_mobile_PlayerActivity_nativeReadingSwipe(
	JNIEnv* env, jclass type, jint direction, jint x, jint y)
{
	(void)env;
	(void)type;
	int action = Reading_SwipeAction(direction);
	if(!action)
		return JNI_FALSE;
	QueueReadingGesture(action, x, y);
	return JNI_TRUE;
}

JNIEXPORT void JNICALL Java_org_subahibi_mobile_PlayerActivity_nativeConfigScroll(
	JNIEnv* env, jclass type, jint serial, jint delta)
{
	(void)env;
	(void)type;
	SDL_AtomicLock(&gChapterTapLock);
	if(gConfigScrollSerial != (uint32_t)serial)
		gConfigScroll = 0;
	gConfigScrollSerial = (uint32_t)serial;
	gConfigScroll = BGI_MAX(-65536, BGI_MIN(65536, gConfigScroll + delta));
	SDL_AtomicUnlock(&gChapterTapLock);
}

static void QueueConfigPointer(ConfigPointerEvent_t point)
{
	SDL_AtomicLock(&gChapterTapLock);
	if(gConfigPointCount && point.phase == CONFIG_POINTER_MOVE &&
		gConfigPoints[gConfigPointCount - 1].phase == CONFIG_POINTER_MOVE &&
		gConfigPoints[gConfigPointCount - 1].serial == point.serial &&
		(gConfigPoints[gConfigPointCount - 1].span > 0) == (point.span > 0))
		gConfigPoints[gConfigPointCount - 1] = point;
	else if(gConfigPointCount < BGI_COUNTOF(gConfigPoints))
		gConfigPoints[gConfigPointCount++] = point;
	else
	{
		gConfigPoints[0] = (ConfigPointerEvent_t){point.serial, CONFIG_POINTER_CANCEL, 0, 0, 0};
		gConfigPointCount = 1;
		if(PortraitPanel_IsHudEditor(point.serial))
			gConfigPoints[gConfigPointCount++] = (ConfigPointerEvent_t){point.serial, CONFIG_POINTER_CANCEL, 0, 0, 1};
	}
	SDL_AtomicUnlock(&gChapterTapLock);
}

JNIEXPORT void JNICALL Java_org_subahibi_mobile_PlayerActivity_nativeConfigPointer(
	JNIEnv* env, jclass type, jint serial, jint phase, jint x, jint y)
{
	(void)env;
	(void)type;
	QueueConfigPointer((ConfigPointerEvent_t){(uint32_t)serial, phase, x, y, 0});
}

JNIEXPORT void JNICALL Java_org_subahibi_mobile_PlayerActivity_nativeHudPinch(
	JNIEnv* env, jclass type, jint serial, jint phase, jint x, jint y, jint span)
{
	(void)env;
	(void)type;
	if(PortraitPanel_IsHudEditor((uint32_t)serial) && span > 0)
		QueueConfigPointer((ConfigPointerEvent_t){(uint32_t)serial, phase, x, y, span});
}

JNIEXPORT void JNICALL Java_org_subahibi_mobile_PlayerActivity_nativeReadingScroll(JNIEnv* env, jclass type, jint notches)
{
	(void)env;
	(void)type;
	SDL_AtomicAdd(&gReadingScroll, notches);
}

// a button press or release that waits for its time (see Touch_QueueClick)
enum { TOUCH_DOWN, TOUCH_UP };

typedef struct TouchAction
{
	int what;     // TOUCH_DOWN / TOUCH_UP
	int button;   // 0 left, 1 right
	int x, y;     // picture pixels
	uint32_t due; // SDL_GetTicks at which it may be sent
} TouchAction_t;

static TouchAction_t gTouchQueue[8];
static int gTouchQueueN;          // actions waiting
static int gTouchPressed = -1;    // the button this gesture has queued a press for (-1 none)
static int gTouchDownButton = -1; // the button that is down now (-1 none)
static uint32_t gTouchDownTime;   // when its press went out

// the first 50 button reports are logged
static int gTouchLoggedButtons;

static void Touch_Mouse(int idx, int down, int x, int y)
{
	Sdl_NoteKey(idx == 0 ? 1 : 2, down); // VK_LBUTTON / VK_RBUTTON: the polled state follows
	if(gTouchLoggedButtons < 50)
	{
		gTouchLoggedButtons++;
		fprintf(stderr, "sdl: android: button %s %s at %d,%d, t=%u ms\n",
			idx == 0 ? "left" : "right", down ? "down" : "up", x, y, (unsigned)SDL_GetTicks());
		fflush(stderr);
	}
	if(gSdlHandlers.mouse_button)
		gSdlHandlers.mouse_button(idx, down, x, y);
}

// send one queued press or release now (the engine's event handler and the polled state together)
static void Touch_SendAction(const TouchAction_t* a)
{
	uint32_t now = SDL_GetTicks();
	int i;
	if(a->what == TOUCH_DOWN)
	{
		gTouchDownButton = a->button;
		gTouchDownTime = now;
		// the release may not come before the hold is over, however late the press went out
		for(i = 0; i < gTouchQueueN; i++)
			if(gTouchQueue[i].what == TOUCH_UP && gTouchQueue[i].button == a->button &&
				(int32_t)(gTouchQueue[i].due - (now + TOUCH_HOLD_MS)) < 0)
				gTouchQueue[i].due = now + TOUCH_HOLD_MS;
	}
	else if(gTouchDownButton == a->button)
		gTouchDownButton = -1;
	/* the event position and the polled pointer, for the log */
	fprintf(stderr,
		"sdl: android: send %s %s at %d,%d; polled pointer %d,%d, finger %d\n",
		a->button == 0 ? "left" : "right", a->what == TOUCH_DOWN ? "down" : "up",
		a->x, a->y, gSdlPointerX, gSdlPointerY, gTouchFingers);
	fflush(stderr);
	Touch_Mouse(a->button, a->what == TOUCH_DOWN, a->x, a->y);
}

// send every action whose time has come, in the order they were queued
static void Touch_Flush(void)
{
	while(gTouchQueueN > 0 && (int32_t)(SDL_GetTicks() - gTouchQueue[0].due) >= 0)
	{
		TouchAction_t a = gTouchQueue[0];
		gTouchQueueN--;
		memmove(&gTouchQueue[0], &gTouchQueue[1], (size_t)gTouchQueueN * sizeof gTouchQueue[0]);
		Touch_SendAction(&a);
	}
}

static void Touch_Enqueue(int what, int button, int x, int y, uint32_t due)
{
	TouchAction_t* a;
	if(gTouchQueueN == (int)(sizeof gTouchQueue / sizeof gTouchQueue[0]))
	{ // the pump was away for a while: send the oldest rather than lose it
		TouchAction_t first = gTouchQueue[0];
		gTouchQueueN--;
		memmove(&gTouchQueue[0], &gTouchQueue[1], (size_t)gTouchQueueN * sizeof gTouchQueue[0]);
		Touch_SendAction(&first);
	}
	a = &gTouchQueue[gTouchQueueN++];
	a->what = what;
	a->button = button;
	a->x = x;
	a->y = y;
	a->due = due;
}

/* A complete click, with the release timed from the actual press. */
static void Touch_QueueFullClick(int button, int x, int y, uint32_t downDue)
{
	Touch_Enqueue(TOUCH_DOWN, button, x, y, downDue);
	Touch_Enqueue(TOUCH_UP, button, x, y, 0);
}

/* An SDL finger gesture may have queued a press before its release. */
static void Touch_QueueClick(int button, int x, int y, uint32_t downDue)
{
	if(gTouchPressed == button)
	{
		Touch_Enqueue(TOUCH_UP, button, x, y,
			gTouchDownButton == button ? gTouchDownTime + TOUCH_HOLD_MS : 0);
		return;
	}
	gTouchPressed = button;
	Touch_QueueFullClick(button, x, y, downDue);
}

// a complete right click at (x, y): the press now, the release after the minimum hold
static void Touch_RightClick(int x, int y)
{
	Touch_QueueClick(1, x, y, SDL_GetTicks());
}

// the end of a drag: the left button goes up, not before the minimum hold
static void Touch_ReleaseDrag(void)
{
	if(!gTouchLeftDown)
		return;
	gTouchLeftDown = 0;
	Touch_Enqueue(TOUCH_UP, 0, gTouchLastX, gTouchLastY,
		gTouchDownButton == 0 ? gTouchDownTime + TOUCH_HOLD_MS : 0);
}

// a press still waiting for the frame that may send it?
static int Touch_PressWaiting(void)
{
	int i;
	for(i = 0; i < gTouchQueueN; i++)
		if(gTouchQueue[i].what == TOUCH_DOWN)
			return 1;
	return 0;
}

// log the polled pointer when it changes, not every frame
static void Touch_LogPoll(int have, int x, int y)
{
	static const char* const names[] = {"none", "finger", "finger (stored)"};
	static int lastHave = -1, lastX = -1, lastY = -1, lastSrc = -1;
	int src = !have ? 0 : gTouchFingers > 0 ? 1 : 2;
	if(src == 1 && !Touch_PressWaiting())
		return; // a drag or a held finger is not a press being placed
	if(src == lastSrc && have == lastHave && (!have || (x == lastX && y == lastY)))
		return;
	lastHave = have;
	lastX = x;
	lastY = y;
	lastSrc = src;
	fprintf(stderr,
		"sdl: android: pointer poll %d,%d (%s), finger %d, queue %d\n",
		x, y, names[src], gTouchFingers, gTouchQueueN);
	fflush(stderr);
}

// the pointer OS_CursorGetPos reports: the finger while it is down or a click
// waits, else the corner button's row point while the row is pinned; 0 when
// there is no pointer
int Sdl_TouchPointer(int* x, int* y)
{
	int have = 0, px = 0, py = 0;
	if(gGameplayMenuHover && !ActionMenu_NativeGameplay())
		gGameplayMenuHover = 0;
	if(gTouchFingers > 0 || gTouchQueueN > 0 || gGameplayMenuHover)
	{
		if(gSdlPointerX >= 0 && gSdlPointerY >= 0)
		{
			px = gSdlPointerX;
			py = gSdlPointerY;
			have = 1;
		}
	}
	else
	{
		gSdlPointerX = -1; // no finger: the pointer is gone
		gSdlPointerY = -1;

	}
	Touch_LogPoll(have, px, py);
	if(have)
	{
		*x = px;
		*y = py;
	}
	return have;
}

// the pointer position for the Back button before any touch: the picture's centre
static int TouchPointerX(void)
{
	return gSdlPointerX >= 0 ? gSdlPointerX : gSdlPicW / 2;
}

static int TouchPointerY(void)
{
	return gSdlPointerY >= 0 ? gSdlPointerY : gSdlPicH / 2;
}

// the window in points: what SDL_RenderWindowToLogical takes (not the renderer's output pixels)
static void Touch_WindowSize(int* w, int* h)
{
	if(gSdlWin)
		SDL_GetWindowSize(gSdlWin, w, h);
	else
	{
		*w = gSdlClientW;
		*h = gSdlClientH;
	}
	if(*w <= 0)
		*w = 1;
	if(*h <= 0)
		*h = 1;
}

/* A finger position in picture pixels.  SDL renormalises finger events into
 * the renderer's viewport, so with a logical size set the position is already
 * 0..1 over the picture; without one it goes through the window mapping.
 * Returns 1 for the direct path. */
static int Touch_Picture(float nx, float ny, int* x, int* y)
{
	int lw = 0, lh = 0, w, h;
	if(gSdlRen)
		SDL_RenderGetLogicalSize(gSdlRen, &lw, &lh);
	if(lw > 0 && lh > 0)
	{
		*x = (int)(nx * (float)gSdlPicW);
		*y = (int)(ny * (float)gSdlPicH);
		if(*x < 0)
			*x = 0;
		else if(*x >= gSdlPicW)
			*x = gSdlPicW - 1;
		if(*y < 0)
			*y = 0;
		else if(*y >= gSdlPicH)
			*y = gSdlPicH - 1;
		return 1;
	}
	Touch_WindowSize(&w, &h);
	Sdl_WindowToPicture(nx * (float)w, ny * (float)h, x, y);
	return 0;
}

/* the first 50 finger events, and every tap release, with the raw, window and
 * picture positions */
static int gTouchLogged;

static void Touch_Log(const SDL_TouchFingerEvent* t, const char* what)
{
	int w, h, wx, wy, x, y;
	int tap = what[0] == 'u';
	if(gTouchLogged >= 50 && !tap)
		return;
	gTouchLogged++;
	Touch_WindowSize(&w, &h);
	wx = (int)(t->x * (float)w);
	wy = (int)(t->y * (float)h);
	Touch_Picture(t->x, t->y, &x, &y); // the same mapping the event itself took
	fprintf(stderr,
		"sdl: android: finger %s id=%d raw %.4f,%.4f -> window %d,%d -> picture %d,%d "
		"(window %dx%d pt, picture %dx%d)\n",
		what, (int)t->fingerId, t->x, t->y, wx, wy, x, y, w, h, gSdlPicW, gSdlPicH);
	fflush(stderr);
}

/* One line at the touch-down with every input of the finger-to-picture
 * mapping: raw position, path, window / output / logical sizes, viewport,
 * scale, the computed picture pixel and the direct alternative. */
static void Touch_LogDown(const SDL_TouchFingerEvent* t, int px, int py, int direct)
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
		"sdl: android: touch down id=%d raw %.4f,%.4f path %s window %dx%d output %dx%d "
		"logical %dx%d viewport %d,%d %dx%d scale %.4f,%.4f picture %dx%d client %dx%d "
		"-> window %.1f,%.1f -> picture %d,%d alt %.0f,%.0f (sdl %d.%d.%d)\n",
		(int)t->fingerId, t->x, t->y, direct ? "logical" : "window",
		ww, wh, ow, oh, lw, lh,
		vp.x, vp.y, vp.w, vp.h, sx, sy, gSdlPicW, gSdlPicH, gSdlClientW, gSdlClientH,
		t->x * (float)ww, t->y * (float)wh, px, py,
		t->x * (float)gSdlPicW, t->y * (float)gSdlPicH, v.major, v.minor, v.patch);
	fflush(stderr);
}

static void Touch_Down(SDL_TouchFingerEvent* t)
{
	if(gTouchFingers == 0)
	{ // a new gesture: the finger that goes down is its pointer, the others only its second
		int width, height;
		float density = Sdl_AndroidDensity();
		gTouchPrimary = (int)t->fingerId;
		gTouchStart = SDL_GetTicks();
		{
			int direct = Touch_Picture(t->x, t->y, &gTouchStartX, &gTouchStartY);
			Touch_LogDown(t, gTouchStartX, gTouchStartY, direct);
		}
		gTouchLastX = gTouchStartX;
		gTouchLastY = gTouchStartY;
		gTouchLeftDown = gTouchMoved = gTouchTwo = gTouchUsed = gTouchLongFired = gTouchUi = 0;
		Touch_WindowSize(&width, &height);
		gTouchScaleX = width / density;
		gTouchScaleY = height / density;
		gTouchTravelX = gTouchTravelY = gTouchScroll = 0;
		gTouchWheel = gRawSwipe = 0;
		/* SDL clamps touches in the letterbox to 0 or 1. Consume the gesture
		 * without turning a tap in an empty margin into a game action. */
		gTouchIntro = StartupIntro_Active();
		gTouchMovie = gMoviePlaying;
		gTouchCgViewer = ExtrasPanel_CgViewerActive();
		if(gTouchIntro || gTouchMovie || gTouchCgViewer)
			gTouchUi = 2;
		else if(PortraitPanel_IsSettings(Sdl_ReadingChapter()) || PortraitPanel_IsKeyConfig(Sdl_ReadingChapter()) ||
			PortraitPanel_IsHudEditor(Sdl_ReadingChapter()) || PortraitPanel_IsChapterMap(Sdl_ReadingChapter()) ||
			PortraitPanel_IsActionMenu(Sdl_ReadingChapter()) ||
			PortraitPanel_IsConfirmation(Sdl_ReadingChapter()) || PortraitPanel_IsRouteChoice(Sdl_ReadingChapter()) ||
			PortraitPanel_IsMusic(Sdl_ReadingChapter()) || PortraitPanel_IsSave(Sdl_ReadingChapter()) ||
			t->x <= 0.0f || t->y <= 0.0f || t->x >= 1.0f || t->y >= 1.0f)
			gTouchUi = 2;
		else if(gTouchPressed == -1 && gTouchDownButton == -1)
			gTouchQueueN = 0; // an action still waiting of the previous gesture is over with it
		gTouchPressed = -1;
		if(!gTouchUi)
		{
			ActionMenu_GameplayPointerDetails(CONFIG_POINTER_DOWN, gTouchStartX, gTouchStartY);
			gSdlPointerX = gTouchStartX; // the polled pointer: OS_CursorGetPos reports this
			gSdlPointerY = gTouchStartY;
			if(gSdlHandlers.mouse_move) // and the move event, as a mouse would send before the press
				gSdlHandlers.mouse_move(gTouchStartX, gTouchStartY);
		}
	}
	else if(gTouchFingers == 1)
	{ // a second finger: no left click may be in the way of the two-finger tap
		gTouchTwo = 1;
		Input_HoldTouchSkip(0);
		Touch_ReleaseDrag();
	}
	if(gTouchFingers < 2)
		gTouchFingers++;
}

static void ReadingGesture(int action, int x, int y);

static void Touch_Up(SDL_TouchFingerEvent* t)
{
	uint32_t held, now = SDL_GetTicks(), due;
	if(gTouchFingers > 0)
		gTouchFingers--;
	if((int)t->fingerId != gTouchPrimary)
		return; // the second finger; the tap fires when the first one goes
	Input_HoldTouchSkip(0);
	ActionMenu_GameplayPointerDetails(CONFIG_POINTER_UP, gTouchLastX, gTouchLastY);
	held = now - gTouchStart;
	if(StartupIntro_Active())
	{
		if(gTouchIntro && !gTouchMoved && !gTouchTwo && held < TOUCH_TAP_MS)
			StartupIntro_Tap(0, (int)(t->x * gTouchScaleX), (int)(t->y * gTouchScaleY), 36);
	}
	else if(gTouchMovie || gMoviePlaying)
	{
		if(gTouchMovie && !gTouchMoved && !gTouchTwo && held < TOUCH_TAP_MS)
			Window_AdvanceMobileMovie();
	}
	else if(gTouchCgViewer)
	{
		if(ExtrasPanel_CgViewerActive() && !gTouchMoved && !gTouchTwo && held < TOUCH_TAP_MS)
			Touch_QueueFullClick(0, gSdlPicW / 2, gSdlPicH / 2, now);
	}
	else if(SDL_AtomicGet(&gDialogueChord))
		Touch_ReleaseDrag(); // Android cancelled the first finger when the second joined.
	else if(gTouchUi)
		; // An adapted panel owns this touch.
	else if(gTouchTwo)
	{
		if(!gTouchMoved && !gTouchUsed && held < TOUCH_TAP_MS)
			Touch_RightClick(gTouchLastX, gTouchLastY);
	}
	else if(gRawSwipe)
	{
		int direction = gTouchTravelX < 0 ? 1 : 2;
		if(fabsf(gTouchTravelX) >= 44 && fabsf(gTouchTravelX) > 1.45f * fabsf(gTouchTravelY))
			ReadingGesture(Reading_SwipeAction(direction), gTouchStartX, gTouchStartY);
	}
	else if(gTouchLeftDown)
		Touch_ReleaseDrag(); // the end of a drag
	else if(gTouchLongFired)
		; // the long press already opened the menu
	else if(!gTouchMoved && !gTouchUsed && (held < TOUCH_TAP_MS || ActionMenu_NativeGameplay()))
	{ /* a tap: one left click.  The press waits until the pointer has been
	   * on the spot for TOUCH_PRESS_MS, so a frame has found the item under
	   * the cursor before the button goes down */
		due = gTouchStart + TOUCH_PRESS_MS;
		if((int32_t)(due - now) < 0)
			due = now;
		int more = Sdl_DockMenuVisible() && Reading_DockMenuHit(gTouchStartX, gTouchStartY);
		if(more)
		{
			Reading_DockMenuActivate();
			Touch_QueueClick(1, gSdlPicW / 2, gSdlPicH / 2, due);
		}
		else if(!ActionMenu_GameplayActivate(gTouchStartX, gTouchStartY))
			Touch_QueueClick(0, gTouchStartX, gTouchStartY, due);
	}
	else if(!gTouchMoved && !gTouchUsed)
		Touch_RightClick(gTouchLastX, gTouchLastY); // held long, the timer was late
	gTouchPrimary = -1;
	gTouchPressed = -1;
	gTouchTwo = gTouchMoved = gTouchUsed = gTouchUi = 0;
}

static void Touch_Wheel(int delta)
{
	if(getenv("BGI_PREVIEW_PRESENTATION"))
		fprintf(stderr, "sdl: android: swipe wheel %d\n", delta);
	if(gSdlHandlers.mouse_wheel)
		gSdlHandlers.mouse_wheel(delta);
}

static void ReadingGesture(int action, int x, int y)
{
	if(!action || !gSdlActive || gMoviePlaying || Sdl_ReadingChapter() || !Reading_GestureAllowed(x, y))
		return;
	switch(action)
	{
		case READING_NEXT: Touch_QueueFullClick(0, x, y, SDL_GetTicks()); break;
		case READING_BACKLOG: Touch_Wheel(120); break;
		case READING_HOLD_START: Reading_BeginHold(); break;
	}
}

static void Touch_Motion(SDL_TouchFingerEvent* t)
{
	int x, y;
	float dy;
	if((int)t->fingerId != gTouchPrimary)
		return;
	Touch_Picture(t->x, t->y, &x, &y);
	/* SDL renormalizes and clamps x/y as the picture moves. The relative
	 * motion stays in surface coordinates, even when a swipe opens Backlog. */
	dy = t->dy * gTouchScaleY;
	gTouchTravelX += t->dx * gTouchScaleX;
	gTouchTravelY += dy;
	if(!gTouchMoved && (fabsf(gTouchTravelX) > TOUCH_MOVE_DP || fabsf(gTouchTravelY) > TOUCH_MOVE_DP))
		gTouchMoved = 1;
	if(gTouchUi)
	{ // the corner button: nothing of this gesture reaches the game
		gTouchLastX = x;
		gTouchLastY = y;
		return;
	}
	ActionMenu_GameplayPointerDetails(CONFIG_POINTER_MOVE, x, y);
	gSdlPointerX = x;
	gSdlPointerY = y;
	if(!gTouchMoved || gTouchTwo)
	{
		gTouchLastX = x;
		gTouchLastY = y;
		return;
	}
	Input_HoldTouchSkip(0);
	int direction = gTouchTravelX < 0 ? 1 : 2;
	if(gRawSwipe || (!gTouchLeftDown && !gTouchWheel && fabsf(gTouchTravelX) > fabsf(gTouchTravelY) * 1.45f &&
		Reading_SwipeAction(direction) && !Sdl_ReadingChapter() && Reading_GestureAllowed(gTouchStartX, gTouchStartY)))
	{
		gRawSwipe = 1;
		return;
	}
	if(!gTouchLeftDown && (gTouchWheel || fabsf(gTouchTravelY) * 2 > fabsf(gTouchTravelX) * TOUCH_SWIPE_AXIS))
	{
		gTouchUsed = 1;
		gTouchScroll += gTouchWheel ? dy : gTouchTravelY;
		gTouchWheel = 1;
		while(fabsf(gTouchScroll) >= TOUCH_SWIPE_DP)
		{
			int sign = gTouchScroll > 0 ? 1 : -1;
			Touch_Wheel(sign * 120);
			gTouchScroll -= sign * TOUCH_SWIPE_DP;
		}
	}
	else
	{ // a drag: the left button goes down where the finger went
		if(!gTouchLeftDown)
		{
			gTouchLeftDown = 1;
			gTouchPressed = 0;
			Touch_Enqueue(TOUCH_DOWN, 0, gTouchStartX, gTouchStartY, SDL_GetTicks());
		}
		Touch_Flush(); // the press goes out before the moves that follow it
		if(gTouchDownButton == 0 && gSdlHandlers.mouse_move)
			gSdlHandlers.mouse_move(x, y);
	}
	gTouchLastX = x;
	gTouchLastY = y;
}

static void GameplayMenuPointer(const ConfigPointerEvent_t* point)
{
	static int pressed, startedBlank, startedX, startedY;
	int phase = point->phase, x = -1, y = -1;
	int inside = (unsigned)point->x < 65536 && (unsigned)point->y < 65536;
	if(inside && phase != CONFIG_POINTER_CANCEL)
		Sdl_GameplayMenuTapPoint((unsigned)point->x, (unsigned)point->y, &x, &y);
	if(phase == CONFIG_POINTER_DOWN)
	{
		pressed = inside;
		startedBlank = ActionMenu_GameplayBlank(x, y);
		startedX = x;
		startedY = y;
	}
	ActionMenu_GameplayPointerDetails(phase, x, y);
	gGameplayMenuHover = inside && phase != CONFIG_POINTER_UP && phase != CONFIG_POINTER_CANCEL;
	gSdlPointerX = x;
	gSdlPointerY = y;
	if(gSdlHandlers.mouse_move)
		gSdlHandlers.mouse_move(x, y);
	if(phase == CONFIG_POINTER_UP && pressed && inside && startedBlank == ActionMenu_GameplayBlank(x, y))
	{
		if(startedBlank || (abs(x - startedX) + abs(y - startedY) <= 40 && !ActionMenu_GameplayActivate(x, y)))
			Touch_QueueFullClick(0, x, y, SDL_GetTicks());
	}
	if(phase == CONFIG_POINTER_UP || phase == CONFIG_POINTER_CANCEL)
		pressed = 0;
}

// a long press fires while the finger is still down, not on the release
static void Touch_Poll(void)
{
	int readingScroll = SDL_AtomicSet(&gReadingScroll, 0);
	SDL_AtomicLock(&gChapterTapLock);
	int readingClick = gReadingClick;
	uint32_t readingPosition = gReadingPosition;
	BackdropTap_t backdropTap = gBackdropTap;
	gBackdropTap.width = 0;
	int pressPhase = gReadingPressPhase, pressX = gReadingPressX, pressY = gReadingPressY;
	gReadingPressPhase = -1;
	uint32_t chapter = gChapterTapSerial;
	uint32_t scrollChapter = gConfigScrollSerial;
	int configScroll = gConfigScroll;
	ConfigPointerEvent_t configPoints[BGI_COUNTOF(gConfigPoints)];
	unsigned configPointCount = gConfigPointCount;
	memcpy(configPoints, gConfigPoints, configPointCount * sizeof *configPoints);
	gConfigPointCount = 0;
	int x = gChapterTapX, y = gChapterTapY;
	gReadingClick = 0;
	gChapterTapSerial = 0;
	gConfigScroll = 0;
	int gesture = gReadingGesture, gestureX = gReadingGestureX, gestureY = gReadingGestureY;
	gReadingGesture = 0;
	SDL_AtomicUnlock(&gChapterTapLock);
	uint32_t visibleChapter = Sdl_ReadingChapter();
	int routeChoice = PortraitPanel_IsRouteChoice(visibleChapter);
	if(gPreviewOpening)
	{
		return;
	}
	if(gSdlActive && configScroll && scrollChapter == visibleChapter)
	{
		MobilePad_Touch();
		if(PortraitPanel_IsSaveGrid(scrollChapter))
			SavePanel_Wheel(scrollChapter, configScroll / CONFIG_SCROLL_UNITS_PER_NOTCH);
		else if(PortraitPanel_IsExtras(scrollChapter))
			ExtrasPanel_Wheel(scrollChapter, configScroll / 64);
		else
			SettingsPanel_Scroll(scrollChapter, configScroll);
	}
	if(gSdlActive)
		for(unsigned i = 0; i < configPointCount; ++i)
		{
			ConfigPointerEvent_t* point = &configPoints[i];
			if(point->phase == CONFIG_POINTER_DOWN || point->phase == CONFIG_POINTER_CLICK)
				MobilePad_Touch();
			if(point->serial == SDL_GAMEPLAY_MENU_POINTER && !visibleChapter && ActionMenu_NativeGameplay())
				GameplayMenuPointer(point);
			else if(point->serial == BACKLOG_NATIVE_POINTER_SERIAL && !visibleChapter && !gMoviePlaying)
				BacklogPanel_Pointer(point->serial, point->phase, point->x, point->y);
			else if(point->serial == visibleChapter)
			{
				if(point->span > 0)
					HudLayout_Pinch(point->serial, point->phase, point->x, point->y, point->span);
				else
					PortraitPanel_Pointer(point->serial, point->phase, point->x, point->y);
			}
		}
	if(gSdlActive && chapter && chapter == visibleChapter)
	{
		MobilePad_Touch();
		PortraitPanel_Tap(chapter, x, y);
	}
	if(gSdlActive && (pressPhase == 1 || readingClick || backdropTap.width))
		MobilePad_Touch();
	if(HudLayout_Active())
	{
		SDL_AtomicSet(&gDialogueChordTap, 0);
		Input_HoldTouchSkip(0);
		gTouchQueueN = 0;
		if(gTouchDownButton >= 0)
		{
			Touch_Mouse(gTouchDownButton, 0, -1, -1);
			gTouchDownButton = -1;
		}
		gTouchPressed = -1;
		gTouchLeftDown = 0;
		if(gTouchFingers)
			gTouchUi = 2;
		return;
	}
	if(visibleChapter || gMoviePlaying || pressPhase == 0)
		Input_HoldTouchSkip(0);
	if(gesture && !(gesture == READING_HOLD_START && pressPhase == 0) &&
		(unsigned)gestureX < 65536 && (unsigned)gestureY < 65536 &&
		Sdl_ReadingDockSlot(gestureX, gestureY) < 0)
	{
		int px, py;
		Sdl_ReadingTapPoint(gestureX, gestureY, &px, &py);
		ReadingGesture(gesture, px, py);
	}
	if(pressPhase >= 0)
	{
		int slot = pressPhase && gSdlActive && !gMoviePlaying && !ActionMenu_NativeGameplay() ?
			Sdl_ReadingDockSlot(pressX, pressY) : -1;
		int phase = pressPhase == 1 ? CONFIG_POINTER_DOWN : pressPhase == 2 ? CONFIG_POINTER_MOVE : CONFIG_POINTER_UP;
		Reading_DockTouch(phase, slot);
	}
	/* Native panel taps arrive after a complete Android view gesture.
	 * They never enter the SDL finger path that resets gTouchPressed. */
	if(backdropTap.width && !readingClick && gSdlActive && !gMoviePlaying &&
		!ActionMenu_NativeGameplay() &&
		Sdl_IsBackdropPoint(backdropTap.downX, backdropTap.downY, backdropTap.width, backdropTap.height) &&
		Sdl_IsBackdropPoint(backdropTap.x, backdropTap.y, backdropTap.width, backdropTap.height))
	{
		readingClick = 1;
		readingPosition = 0x80008000u; // centre of the message band, away from its toolbar
	}
	if(!gMoviePlaying && readingClick && gSdlActive && (!visibleChapter || (routeChoice && readingClick == 2)))
	{
		int px, py, dockFeedbackOnly = 0;
		if(readingClick == 1 && Reading_WindowHidden())
			px = gSdlPicW / 2, py = gSdlPicH / 2;
		else
			Sdl_ReadingTapPoint(readingPosition >> 16, readingPosition & 65535u, &px, &py);
		if(readingClick == 1 && !Reading_WindowHidden())
			dockFeedbackOnly = Reading_DockTapFeedback(Sdl_ReadingDockSlot(readingPosition >> 16, readingPosition & 65535u));
		if(readingClick == 1 && Sdl_DockMenuVisible() && Reading_DockMenuHit(px, py))
		{
			readingClick = 2;
			px = gSdlPicW / 2;
			py = gSdlPicH / 2;
		}
		if(!dockFeedbackOnly && (px >= 0 || readingClick == 2) &&
			(readingClick != 1 || !Reading_LandscapeDockTap(px, py)))
			Touch_QueueFullClick(readingClick - 1, px, py, SDL_GetTicks());
		gSdlPointerX = px;
		gSdlPointerY = py;
		if(gSdlHandlers.mouse_move)
			gSdlHandlers.mouse_move(px, py);
	}
	if(!gMoviePlaying && gSdlActive && (!visibleChapter || PortraitPanel_IsSave(visibleChapter)))
		while(readingScroll)
		{
			int sign = readingScroll > 0 ? 1 : -1;
			Touch_Wheel(sign * 120);
			readingScroll -= sign;
		}
	/* Use an authored scene point so the menu stays available when the
	 * adapted dock and dialogue lie outside the window. */
	if(SDL_AtomicCAS(&gDialogueChordTap, 1, 0) && gSdlActive && !gMoviePlaying &&
		!visibleChapter && !ActionMenu_NativeGameplay() &&
		(Sdl_PortraitDialogueVisible() || Reading_GestureAllowed(gSdlPicW / 2, gSdlPicH / 2)))
		Touch_QueueFullClick(1, gSdlPicW / 2, gSdlPicH / 2, SDL_GetTicks());
	if(!gTouchFingers || SDL_AtomicGet(&gDialogueChord) || gTouchUi || gTouchTwo || gTouchMoved || gTouchLeftDown || gTouchLongFired ||
		ActionMenu_NativeGameplay() || PortraitPanel_IsHudEditor(visibleChapter))
		return;
	if(SDL_GetTicks() - gTouchStart < TOUCH_TAP_MS)
		return;
	gTouchLongFired = 1;
	gTouchUsed = 1;
	if(Reading_GestureAllowed(gTouchStartX, gTouchStartY))
		ReadingGesture(READING_HOLD_START, gTouchStartX, gTouchStartY);
	else
		Touch_RightClick(gTouchLastX, gTouchLastY);
}

/* The local preview asks for the archived opening after the normal title is
 * ready. The VM stays on that title, so diagnostic gestures belong to the
 * movie until it ends. Natural in-game movies keep the script's input rules. */
static void PreviewOpening_Poll(void)
{
	static uint32_t lastCheck;
	uint32_t now = SDL_GetTicks();
	if((uint32_t)(now - lastCheck) < 100 || gMoviePlaying || !gSdlActive ||
		gTouchFingers || gTouchQueueN || gTouchDownButton >= 0)
		return;
	lastCheck = now;
	const char* files = getenv("BGI_FILES_DIR");
	if(!getenv("BGI_PREVIEW_PRESENTATION") || !files)
		return;
	char request[1024];
	int n = snprintf(request, sizeof request, "%s/preview-opening.request", files);
	if(n <= 0 || (size_t)n >= sizeof request || unlink(request) != 0)
		return;
	Sdl_PreviewOpeningAudio(1);
	gPreviewOpening = Movie_PreviewArchived("op.mpg", gSdlPicW, gSdlPicH);
	if(!gPreviewOpening)
		Sdl_PreviewOpeningAudio(0);
	fprintf(stderr, "preview: opening movie %s\n", gPreviewOpening ? "started" : "unavailable");
}

static int PreviewOpening_Consume(const SDL_Event* ev)
{
	if(!gPreviewOpening)
		return 0;
	int dismiss = 0;
	switch(ev->type)
	{
		case SDL_FINGERUP:
			/* SDL maps touches over the picture to normalized coordinates. */
			dismiss = ev->tfinger.x > 0 && ev->tfinger.x < 1 &&
				ev->tfinger.y > 0 && ev->tfinger.y < 1;
			break;
		case SDL_MOUSEBUTTONUP:
			dismiss = ev->button.which != SDL_TOUCH_MOUSEID;
			break;
		case SDL_KEYUP:
			dismiss = ev->key.keysym.scancode == SDL_SCANCODE_ESCAPE ||
				ev->key.keysym.scancode == SDL_SCANCODE_AC_BACK;
			break;
		case SDL_FINGERDOWN: case SDL_FINGERMOTION: case SDL_MOUSEMOTION:
		case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEWHEEL: case SDL_KEYDOWN:
			break;
		default:
			return 0;
	}
	if(dismiss)
	{
		Movie_OnEvent(1);
		gPreviewOpening = 0;
		Sdl_PreviewOpeningAudio(0);
	}
	return 1;
}

// once: the hints the touch layer needs, and no screen blanking while reading
static void Android_Init(void)
{
	static int done;
	if(done)
		return;
	done = 1;
	SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0"); // this file synthesises the mouse
	SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1"); // Back reaches the app
	SDL_DisableScreenSaver();
}

#endif // __ANDROID__

// ---- keys ---------------------------------------------------------------------------------------

/* a key press or release of the main window: key_down (with the auto-repeat
 * flag) / syskey / key_up as Windows would deliver them.  F10, Alt and
 * Alt+key are system keys (WM_SYSKEYDOWN); of their releases the original's
 * window procedure only looks at F10. */
static void HandleKey(SDL_KeyboardEvent* k, int down)
{
	int vk = Keyboard_VirtualKeyFromHid((unsigned int)k->keysym.scancode);
	int sys;
#if defined(__ANDROID__)
	if(k->keysym.scancode == SDL_SCANCODE_AC_BACK || (k->keysym.scancode == SDL_SCANCODE_ESCAPE && HudLayout_Active()))
	{
		/* Back is a complete right click from the keyboard, without
		 * a finger gesture that can reset gTouchPressed. */
		if(down && !k->repeat && !HudLayout_Back())
			Touch_QueueFullClick(1, TouchPointerX(), TouchPointerY(), SDL_GetTicks());
		return;
	}
	if(HudLayout_Active())
	{
		if(vk && !down)
		{
			Sdl_NoteKey(vk, 0);
			Input_OnKeyUp(vk);
		}
		return;
	}
#endif
	if(!vk)
		return;
	sys = vk == 0x12 || vk == 0x79 || (k->keysym.mod & KMOD_ALT) != 0;
	Sdl_NoteKey(vk, down);
	if(down)
	{
		if(sys)
		{
			if(gSdlHandlers.syskey)
				gSdlHandlers.syskey(vk);
		}
		else if(gSdlHandlers.key_down)
			gSdlHandlers.key_down(vk, k->repeat ? 1 : 0);
	}
	else if(sys)
	{
		if(vk == 0x79 && gSdlHandlers.key_up)
			gSdlHandlers.key_up(vk); // WM_SYSKEYUP: the original's window procedure only looks at F10
	}
	else if(gSdlHandlers.key_up)
		gSdlHandlers.key_up(vk);
}

// ---- mouse --------------------------------------------------------------------------------------

static const int kButtonVk[5] = {1, 2, 4, 5, 6}; // the virtual key of each button index (VK_LBUTTON ..)

// SDL button -> the engine's index (0 L 1 R 2 M 3 X1 4 X2), -1 for others
static int ButtonIndex(Uint8 button)
{
	switch(button)
	{
		case SDL_BUTTON_LEFT: return 0;
		case SDL_BUTTON_RIGHT: return 1;
		case SDL_BUTTON_MIDDLE: return 2;
		case SDL_BUTTON_X1: return 3;
		case SDL_BUTTON_X2: return 4;
		default: return -1;
	}
}

/* a mouse button press or release: the press records the button, detects a
 * double click (WM_?BUTTONDBLCLK, raised in front of the ordinary press, for
 * the left and right buttons only) and raises mouse_button in picture
 * pixels */
static void HandleButton(SDL_MouseButtonEvent* b, int down)
{
	int idx = ButtonIndex(b->button);
	int x, y;
	if(idx < 0)
		return;
#if defined(__ANDROID__)
	if(b->which == SDL_TOUCH_MOUSEID || HudLayout_Active())
		return;
#endif
	Sdl_WindowToPicture((float)b->x, (float)b->y, &x, &y);
	Sdl_NoteKey(kButtonVk[idx], down);
	if(down && idx <= 1 && b->clicks == 2 && gSdlHandlers.double_click)
		gSdlHandlers.double_click(idx);
	if(gSdlHandlers.mouse_button)
		gSdlHandlers.mouse_button(idx, down, x, y);
}

// the wheel: one notch is WHEEL_DELTA, positive away from the user
static void HandleWheel(SDL_MouseWheelEvent* w)
{
	int delta;
	if(!w->y)
		return;
	delta = (int)w->y * 120;
	if(w->direction == SDL_MOUSEWHEEL_FLIPPED)
		delta = -delta;
#if defined(__ANDROID__)
	uint32_t chapter = Sdl_ReadingChapter();
	if(HudLayout_Active() || SavePanel_Wheel(chapter, delta / 120) || ExtrasPanel_Wheel(chapter, delta) ||
		SettingsPanel_Scroll(chapter, delta * 64))
		return;
#endif
	if(gSdlHandlers.mouse_wheel)
		gSdlHandlers.mouse_wheel(delta);
}

// a pointer move, in picture pixels
static void HandleMotion(SDL_MouseMotionEvent* m)
{
	int x, y;
	Sdl_WindowToPicture((float)m->x, (float)m->y, &x, &y);
#if defined(__ANDROID__)
	if(HudLayout_Active())
		return;
	gSdlPointerX = x; // where Back's synthetic right click lands
	gSdlPointerY = y;
#endif
	if(gSdlHandlers.mouse_move)
		gSdlHandlers.mouse_move(x, y);
}

#if defined(__ANDROID__)
// one finger went down / up / moved (a touch id, normalised coordinates)
static void HandleFinger(SDL_TouchFingerEvent* t, int what)
{
	Touch_Log(t, what == 0 ? "down" : what == 1 ? "up" : "move");
	switch(what)
	{
		case 0: MobilePad_Touch(); Touch_Down(t); break;
		case 1: Touch_Up(t); break;
		default: Touch_Motion(t); break;
	}
}
#endif

// ---- window events ------------------------------------------------------------------------------

#if defined(__ANDROID__)
static void CancelPanelPointer(void)
{
	uint32_t chapter = Sdl_ReadingChapter();
	PortraitPanel_Pointer(chapter, CONFIG_POINTER_CANCEL, 0, 0);
	BacklogPanel_Pointer(BACKLOG_NATIVE_POINTER_SERIAL, CONFIG_POINTER_CANCEL, 0, 0);
	if(PortraitPanel_IsHudEditor(chapter))
		HudLayout_Pinch(chapter, CONFIG_POINTER_CANCEL, 0, 0, 1);
}

/* The activity can pause and resume in any order (permission dialog, home
 * button, rotation).  Any sign of being away pauses the audio and tells the
 * engine the window lost focus; any sign of being visible again resumes it
 * and activates the window. */
static void Android_Suspend(const char* why)
{
	Input_HoldTouchSkip(0);
	CancelPanelPointer();
	SDL_AtomicLock(&gChapterTapLock);
	gConfigPointCount = 0;
	gBackdropTap.width = 0;
	gReadingPressPhase = -1;
	SDL_AtomicUnlock(&gChapterTapLock);
	SDL_AtomicSet(&gDialogueChord, 0);
	SDL_AtomicSet(&gDialogueChordTap, 0);
	Reading_DockTouch(CONFIG_POINTER_CANCEL, -1);
	if(gSdlActive)
	{
		gSdlActive = 0;
		if(gSdlHandlers.activate)
			gSdlHandlers.activate(0);
	}
	memset(gSdlKeys, 0, sizeof gSdlKeys); // nothing is held across a pause
	MpegMovie_SetActive(0);
	Sdl_AudioSuspend(1);
	fprintf(stderr, "sdl: android: paused (%s)\n", why);
}

static void Android_Resume(const char* why)
{
	int was = gSdlActive;
	if(gSdlMinimized)
	{
		gSdlMinimized = 0;
		if(gSdlHandlers.sized)
			gSdlHandlers.sized(0);
	}
	Sdl_AudioSuspend(0);
	MpegMovie_SetActive(1);
	gSdlActive = 1;
	if(!was && gSdlHandlers.activate)
		gSdlHandlers.activate(1);
	Sdl_SyncClientSize(); // the surface may have another size or density
	Sdl_ApplyLogical();   // and the logical size has to follow it
	if(gSdlHandlers.paint)
		gSdlHandlers.paint();
	fprintf(stderr, "sdl: android: resumed (%s)\n", why);
}
#endif

static void HandleWindowEvent(SDL_WindowEvent* w)
{
	switch(w->event)
	{
		case SDL_WINDOWEVENT_EXPOSED: // uncovered: repaint everything
			if(gSdlHandlers.paint)
				gSdlHandlers.paint();
			break;
		case SDL_WINDOWEVENT_SHOWN:
			gSdlShown = 1;
#if defined(__ANDROID__)
			Android_Resume("shown");
#endif
			break;
		case SDL_WINDOWEVENT_HIDDEN:
			gSdlShown = 0;
#if defined(__ANDROID__)
			Android_Suspend("hidden");
#endif
			break;
		case SDL_WINDOWEVENT_FOCUS_GAINED:
			gSdlActive = 1;
			if(gSdlHandlers.activate)
				gSdlHandlers.activate(1);
#if defined(__ANDROID__)
			Android_Resume("focus gained");
#endif
			break;
		case SDL_WINDOWEVENT_FOCUS_LOST:
#if defined(__ANDROID__)
			CancelPanelPointer();
#endif
			gSdlActive = 0;
			memset(gSdlKeys, 0, sizeof gSdlKeys); // nothing is held across a focus loss
			if(gSdlHandlers.activate)
				gSdlHandlers.activate(0);
			break;
		case SDL_WINDOWEVENT_MINIMIZED:
			gSdlMinimized = 1;
			if(gSdlHandlers.sized)
				gSdlHandlers.sized(1);
#if defined(__ANDROID__)
			Android_Suspend("minimized");
#endif
			break;
		case SDL_WINDOWEVENT_RESTORED:
			if(gSdlMinimized)
			{
				gSdlMinimized = 0;
				if(gSdlHandlers.sized)
					gSdlHandlers.sized(0);
			}
#if defined(__ANDROID__)
			Android_Resume("restored");
#endif
			break;
		case SDL_WINDOWEVENT_SIZE_CHANGED: // the renderer redoes the scaling itself; the size is noted
			gSdlClientW = w->data1;
			gSdlClientH = w->data2;
#if defined(__ANDROID__)
			/* SDL re-applies the logical size on a resize but defers the
			 * viewport flush on Android: do it here, then repaint */
			Sdl_ApplyLogical();
			if(gSdlHandlers.paint)
				gSdlHandlers.paint();
#endif
			break;
		case SDL_WINDOWEVENT_DISPLAY_CHANGED: // another monitor or a resolution change
			OS_ScreenSize(&gSdlScreenW, &gSdlScreenH);
			if(gSdlHandlers.display_change)
				gSdlHandlers.display_change();
#if defined(__ANDROID__)
			Sdl_SyncClientSize();
			Sdl_ApplyLogical();
			if(gSdlHandlers.paint)
				gSdlHandlers.paint();
#endif
			break;
		default:
			break;
	}
}

// ---- the pump -----------------------------------------------------------------------------------

/* `quit` (OS_PostQuit, a signal) and the close request (OS_WindowClose) come
 * first - they are this back end's posted messages - then one SDL event;
 * 1 when something was delivered.  `quit` may not return (the engine throws
 * out of its loop). */
int OS_PumpMessages(void)
{
	SDL_Event ev;
#if defined(__ANDROID__)
	if(atomic_exchange(&gSaveTransferQuit, 0))
		OS_PostQuit();
	Android_Init();
	Touch_Poll();  // a long press fires while the finger is still down
	Touch_Flush(); // and the presses / releases whose time has come go out
#endif
	if(gSdlQuitPosted)
	{
		gSdlQuitPosted = 0;
		if(gSdlHandlers.quit)
			gSdlHandlers.quit();
		return 1;
	}
	if(gSdlCloseRequested)
	{
		gSdlCloseRequested = 0;
		if(gSdlHandlers.close_request)
			gSdlHandlers.close_request();
		return 1;
	}
	if(!gSdlWin)
		return 0;
#if defined(__ANDROID__)
	if(MpegMovie_TakeCompletion())
	{
		if(gSdlHandlers.movie_event)
			gSdlHandlers.movie_event(1);
		gPreviewOpening = 0;
		Sdl_PreviewOpeningAudio(0);
		return 1;
	}
	PreviewOpening_Poll();
	Sdl_UpdateMovie();
#endif
	if(!SDL_PollEvent(&ev))
		return 0;
#if defined(__ANDROID__)
	if(PreviewOpening_Consume(&ev))
		return 1;
	if(Sdl_ControllerEvent(&ev))
		return 1;
#endif
	switch(ev.type)
	{
		case SDL_QUIT: // the close box or Alt+F4
			if(gSdlHandlers.close_request)
				gSdlHandlers.close_request();
			break;
		case SDL_WINDOWEVENT:
			HandleWindowEvent(&ev.window);
			break;
		case SDL_KEYDOWN:
			HandleKey(&ev.key, 1);
			break;
		case SDL_KEYUP:
			HandleKey(&ev.key, 0);
			break;
		case SDL_MOUSEMOTION:
			HandleMotion(&ev.motion);
			break;
		case SDL_MOUSEBUTTONDOWN:
			HandleButton(&ev.button, 1);
			break;
		case SDL_MOUSEBUTTONUP:
			HandleButton(&ev.button, 0);
			break;
		case SDL_MOUSEWHEEL:
			HandleWheel(&ev.wheel);
			break;
#if defined(__ANDROID__)
		case SDL_FINGERDOWN:
			HandleFinger(&ev.tfinger, 0);
			break;
		case SDL_FINGERUP:
			HandleFinger(&ev.tfinger, 1);
			break;
		case SDL_FINGERMOTION:
			HandleFinger(&ev.tfinger, 2);
			break;
#endif
#if defined(__ANDROID__)
		case SDL_APP_WILLENTERBACKGROUND: // the activity goes away: no audio while it is gone
			Android_Suspend("app will enter background");
			break;
		case SDL_APP_DIDENTERFOREGROUND: // and back, with the surface ready
			Android_Resume("app did enter foreground");
			break;
#endif
		case SDL_DROPFILE: // a file dropped on the window (after OS_DragAccept(1))
			if(gDragAccept && gSdlHandlers.drop_file)
				gSdlHandlers.drop_file(ev.drop.file);
			SDL_free(ev.drop.file);
			break;
		default:
			break;
	}
	return 1;
}
