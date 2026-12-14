/*
 * This file is part of OpenBGI (https://openbgi.net).
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * apple_internal.h - the state shared by the files of the Apple back end
 *                    (src/os/apple/): the host thread and its configuration
 *                    (host.c), the window's event queue and picture
 *                    (window.c), the audio output (audio.c) and the fonts (font.c)
 *
 * The system services come from the POSIX back end (files, paths,
 * registry, time, threads, Shift-JIS through iconv: src/os/posix/), with
 * machine.c replaced; this directory holds what an iPhone, an iPad, an
 * Apple TV or a Vision Pro does differently.  The public side is
 * inc/bgi/apple_host.h.
 */
#ifndef BGI_APPLE_INTERNAL_H
#define BGI_APPLE_INTERNAL_H

#include "bgi/os.h"
#include "bgi/os_common.h"
#include "bgi/os_posix.h"
#include "bgi/apple_host.h"

#include <pthread.h>

// ---- host.c: configuration ------------------------------------------------------------------
extern char gAppleGameDir[1024];    // with a trailing '/'
extern char gAppleOverlayDir[1024]; // "" for none, else with a trailing '/'
extern char gAppleSaveDir[1024];    // "" for none, else with a trailing '/'
extern int gAppleChinese;           // the script text is GBK (font.c decodes it so)
// the application's answer to a message box (OS_IDOK, ...); -1 when it installed no handler
int AppleHost_AskMessageBox(const char* text, const char* caption, uint32_t flags);

// ---- window.c: the event queue of the main window ----------------------------------------------
enum
{
	APPLE_EV_KEY = 1,  // a = virtual key, b = down
	APPLE_EV_MOVE,     // a = x, b = y
	APPLE_EV_BUTTON,   // a = button, b = down, c = x, d = y
	APPLE_EV_WHEEL,    // a = delta
	APPLE_EV_CHAPTER,  // a = chapter index serial, b and c = normalized position
	APPLE_EV_CONFIG_SCROLL, // a = panel serial, b = normalized vertical drag
	APPLE_EV_READING_GESTURE,
	APPLE_EV_CONFIG_POINTER, // a = serial, b = phase, c and d = normalized position
	APPLE_EV_HUD_PINCH, // a = serial, b = packed span and phase, c and d = normalized center
	APPLE_EV_PAD_BUTTON, // a = controller, b = physical button, c = down
	APPLE_EV_PAD_AXIS, // a = controller, b = axis, c = signed value
	APPLE_EV_PAD_TOUCH,
	APPLE_EV_PAD_CONNECT,
	APPLE_EV_PAD_DISCONNECT,
	APPLE_EV_PAD_AVAILABLE,
	APPLE_EV_ACTIVATE, // a = active
	APPLE_EV_CLOSE,    // the application asked the engine to end
	APPLE_EV_SAVE_TRANSFER_QUIT,
	APPLE_EV_PAINT,    // repaint the whole window
	APPLE_EV_STARTUP_INTRO_TAP,
	APPLE_EV_AUDIO_RESUME
};
void AppleWindow_PushEvent(int type, int a, int b, int c, int d);
void AppleWindow_PushPadConnect(int id, const char* name);
void AppleWindow_Reset(void); // before a new run of the engine

// ---- window.c: the picture ---------------------------------------------------------------------
// the window image (client size, 0x00RRGGBB) and its lock; host.c hands it to the application
extern pthread_mutex_t gAppleFrameLock;
extern uint32_t* gAppleFrame;
extern int gAppleFrameW, gAppleFrameH;
extern uint32_t gAppleFrameSerial;
extern int gAppleStartupIntroFrame;
void AppleWindow_AddReadingFrame(AppleHostFrame_t* out); // under gAppleFrameLock

// ---- audio.c ------------------------------------------------------------------------------------
int AppleAudio_Rate(void); // the output rate of the running output, 0 when none
void AppleAudio_Resume(void);

// ---- font.c -------------------------------------------------------------------------------------
void AppleFont_SetSetupFonts(const char* dialogue, int bundled, const char* dates);
int AppleFont_Register(const char* path); // a font file for the faces of OS_FontOpen; 1 ok
// engine text (Shift-JIS, or GBK under the Chinese patch) as UTF-8 for the application
void AppleText_ToUtf8(const char* text, char* out, size_t n);

#endif
