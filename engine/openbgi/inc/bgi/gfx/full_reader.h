/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BGI_FULL_READER_H
#define BGI_FULL_READER_H

#include "bgi/gfx/bitmap.h"
#include "bgi/mobile_viewport.h"

struct WaitTextOut;
struct Window;
struct RichChar;
struct ReadingPrefs;
struct ReadingSpeaker;

void FullReader_Reset(void);
void FullReader_Update(uint32_t now);
int FullReader_PaintName(Bmp_t* out, const char* text, const char* face, int size, int bold,
	int x, int y, uint32_t colour, const int32_t style[5], Rect_t* bounds);
void FullReader_SpeakerFace(const char* face, int bold);
int FullReader_IsNativePage(const struct Window* window);
int FullReader_UsesPage(void);
int FullReader_Scripted(void);
MobileViewport_t FullReader_PaperBounds(int steam);
/* Capture one live dialogue wait. Legacy and special script presentations may be left uncaptured. */
void FullReader_Capture(const struct WaitTextOut* wait, const char* text, const char* speaker, int stopForInput, uint32_t colour, const int32_t* style);
void FullReader_CaptureSkip(const struct Window* window, const char* text, uint32_t colour, const int32_t* style);
void FullReader_ClearDialogue(const struct Window* window);
void FullReader_Reveal(const struct WaitTextOut* wait, const struct RichChar* glyphs);
void FullReader_Ready(const struct WaitTextOut* wait);
void FullReader_Cursor(const struct WaitTextOut* wait, int visible);
void FullReader_ClearWait(const struct WaitTextOut* wait);
int FullReader_UsesAuthoredText(const struct Window* window);
int FullReader_HasDialogue(const struct Window* window);
int FullReader_DialogueSpeaker(const struct Window* window, int authoredSpeaker);
int FullReader_DialogueSpeakerInk(const struct Window* window, Bmp_t* ink, int* top, struct ReadingSpeaker* speaker);
int FullReader_DrawDialogue(const struct Window* window, Bmp_t* out, MobileViewport_t text,
	int type, int steam, int preview);
int FullReader_OwnsAdvance(const struct WaitTextOut* wait);
/* Hold a completed skipped passage through one visible frame before the script clears it. */
int FullReader_PresentSkip(struct WaitTextOut* wait, uint32_t now);
/* Present overflowing pages over the existing voice-aware Auto wait. */
void FullReader_AutoProgress(const struct WaitTextOut* wait, int elapsed, int duration);
/* A consumed advance is strictly local. The caller retains control of BGI and the Auto timer. */
int FullReader_PageInput(const struct WaitTextOut* wait, uint32_t input, int autoAdvance);
void FullReader_PaintSampleDialogue(Bmp_t* out, MobileViewport_t text, int type, int speakerTop,
	int speakerType, int linePitch);
void FullReader_PaintSample(Bmp_t* out, const Bmp_t* artwork, MobileViewport_t text, int steam,
	int bottomVisible, int live, struct ReadingPrefs prefs);
/* Borrowed ARGB32 reader surface, including the glass during empty frames. */
const Bmp_t* FullReader_Render(const struct Window* window, int width, int height, int steam, int textLevel, MobileViewport_t text, int bottomVisible);

#endif
