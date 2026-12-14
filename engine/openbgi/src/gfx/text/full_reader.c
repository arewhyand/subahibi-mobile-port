/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/display.h"
#include "bgi/engine.h"
#include "bgi/gfx/bmpmgr.h"
#include "bgi/gfx/bmpops.h"
#include "bgi/gfx/font.h"
#include "bgi/gfx/full_reader.h"
#include "bgi/gfx/gfxmgr.h"
#include "bgi/gfx/objects.h"
#include "bgi/gfx/portrait_panel.h"
#include "bgi/gfx/reading.h"
#include "bgi/gfx/sprite.h"
#include "bgi/gfx/text.h"
#include "bgi/gfx/window.h"
#include "bgi/strutil.h"
#include "bgi/sys.h"
#include "layout_internal.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

enum { HISTORY_COUNT = 24, TEXT_BYTES = 32768, SPEAKER_BYTES = 512, WRAP_CACHE_SIZE = 512 };

typedef struct Passage
{
	uint32_t id;
	char* text;
	char* speaker;
	size_t revealed;
	int ready;
	uint32_t colour;
	int32_t style[5];
} Passage_t;

typedef struct Cursor
{
	uint32_t id;
	size_t offset;
} Cursor_t;

typedef struct ReaderLineEnd
{
	int x, y;
} ReaderLineEnd_t;

typedef struct ReaderLayout
{
	int left, right, top, bottom;
	int pitch, speakerGap, paragraphGap, marker;
} ReaderLayout_t;

static Passage_t gHistory[HISTORY_COUNT];
static int gCount;
static uint32_t gLastId;
static const struct WaitTextOut* gWait;
static const struct Window* gContinuationWindow;
static int gStopForInput;
static uint16_t gSourceEnds[TEXT_BYTES];
static uint16_t gSourceOpacity[TEXT_BYTES];
static size_t gSourceCount, gRevealStart;
static int gTextLevel;
static int gFallback;
static Cursor_t gPage, gNext;
static uint32_t gReaderHandoff;
static int gDirty, gPageTurn, gNewPassage, gCursorVisible, gFreshPage;
static FontRaster_t* gBody;
static FontRaster_t* gSpeaker;
static int gLatinAdvances[2][0x7f - 0x20];
static Bmp_t gBodyGlyph, gSpeakerGlyph, gGlass, gReader, gAdvance;
static int gType, gFontScale, gSpacing, gTint, gSteam, gMode, gPaperOpacity, gPaperBottomVisible;
static int gAuthoredPage;
static char gFontFace[sizeof(((FontInfo_t*)0)->name)];
static char gSpeakerFace[sizeof gFontFace];
static int gNativeBold, gNativeItalic, gNativeWidth, gSpeakerBold, gFontsUnavailable;
static int gNativeSize, gNativePitch, gNativeProportional;
static const Window_t* gPassageWindow;
static int gPassageHasSpeaker, gDialogueCleared;
static Bmp_t gPassageSpeakerInk;
static int gPassageSpeakerTop;
static ReadingSpeaker_t gPassageSpeaker;
typedef struct ReaderScene
{
	int bitmap, generation;
} ReaderScene_t;
static ReaderScene_t gPassageScene = {-1, -1};
static struct
{
	const char *start, *end, *next;
	const FontRaster_t* font;
	int width, rim;
} gWrap[WRAP_CACHE_SIZE];
static int gGlassDirty, gReaderTextMissing;
static ReaderLayout_t gLayout;
static ReaderLayout_t gDialogueLayout;
static size_t gDialoguePage, gDialogueNext;
static int gAutoStart, gAutoLast, gAutoDuration, gAutoPage, gAutoPages;


static void FreePassage(Passage_t* passage)
{
	BGI_Free(passage->text);
	BGI_Free(passage->speaker);
	memset(passage, 0, sizeof *passage);
}

static void FreeFonts(void)
{
	memset(gWrap, 0, sizeof gWrap);
	memset(gLatinAdvances, 0, sizeof gLatinAdvances);
	if(gBody)
		FontRaster_Delete(gBody);
	if(gSpeaker)
		FontRaster_Delete(gSpeaker);
	gBody = gSpeaker = NULL;
	Bmp_Free(&gBodyGlyph);
	Bmp_Free(&gSpeakerGlyph);
	gType = 0;
}

void FullReader_Reset(void)
{
	for(int index = 0; index < gCount; ++index)
		FreePassage(&gHistory[index]);
	gCount = 0;
	gLastId = 0;
	gWait = NULL;
	gPassageWindow = NULL;
	gPassageScene = (ReaderScene_t){-1, -1};
	gPassageHasSpeaker = gDialogueCleared = 0;
	Bmp_Free(&gPassageSpeakerInk);
	gContinuationWindow = NULL;
	gFallback = 0;
	gPage = gNext = (Cursor_t){0, 0};
	gReaderHandoff = 0;
	gDialoguePage = gDialogueNext = 0;
	gDirty = gPageTurn = gNewPassage = gCursorVisible = gFreshPage = 0;
	gMode = gAuthoredPage = gAutoPages = 0;
	gGlassDirty = 1;
	gReaderTextMissing = 0;
	gFontFace[0] = gSpeakerFace[0] = '\0';
	gNativeBold = gNativeItalic = gNativeWidth = gSpeakerBold = gFontsUnavailable = 0;
	gNativeSize = gNativePitch = gNativeProportional = 0;
	FreeFonts();
	Bmp_Free(&gReader);
	Bmp_Free(&gGlass);
	Bmp_Free(&gAdvance);
}

static int Blank(uint32_t code)
{
	return code == ' ' || code == '\t' || code == (gTextUtf8 ? 0x3000u : 0x8140u);
}

static int StartsTag(const char* tag, size_t length, const char* prefix)
{
	size_t size = strlen(prefix);
	if(length < size)
		return 0;
	for(size_t index = 0; index < size; ++index)
	{
		unsigned char code = (unsigned char)tag[index];
		if(code >= 'A' && code <= 'Z')
			code = (unsigned char)(code - 'A' + 'a');
		if(code != (unsigned char)prefix[index])
			return 0;
	}
	return 1;
}

/* Authored RichText uses angle-bracket commands and binary control bytes. Preserve
 * actual paragraph boundaries. Hand effects that need their own layout to RichText. */
static char* CopyText(const char* source, size_t capacity, uint16_t* sourceEnds)
{
	if(!source)
		return NULL;
	size_t bytes = strlen(source);
	if(bytes >= capacity)
		return NULL;
	char* copy = BGI_Alloc(bytes + 1);
	size_t used = 0, lastInk = 0;
	int literal = 0;
	for(const char* p = source; *p; )
	{
		if(*p == '<')
		{
			const char* close = strchr(p, '>');
			if(close && close > p + 1)
			{
				if(literal)
					literal = 0;
				else
				{
					size_t length = (size_t)(close - p - 1);
					const char* tag = p + 1;
					if(length == 1 && *tag == '/')
						literal = 1;
					else if(StartsTag(tag, length, "r") || StartsTag(tag, length, "l") ||
						StartsTag(tag, length, "cr"))
					{
						BGI_Free(copy);
						return NULL;
					}
					p = close + 1;
					continue;
				}
			}
		}
		if(*p == '\r' && p[1] == '\n')
			++p;
		if(*p == '\n')
		{
			if(sourceEnds)
				sourceEnds[used] = (uint16_t)(p + 1 - source);
			copy[used++] = '\n';
			++p;
			continue;
		}
		if((uint8_t)*p < 0x20)
		{
			++p;
			continue;
		}
		uint32_t code;
		int length = TextGetChar(&code, p);
		if(length <= 0 || (size_t)length > bytes - (size_t)(p - source) || (code >= 0xff01u && code <= 0xffffu && length == 2))
		{
			BGI_Free(copy);
			return NULL;
		}
		if(sourceEnds)
			for(int byte = 0; byte < length; ++byte)
				sourceEnds[used + (size_t)byte] = (uint16_t)(p + length - source);
		memcpy(copy + used, p, (size_t)length);
		used += (size_t)length;
		if(!Blank(code))
			lastInk = used;
		p += length;
	}
	copy[lastInk] = '\0';
	return copy;
}

void FullReader_ClearDialogue(const struct Window* window)
{
	if(window == gPassageWindow)
	{
		/* The script can clear and restore the native text opacity before it
		 * supplies the next passage. Do not repaint the previous first page. */
		gDialogueCleared = 1;
		gDialogueNext = 0;
	}
	if(window == gContinuationWindow)
		gContinuationWindow = NULL;
	if(FullReader_IsNativePage(window) ||
		(Reading_IsDialogue(window) && window->textVisible && window->textLevel >= 256))
		gFreshPage = 1;
}

static int ContinuePassage(Passage_t* passage, const char* body, int joinWithSpace)
{
	size_t length = strlen(passage->text), extra = strlen(body);
	int separator = joinWithSpace && length && *body != '\n' &&
		!strchr(" .,;:!?)]", *body) && passage->text[length - 1] != '\n';
	if(length + separator + extra >= TEXT_BYTES)
		return 0;
	char* joined = BGI_Alloc(length + separator + extra + 1);
	memcpy(joined, passage->text, length);
	if(separator)
		joined[length++] = ' ';
	memcpy(joined + length, body, extra + 1);
	BGI_Free(passage->text);
	passage->text = joined;
	passage->revealed = length;
	gRevealStart = length;
	passage->ready = 0;
	return 1;
}

int FullReader_UsesPage(void)
{
	return gAuthoredPage || Reading_GetPrefs().readerMode;
}

int FullReader_Scripted(void)
{
	return gAuthoredPage;
}

int FullReader_IsNativePage(const Window_t* window)
{
	if(!window || !window->obj.owner || window->obj.owner->vt != &Group_Vtbl)
		return 0;
	int steam = window->w == 1248 && window->h == 880;
	if(!steam && (window->w != 1280 || window->h != 960))
		return 0;
	/* The two original msgwndctrl scripts can replace the dialogue group
	 * with a full-page text window at its origin and the same separate dock. */
	int body = 0, dock = 0;
	for(const ChildNode_t* child = window->obj.owner->children; child; child = child->next)
	{
		if(child->obj == &window->obj)
			body = child->dx == 0 && child->dy == 0;
		else if(child->obj->vt == &Window_Vtbl)
		{
			const Window_t* other = (const Window_t*)child->obj;
			dock |= other->w == (steam ? 1026 : 939) && other->h == (steam ? 64 : 40);
		}
	}
	return body && dock;
}

static int ReaderBackgroundBitmap(const Background_t* background)
{
	if(!background || !background->mode || !background->obj.vt->isVisible(&background->obj))
		return -1;
	switch(background->typeId)
	{
		case 1: return ((const Bg1_t*)background)->bmp;
		case 2: return ((const Bg2_t*)background)->bmp;
		case 3: return ((const Bg3_t*)background)->bmp[0];
		case 4: return ((const Bg4_t*)background)->bmp1;
		case 5: return ((const Bg5_t*)background)->count ? ((const Bg5_t*)background)->frame[0].bmp : -1;
		case 6: return ((const Bg6_t*)background)->bmp;
		case 7: return ((const Bg7_t*)background)->bmp;
		case 8: return ((const Bg8_t*)background)->bmp;
		case 9: return ((const Bg9_t*)background)->bmp;
		case 10: return ((const Bg10_t*)background)->bmp;
		case 11: return ((const Bg11_t*)background)->front;
		case 12: return ((const Bg12_t*)background)->layer[0].bmp;
		default: return -1;
	}
}

static ReaderScene_t ReaderScene(void)
{
	if(!gGfx || !gGfx->comp)
		return (ReaderScene_t){-1, -1};
	int bitmap = ReaderBackgroundBitmap(gGfx->background);
	Rect_t screen;
	Rect_FromBmp(&screen, &gGfx->back);
	/* Date cards or CGs may be drawn as full-screen sprites. Follow
	 * scene art, skipping character art and foreground UI. */
	for(const ObjNode_t* n = gGfx->comp->objects; n; n = n->next)
	{
		const DispObj_t* obj = n->obj;
		uint32_t key = obj->vt->sortKey(obj);
		if(key >= (128u << 20))
			break;
		if(obj->vt != &Sprite_Vtbl || key < Gfx_GetDrawLimit(gGfx) ||
			!obj->vt->isVisible(obj) || DispObj_EffectiveLevel(obj) >= 128)
			continue;
		const Sprite_t* sprite = (const Sprite_t*)obj;
		int candidate = sprite->bmp2 >= 0 && sprite->mixRatio >= 128 ? sprite->bmp2 : sprite->bmp1;
		if(candidate < 0 || BmpMgr_CharacterArt(gBmpMgr, candidate))
			continue;
		Rect_t bounds;
		DispObj_ScreenRect(obj, &bounds);
		if(Rect_Clip(&bounds, &screen) && bounds.r - bounds.l + 1 >= gGfx->back.w * 3 / 4 &&
			bounds.b - bounds.t + 1 >= gGfx->back.h * 2 / 3)
			bitmap = candidate;
	}
	return (ReaderScene_t){bitmap, bitmap < 0 ? -1 : BmpMgr_Generation(gBmpMgr, bitmap)};
}

static void CapturePassage(const Window_t* window, const char* text, const char* speaker, int stopForInput,
	uint32_t colour, const int32_t* style)
{
	int authoredPage = FullReader_IsNativePage(window);
	int readingPage = authoredPage || Reading_GetPrefs().readerMode;
	ReaderScene_t scene = readingPage ? ReaderScene() : (ReaderScene_t){-1, -1};
	int sceneChanged = readingPage && gCount &&
		(scene.bitmap != gPassageScene.bitmap || scene.generation != gPassageScene.generation);
	gPassageScene = scene;
	if(sceneChanged || authoredPage != gAuthoredPage || (authoredPage && window != gPassageWindow))
	{
		/* Scene and reader-mode changes start a fresh page. The script
		 * owns the backlog independently of this presentation. */
		for(int i = 0; i < gCount; ++i)
			FreePassage(&gHistory[i]);
		gCount = 0;
		gPage = gNext = (Cursor_t){0, 0};
		gReaderHandoff = 0;
		gFreshPage = gGlassDirty = 1;
		gContinuationWindow = NULL;
		gAuthoredPage = authoredPage;
		if(sceneChanged && getenv("BGI_PREVIEW_PRESENTATION"))
			fprintf(stderr, "reading: new scene, starting fresh page\n");
		if(getenv("BGI_PREVIEW_PRESENTATION"))
			fprintf(stderr, "reading: %s %s window\n", window->w == 1204 || window->w == 1248 ?
				"steam" : "fvhd", authoredPage ? "authored full-page" : "dialogue");
	}
	int continuation = window == gContinuationWindow;
	int unsupported = continuation && gFallback;
	gPassageWindow = window;
	gDialogueCleared = 0;
	Rect_t speakerInk;
	int hasSpeaker = Reading_SpeakerName(window, &speakerInk);
	gPassageHasSpeaker = hasSpeaker || (continuation && gPassageHasSpeaker);
	gStopForInput = stopForInput;
	gContinuationWindow = stopForInput ? NULL : window;
	gCursorVisible = 0;
	gFallback = 1;
	gPageTurn = gAutoPages = 0;
	gNext = (Cursor_t){0, 0};
	gDirty = 1;
	gRevealStart = gSourceCount = 0;
	memset(gWrap, 0, sizeof gWrap);
	char* body = CopyText(text, TEXT_BYTES, gSourceEnds);
	if(unsupported || !body || !*body)
	{
		gDialoguePage = gDialogueNext = 0;
		BGI_Free(body);
		return;
	}
	gSourceCount = strlen(body);
	memset(gSourceOpacity, 0, gSourceCount * sizeof *gSourceOpacity);
	if(hasSpeaker || !continuation)
	{
		/* The script edits the name plate before it starts the next wait.
		 * Keep the copy paired with the body until that wait takes over. */
		Bmp_t ink;
		Bmp_Free(&gPassageSpeakerInk);
		if(hasSpeaker && Reading_PortraitSpeakerInk(window, &ink, &gPassageSpeakerTop, &gPassageSpeaker) &&
			Bmp_Alloc(&gPassageSpeakerInk, ink.w, ink.h, ink.mode))
			Bmp_CopyRect(&gPassageSpeakerInk, &ink);
	}
	if(continuation && gCount > 0)
	{
		Passage_t* previous = &gHistory[gCount - 1];
		if(!speaker || !*speaker || !previous->speaker || !*previous->speaker ||
			strcmp(previous->speaker, speaker) == 0)
		{
			gFallback = !ContinuePassage(previous, body, !gMobileJapanese);
			if(!gFallback && speaker && *speaker && (!previous->speaker || !*previous->speaker))
			{
				BGI_Free(previous->speaker);
				previous->speaker = CopyText(speaker, SPEAKER_BYTES, NULL);
			}
			BGI_Free(body);
			gDirty = 1;
			return;
		}
	}
	if(gCount == HISTORY_COUNT)
	{
		FreePassage(&gHistory[0]);
		memmove(gHistory, gHistory + 1, (HISTORY_COUNT - 1) * sizeof *gHistory);
		--gCount;
	}
	gDialoguePage = gDialogueNext = 0;
	FontInfo_t font;
	int hasFont = gTextBmpMgr && BmpMgr_FontInfo(gTextBmpMgr, &font, window->font);
	if(hasFont &&
		(strcmp(gFontFace, font.name) || gNativeBold != font.bold || gNativeItalic != font.italic || gNativeWidth != font.widthPct))
	{
		memcpy(gFontFace, font.name, sizeof gFontFace);
		gFontFace[sizeof gFontFace - 1] = '\0';
		gNativeBold = font.bold;
		gNativeItalic = font.italic;
		gNativeWidth = font.widthPct;
		gType = 0;
		if(getenv("BGI_PREVIEW_PRESENTATION"))
			fprintf(stderr, "reading: font handle=%d size=%d width=%d bold=%d italic=%d aa=%d outline=%d,%d,%d rgb=%06x\n",
				window->font, font.size, font.widthPct, font.bold, font.italic, gAaScale,
				style ? style[0] : 0, style ? style[1] : 0, style ? style[2] : 0,
				(unsigned)(colour & 0xffffffu));
	}
	gNativeSize = window->fontSize;
	gNativeProportional = window->proportional;
	gNativePitch = Layout_Pitch(gNativeProportional, hasFont ? &font : NULL);
	Passage_t* passage = &gHistory[gCount++];
	*passage = (Passage_t){.id = ++gLastId, .text = body, .speaker = CopyText(speaker, SPEAKER_BYTES, NULL),
		.colour = colour};
	if(style)
		memcpy(passage->style, style, sizeof passage->style);
	gFallback = 0;
	gNewPassage = 1;
	gDirty = 1;
}

void FullReader_Capture(const struct WaitTextOut* wait, const char* text, const char* speaker, int stopForInput,
	uint32_t colour, const int32_t* style)
{
	if(!wait || !wait->win || gWait == wait)
		return;
	gWait = wait;
	CapturePassage(wait->win, text, speaker, stopForInput, colour, style);
}

void FullReader_Reveal(const struct WaitTextOut* wait, const struct RichChar* glyphs)
{
	if(!wait || wait != gWait || gFallback || !gCount)
		return;
	Passage_t* passage = &gHistory[gCount - 1];
	if(passage->ready)
		return;
	size_t byte = 0, revealed = 0;
	for(const RichChar_t* glyph = glyphs; glyph && byte < gSourceCount; glyph = glyph->next)
	{
		if(glyph->kind == 2 || glyph->readingSourceEnd <= 0)
			continue;
		/* The native wait stores the next fade step after drawing this one. */
		uint16_t opacity = glyph->shown ? 256 : glyph->fadeStep > 1 && glyph->fadeSteps > 0 ?
			(uint16_t)((int64_t)(glyph->fadeStep - 1) * 256 / glyph->fadeSteps) : 0;
		while(byte < gSourceCount && gSourceEnds[byte] <= glyph->readingSourceEnd)
		{
			if(gSourceOpacity[byte] != opacity)
			{
				gSourceOpacity[byte] = opacity;
				gDirty = 1;
			}
			++byte;
		}
		if(opacity)
			revealed = byte;
	}
	if(gRevealStart + revealed > passage->revealed)
	{
		passage->revealed = gRevealStart + revealed;
		gDirty = 1;
	}
}

static void CompletePassage(void)
{
	if(gFallback || !gCount)
		return;
	Passage_t* passage = &gHistory[gCount - 1];
	size_t end = strlen(passage->text);
	if(passage->revealed != end || passage->ready != gStopForInput)
	{
		for(size_t i = 0; i < gSourceCount; ++i)
			gSourceOpacity[i] = 256;
		passage->ready = gStopForInput;
		passage->revealed = end;
		gDirty = 1;
	}
}

void FullReader_Ready(const struct WaitTextOut* wait)
{
	if(wait && wait == gWait)
		CompletePassage();
}

void FullReader_CaptureSkip(const Window_t* window, const char* text, uint32_t colour, const int32_t* style)
{
	if(!window || window->drawStyle || (!Reading_IsDialogue(window) && !FullReader_IsNativePage(window)))
		return;
	/* Sustained Skip uses the script's synchronous draw/present pair. Its
	 * authored wait still sets the cadence; publish the same complete text
	 * to the mobile compositor without introducing a dialogue wait. */
	gWait = NULL;
	CapturePassage(window, text, Reading_ReaderSpeaker(window), 1, colour, style);
	CompletePassage();
	if(!gFallback && getenv("BGI_PREVIEW_PRESENTATION"))
		fprintf(stderr, "reading: authored Skip passage at %u ms (%s)\n", GetTicks(),
			gAuthoredPage ? "scripted page" : FullReader_UsesPage() ? "reader" : "dialogue");
}

void FullReader_Cursor(const struct WaitTextOut* wait, int visible)
{
	if(wait && wait == gWait && !gFallback && (visible || gCursorVisible != visible))
	{
		gCursorVisible = visible;
		gDirty = 1;
		if(FullReader_UsesPage())
			Present_RequestFull();
	}
}

void FullReader_ClearWait(const struct WaitTextOut* wait)
{
	if(wait && wait == gWait)
	{
		FullReader_Cursor(wait, 0);
		gWait = NULL;
		gPageTurn = 0;
		gDirty = 1;
	}
}

void FullReader_SpeakerFace(const char* face, int bold)
{
	if(!face || !*face || (!strcmp(gSpeakerFace, face) && gSpeakerBold == bold))
		return;
	size_t length = BGI_MIN(strlen(face), sizeof gSpeakerFace - 1);
	memcpy(gSpeakerFace, face, length);
	gSpeakerFace[length] = '\0';
	gSpeakerBold = bold;
	gType = 0;
}

static int InitReaderFont(FontRaster_t* font, Bmp_t* glyph, const char* face, int type,
	int bold, int italic, int cache)
{
	return !FontRaster_Init(font, FontNames_Resolve(face), type, 0, bold, italic, cache) &&
		Bmp_Alloc(glyph, font->cellW, font->size, PM_ARGB32);
}

static int FontReady(int type)
{
	if(gBody && gType == type && gFontScale == gAaScale)
		return 1;
	if(!gFontFace[0])
		return 0;
	FreeFonts();
	gBody = FontRaster_New();
	gSpeaker = FontRaster_New();
	/* Reflowed text keeps the face's native width-to-height ratio. */
	if(!InitReaderFont(gBody, &gBodyGlyph, gFontFace, type, gNativeBold, gNativeItalic, 192) ||
		!InitReaderFont(gSpeaker, &gSpeakerGlyph, gSpeakerFace[0] ? gSpeakerFace : gFontFace,
			type + type / 7, 1, gSpeakerFace[0] ? 0 : gNativeItalic, 64))
	{
		FreeFonts();
		return 0;
	}
	gType = type;
	gFontScale = gAaScale;
	gDirty = gGlassDirty = 1;
	gAutoPages = 0;
	return 1;
}

/* FreeType and Core Text return pen advances at the oversampled size.
 * The same ASCII glyphs are measured throughout a reveal. Cache the values
 * for the current dialogue and speaker faces. */
static int LatinAdvance(FontRaster_t* font, const char* p, uint32_t code)
{
	if(font != gBody && font != gSpeaker)
		return OS_FontCharAdvance(font->os, p, 1);
	int* advance = &gLatinAdvances[font == gSpeaker][code - 0x20];
	if(!*advance)
		*advance = BGI_MAX(-1, OS_FontCharAdvance(font->os, p, 1));
	return *advance;
}

/* Preserve natural letter widths and leave room for the outlined ink.
 * An English word space in a system substitute gets at least the usual
 * half-em cell, so a narrow system space cannot disappear into the rim. */
static int Advance(FontRaster_t* font, const char* p, int length, uint32_t code, int ink, int rim)
{
	int latin = !gMobileJapanese && code >= 0x20 && code <= 0x7e;
	int pitch = !gNativeProportional && gNativeSize > 0 ? gNativePitch * font->size / gNativeSize : 0;
	int fixed = font->widthPct && !gNativeProportional;
	int width = TextIsWide(code, length) ? font->glyphW : font->glyphW / 2;
	int advance = latin ? LatinAdvance(font, p, code) :
		fixed ? width * gAaScale : OS_FontCharAdvance(font->os, p, length);
	if(latin && code == ' ')
	{
		int halfEm = (font->ssH + 1) / 2;
		if(advance <= 0)
			advance = halfEm;
		if(OS_FontIsSubstitute(font->os))
			return BGI_MAX(halfEm, advance + pitch * gAaScale);
	}
	if(advance <= 0)
		advance = width * gAaScale;
	advance = BGI_MAX(1, advance + pitch * gAaScale);
	if(latin && ink > 0)
		advance = BGI_MAX(advance, (ink + rim) * gAaScale);
	return advance;
}

static int EastAsian(uint32_t code, int length)
{
	return length > 1 && (!gTextUtf8 || code >= 0x2e80);
}

static int Opening(uint32_t code)
{
	switch(code)
	{
	case 0x8169: case 0x816b: case 0x816d: case 0x816f: case 0x8171: case 0x8173:
	case 0x8175: case 0x8177: case 0x8179: case 0x3008: case 0x300a: case 0x300c:
	case 0x300e: case 0x3010: case 0xff08: return 1;
	default: return 0;
	}
}

/* Find a legal soft break in measured glyph advances. Use a full encoded
 * character for a hard break when one word is wider than the reading area. */
static int InkRight(FontRaster_t* font, uint32_t code)
{
	if(code >= 0xff00u && code <= 0xffffu)
		return font->cellW;
	Glyph_t glyph;
	FontRaster_Glyph(font, &glyph, (int)code);
	return glyph.right + 1;
}

static int PixelPen(int pen)
{
	return (pen + gAaScale / 2) / gAaScale;
}

static int OutlineExtent(const FontRaster_t* font, const Passage_t* passage, int axis)
{
	return Layout_ShadowReserve(passage->style,
		Layout_Min1(Layout_Pct(font->size, passage->style[axis])));
}

static const char* MeasureLine(FontRaster_t* font, const char* from, int width, int rim, const char** next)
{
	const char* p = from;
	const char* inkEnd = from;
	const char* breakEnd = NULL;
	const char* afterBreak = NULL;
	int used = 0;
	int canBreak = 0;
	while(*p && *p != '\n')
	{
		uint32_t code;
		int length = TextGetChar(&code, p);
		if(length <= 0)
			break;
		int blank = Blank(code);
		if((blank || (canBreak && !IsKinsokuChar(code))) && p > from)
		{
			breakEnd = inkEnd;
			afterBreak = p;
		}
		int ink = blank ? 0 : InkRight(font, code);
		int advance = Advance(font, p, length, code, ink, rim);
		int overhang = ink ? PixelPen(used) + ink + rim : 0;
		if(p > from && (used + advance > width * gAaScale || overhang > width))
		{
			if(!breakEnd || breakEnd <= from)
			{
				breakEnd = inkEnd > from ? inkEnd : p;
				afterBreak = p;
			}
			while(*afterBreak && *afterBreak != '\n')
			{
				uint32_t space;
				int count = TextGetChar(&space, afterBreak);
				if(count <= 0 || !Blank(space))
					break;
				afterBreak += count;
			}
			*next = *afterBreak == '\n' ? afterBreak + 1 : afterBreak;
			return breakEnd;
		}
		p += length;
		used += advance;
		if(!blank)
			inkEnd = p;
		canBreak = EastAsian(code, length) && !Opening(code);
	}
	*next = *p == '\n' ? p + 1 : p;
	return inkEnd;
}

/* A reveal repaints the same line breaks. Passage edits and font changes
 * invalidate the cache, while the available width is part of the key. */
static const char* LineEnd(FontRaster_t* font, const char* from, int width, int rim, const char** next)
{
	if(font != gBody && font != gSpeaker)
		return MeasureLine(font, from, width, rim, next);
	size_t index = (((uintptr_t)from >> 2) + ((uintptr_t)font >> 5) + (unsigned)width) % WRAP_CACHE_SIZE;
	if(gWrap[index].start != from || gWrap[index].font != font || gWrap[index].width != width ||
		gWrap[index].rim != rim)
	{
		gWrap[index].start = from;
		gWrap[index].font = font;
		gWrap[index].width = width;
		gWrap[index].rim = rim;
		gWrap[index].end = MeasureLine(font, from, width, rim, &gWrap[index].next);
	}
	*next = gWrap[index].next;
	return gWrap[index].end;
}

static int PaintLine(Bmp_t* out, FontRaster_t* font, Bmp_t* scratch, const ReaderLayout_t* layout,
	const char* from, const char* end, const char* visible, int y, const Passage_t* passage, int level)
{
	const int32_t* style = passage->style;
	uint32_t colour = passage->colour;
	int edgeX = Layout_Min1(Layout_Pct(font->size, style[1]));
	int edgeY = Layout_Min1(Layout_Pct(font->size, style[2]));
	int rimX = Layout_ShadowReserve(style, edgeX);
	int rimY = Layout_ShadowReserve(style, edgeY);
	int pen = layout->left * gAaScale;
	int inkRight = layout->left;
	for(const char* p = from; p < end && p < visible; )
	{
		uint32_t code;
		int length = TextGetChar(&code, p);
		if(length <= 0)
			break;
		int blank = Blank(code);
		int ink = blank ? 0 : InkRight(font, code);
		int advance = Advance(font, p, length, code, ink, rimX);
		int opacity = 256;
		if(font == gBody && gWait && passage == &gHistory[gCount - 1] && !passage->ready)
		{
			size_t byte = (size_t)(p - passage->text);
			if(byte >= gRevealStart && byte - gRevealStart < gSourceCount)
				opacity = gSourceOpacity[byte - gRevealStart];
		}
		if(opacity && !blank)
		{
			Glyph_t glyph;
			Text_PaintGlyph(scratch, &glyph, (int)code, font, colour);
			int origin = PixelPen(pen);
			int cell = BGI_MIN(layout->right - origin - rimX,
				BGI_MAX(glyph.right + 1, (advance + gAaScale - 1) / gAaScale));
			if(cell > 0)
			{
				Bmp_t styled;
				Layout_GlyphBitmap(&styled, cell + rimX, font->size + rimY, scratch, &glyph,
					(int)code, font, style, edgeX, edgeY, 0, 0);
				Bmp_Blit(out, origin, y, &styled, 1, 256 - (256 - level) * opacity / 256);
				Bmp_Free(&styled);
				inkRight = BGI_MAX(inkRight, origin + BGI_MIN(cell, glyph.right + 1) + rimX);
			}
		}
		pen += advance;
		p += length;
	}
	return inkRight;
}

int FullReader_PaintName(Bmp_t* out, const char* text, const char* face, int size, int bold,
	int x, int y, uint32_t colour, const int32_t style[5], Rect_t* bounds)
{
	if(!face || !text || !*text)
		return 0;
	FontRaster_t* font = FontRaster_New();
	Bmp_t scratch = {0};
	int drawn = 0;
	if(InitReaderFont(font, &scratch, face, size, bold, 0, 64))
	{
		Passage_t ink = {.colour = colour, .ready = 1};
		memcpy(ink.style, style, sizeof ink.style);
		int height = font->size + OutlineExtent(font, &ink, 2);
		if(y + height <= out->h)
		{
			ReaderLayout_t layout = {x, out->w - x, y, y + height, height, 0, 0, 0};
			const char* next;
			const char* end = MeasureLine(font, text, layout.right - x, OutlineExtent(font, &ink, 1), &next);
			int right = PaintLine(out, font, &scratch, &layout, text, end, end, y, &ink, 0);
			if(right > x)
			{
				/* Keep the complete line box. A descender must not change
				 * the scale or baseline when the header is projected. */
				*bounds = (Rect_t){x, y, right - 1, y + height - 1};
				drawn = 1;
			}
		}
	}
	Bmp_Free(&scratch);
	FontRaster_Delete(font);
	return drawn;
}

static int FindPassage(uint32_t id)
{
	for(int index = 0; index < gCount; ++index)
		if(gHistory[index].id == id)
			return index;
	return -1;
}

static int MarkGap(int type)
{
	return BGI_MAX(2, type / 10);
}

static int MarkWidth(const Window_t* window, int type, int steam)
{
	if(!window)
		return 0;
	int native = BGI_MAX(1, window->fontSize);
	int source = gTextItems && gTextItemCount > 0 ? gTextItems[0].w : 0;
	if(!source && window->item[0].advance)
		source = window->item[0].bmp.w;
	int rim = steam ? 2 * BGI_MAX(1, (type + native / 2) / native) : 0;
	return source ? BGI_MAX(1, source * type / native) + rim + MarkGap(type) : 0;
}

static Cursor_t LayoutPassages(const ReaderLayout_t* layout, Cursor_t start, const Passage_t* passages,
	int count, Bmp_t* out, FontRaster_t* body, Bmp_t* bodyGlyph, FontRaster_t* name, Bmp_t* nameGlyph,
	int level, ReaderLineEnd_t* last)
{
	int index = 0;
	while(index < count && passages[index].id != start.id)
		++index;
	int y = layout->top;
	int haveBody = 0;
	for(; index < count; ++index)
	{
		const Passage_t* passage = &passages[index];
		const char* first = passage->text + (passage->id == start.id ? start.offset : 0);
		const char* visible = passage->text + passage->revealed;
		int bodyHeight = body->size + OutlineExtent(body, passage, 2);
		int pitch = BGI_MAX(layout->pitch, bodyHeight);
		int width = layout->right - layout->left;
		int rim = OutlineExtent(body, passage, 1);
		int speakerHeight = name->size + OutlineExtent(name, passage, 2);
		const char* speaker = passage->speaker;
		int named = speaker && *speaker;
		if(haveBody)
			y += layout->paragraphGap;
		if(y + bodyHeight + (named ? speakerHeight + layout->speakerGap : 0) > layout->bottom)
		{
			if(haveBody || y + bodyHeight > layout->bottom)
				return (Cursor_t){passage->id, (size_t)(first - passage->text)};
			/* In a one-line custom frame, keep the passage advancing. */
			named = 0;
		}
		if(named)
		{
			const char* next;
			int speakerRim = OutlineExtent(name, passage, 1);
			const char* end = LineEnd(name, speaker, width, speakerRim, &next);
			if(last && (visible > first || passage->ready))
			{
				int margin = BGI_MAX(4, name->size / 5);
				if(layout->left >= margin)
				{
					/* A short rule marks the name without taking width
					 * from either the name or the dialogue. */
					uint32_t ink[2] = {0xc0445369u, 0xc0445369u};
					Bmp_t rule = {(uint8_t*)ink, sizeof ink, 2, 1, PM_ARGB32, 4};
					for(int line = name->size / 4; line < name->size * 3 / 4; ++line)
						Bmp_Blit(out, layout->left - margin, y + line, &rule, 1, level);
				}
				PaintLine(out, name, nameGlyph, layout, speaker, end, end, y, passage, level);
			}
			y += speakerHeight + layout->speakerGap;
		}
		for(const char* p = first; *p; )
		{
			if(y + bodyHeight > layout->bottom)
				return (Cursor_t){passage->id, (size_t)(p - passage->text)};
			const char* next;
			const char* end = LineEnd(body, p, width, rim, &next);
			if(layout->marker && (!*next || y + pitch + bodyHeight > layout->bottom))
				end = LineEnd(body, p, BGI_MAX(1, width - layout->marker), rim, &next);
			if(last && visible > p)
			{
				int right = PaintLine(out, body, bodyGlyph, layout, p, end, visible, y, passage, level);
				if(right > layout->left)
					*last = (ReaderLineEnd_t){right, y};
			}
			if(next <= p)
				break;
			y += pitch;
			p = next;
			haveBody = 1;
		}
	}
	return (Cursor_t){0, 0};
}

static Cursor_t LayoutPage(const ReaderLayout_t* layout, Cursor_t start, ReaderLineEnd_t* last)
{
	return LayoutPassages(layout, start, gHistory, gCount, &gReader,
		gBody, &gBodyGlyph, gSpeaker, &gSpeakerGlyph, gTextLevel, last);
}

static int GlyphInkBottom(int code)
{
	Glyph_t glyph;
	FontRaster_Glyph(gBody, &glyph, code);
	for(int y = gBody->size - 1; y >= 0; --y)
		for(int x = glyph.left; x <= glyph.right; ++x)
			if(glyph.pixels[y * gBody->cellW + x] > 64)
				return y;
	return gBody->size - 1;
}

static void PaintAdvance(Bmp_t* out, const Window_t* window, const ReaderLayout_t* layout,
	ReaderLineEnd_t last, int steam, int textLevel)
{
	const WinItem_t* item = &window->item[0];
	const Bmp_t* marker = &item->bmp;
	if(last.x <= layout->left || !item->advance || !item->enabled || item->level >= 256 ||
		!marker->pixels || marker->mode != PM_ARGB32)
		return;
	int ratio = gType, native = BGI_MAX(1, window->fontSize);
	int level = 256 - (256 - item->level) * (256 - textLevel) / 256;
	int x = last.x + MarkGap(gType);
	if(steam)
	{
		/* The authored mark is an outlined rectangle. Measure the original
		 * dark stroke and rasterize its two edges at the output size. */
		Rect_t stroke = {marker->w, marker->h, -1, -1};
		for(int y = 0; y < marker->h; ++y)
			for(int px = 0; px < marker->w; ++px)
			{
				uint32_t pixel = ((const uint32_t*)(marker->pixels + y * marker->pitch))[px];
				if((pixel >> 24) >= 96 && (pixel & 0xffffffu) < 0x606060u)
				{
					stroke.l = BGI_MIN(stroke.l, px);
					stroke.r = BGI_MAX(stroke.r, px);
					stroke.t = BGI_MIN(stroke.t, y);
					stroke.b = y;
				}
			}
		if(stroke.r < stroke.l)
			return;
		int baseline = GlyphInkBottom('_');
		int w = BGI_MAX(1, (stroke.r - stroke.l + 1) * ratio / native);
		int h = BGI_MAX(1, (stroke.b - stroke.t + 1) * ratio / native);
		int edge = BGI_MAX(1, (ratio + native / 2) / native);
		Bmp_t ink;
		if(!Bmp_Alloc(&ink, w + 2 * edge, h + 2 * edge, PM_ARGB32))
			return;
		Bmp_Fill(&ink, NULL, 0xffffffffu);
		Bmp_Fill(&ink, &(Rect_t){edge, edge, edge + w - 1, edge + h - 1},
			0xff000000u);
		int y = last.y + baseline - h + 1 - edge;
		if(x + ink.w <= layout->right && ink.h <= layout->bottom - layout->top)
			Bmp_Blit(out, x, BGI_MAX(layout->top, BGI_MIN(layout->bottom - ink.h, y)), &ink, 1, level);
		Bmp_Free(&ink);
		return;
	}
	int w = BGI_MAX(1, marker->w * ratio / native);
	if(x + w > layout->right)
		return;
	int h = BGI_MAX(1, marker->h * w / marker->w);
	if(gAdvance.w != w || gAdvance.h != h)
		Bmp_Free(&gAdvance);
	if(!gAdvance.pixels && !Bmp_Alloc(&gAdvance, w, h, PM_ARGB32))
		return;
	Blit_Scale(&gAdvance, marker, (w << 16) / marker->w, (h << 16) / marker->h);
	int tip = h - 1;
	while(tip > 0)
	{
		const uint32_t* row = (const uint32_t*)(gAdvance.pixels + tip * gAdvance.pitch);
		int x = 0;
		while(x < w && (row[x] >> 24) < 96)
			++x;
		if(x < w)
			break;
		--tip;
	}
	if(h <= layout->bottom - layout->top)
	{
		int y = last.y + GlyphInkBottom('H') - tip;
		Bmp_Blit(out, x, BGI_MAX(layout->top, BGI_MIN(layout->bottom - h, y)), &gAdvance, 1, level);
	}
}

int FullReader_HasDialogue(const Window_t* window)
{
	return !gFallback && gCount && window == gPassageWindow && window->textVisible;
}

int FullReader_DialogueSpeaker(const Window_t* window, int authoredSpeaker)
{
	return FullReader_HasDialogue(window) ? gPassageHasSpeaker : authoredSpeaker;
}

int FullReader_DialogueSpeakerInk(const Window_t* window, Bmp_t* ink, int* top, ReadingSpeaker_t* speaker)
{
	if(!FullReader_HasDialogue(window) || !gPassageSpeakerInk.pixels)
		return 0;
	*ink = gPassageSpeakerInk;
	*top = gPassageSpeakerTop;
	*speaker = gPassageSpeaker;
	return 1;
}

/* Wrap at the authored advances, and fit as many complete lines as the
 * mobile text rectangle can hold. Return the next page's byte offset. */
static size_t DialoguePage(const ReaderLayout_t* layout, const Passage_t* passage, size_t start,
	Bmp_t* out, FontRaster_t* font, Bmp_t* glyph, int level, ReaderLineEnd_t* last)
{
	const char* visible = passage->text + passage->revealed;
	const char* p = passage->text + start;
	int width = layout->right - layout->left;
	int height = font->size + OutlineExtent(font, passage, 2);
	int pitch = BGI_MAX(height, layout->pitch);
	int rim = OutlineExtent(font, passage, 1);
	for(int y = layout->top; *p && y + height <= layout->bottom; y += pitch)
	{
		const char* next;
		const char* end = LineEnd(font, p, width, rim, &next);
		if(layout->marker && (!*next || y + pitch + height > layout->bottom))
			end = LineEnd(font, p, BGI_MAX(1, width - layout->marker), rim, &next);
		if(out && p < visible)
		{
			int right = PaintLine(out, font, glyph, layout, p, end, visible, y, passage, level);
			if(right > layout->left)
				*last = (ReaderLineEnd_t){right, y};
		}
		if(next <= p)
			return 0;
		p = next;
	}
	return *p && p > passage->text + start ? (size_t)(p - passage->text) : 0;
}

int FullReader_DrawDialogue(const Window_t* window, Bmp_t* out, MobileViewport_t text, int type, int steam, int preview)
{
	if(!FullReader_HasDialogue(window))
		return 0;
	if(gDialogueCleared)
		return 1;
	if(text.width <= 0 || text.height < type || type < 4 || !FontReady(type))
		return 0;

	const Passage_t* passage = &gHistory[gCount - 1];
	ReadingPrefs_t prefs = Reading_GetPrefs();
	int spacing = window->spacing + (prefs.lineSpacing == 0 ? -14 : prefs.lineSpacing == 2 ? 20 : 0);
	int linePitch = type + Font_Percent(type, BGI_MAX(0, spacing));
	ReaderLayout_t layout = {text.x, text.x + text.width, text.y, text.y + text.height, linePitch, 0, 0,
		gStopForInput ? MarkWidth(window, type, steam) : 0};
	ReaderLineEnd_t last = {0};
	size_t next = DialoguePage(&layout, passage, gDialoguePage, out, gBody, &gBodyGlyph, window->textLevel, &last);
	if(passage->ready)
		PaintAdvance(out, window, &layout, last, steam, window->textLevel);
	if(!preview)
	{
		gDialogueLayout = layout;
		gDialogueNext = next;
		gPageTurn = 0;
	}
	return 1;
}

MobileViewport_t FullReader_PaperBounds(int steam)
{
	return steam ? (MobileViewport_t){48, 40, 1184, 816} : (MobileViewport_t){70, 70, 1141, 826};
}

static int ReaderPaper(const Window_t* window, Bmp_t* paper, int steam)
{
	/* msgwndctrl._bp passes the original full-page graphic as bitmap 1026.
	 * Both editions keep the art in this slot even during normal dialogue. */
	if(gGfxBmpMgr && BmpMgr_GetInfo(gGfxBmpMgr, paper, 1026) &&
		paper->w == 1280 && paper->h == 960 && paper->mode == PM_ARGB32)
	{
		MobileViewport_t bounds = FullReader_PaperBounds(steam);
		Bmp_Crop(paper, &(Rect_t){bounds.x, bounds.y, bounds.x + bounds.width - 1, bounds.y + bounds.height - 1});
		return 1;
	}
	if(window && FullReader_IsNativePage(window) && window->frameVisible &&
		window->frame.pixels && window->frame.mode == PM_ARGB32)
	{
		*paper = window->frame;
		return 2;
	}
	return 0;
}

static int PaperOpacity(const Window_t* window)
{
	if(!window)
		return 174;
	if(!window->frameVisible || !window->frame.pixels || window->frame.mode != PM_ARGB32)
		return 0;
	const Bmp_t* frame = &window->frame;
	return frame->pixels[(frame->h / 2) * frame->pitch + (frame->w / 2) * 4 + 3];
}

static int PaperCoordinate(int position, const int source[4], const int target[4])
{
	int section = position < target[1] ? 0 : position < target[2] ? 1 : 2;
	int span = target[section + 1] - target[section];
	int samples = source[section + 1] - source[section];
	int center = (position - target[section]) * 2 + 1;
	return BGI_MAX(0, BGI_MIN((source[3] - 1) * 256,
		source[section] * 256 + (int)((int64_t)center * samples * 128 / span) - 128));
}

static void PaintGlass(Bmp_t* glass, const Bmp_t* paper, int opacity, int tint, int bottomVisible)
{
	/* Extend the undetailed center of the original plate. The same scale
	 * applies to the rim and the lower-right feather or crown. */
	int scale = BGI_MIN(glass->w * 1024 / paper->w, glass->h * 1024 / paper->h);
	const int srcX[] = {0, paper->w / 9, paper->w * 5 / 12, paper->w};
	const int srcY[] = {0, paper->h / 9, paper->h * 3 / 8, paper->h};
	const int dstX[] = {0, srcX[1] * scale / 1024,
		glass->w - (paper->w - srcX[2]) * scale / 1024, glass->w};
	const int dstY[] = {0, srcY[1] * scale / 1024,
		glass->h - (paper->h - srcY[2]) * scale / 1024, glass->h};
	/* Sample across slice boundaries using the intact texture. Clamping
	 * each slice would turn the shared edges into visible lines. */
	int* columns = BGI_Alloc((size_t)glass->w * sizeof *columns);
	for(int x = 0; x < glass->w; ++x)
		columns[x] = PaperCoordinate(x, srcX, dstX);
	for(int y = 0; y < glass->h; ++y)
	{
		int sy = PaperCoordinate(y, srcY, dstY);
		const uint8_t* top = paper->pixels + (sy >> 8) * paper->pitch;
		const uint8_t* bottom = paper->pixels + BGI_MIN((sy >> 8) + 1, paper->h - 1) * paper->pitch;
		int fy = sy & 255;
		uint8_t* out = glass->pixels + y * glass->pitch;
		for(int x = 0; x < glass->w; ++x)
		{
			int sx = columns[x];
			int left = (sx >> 8) * 4;
			int right = BGI_MIN((sx >> 8) + 1, paper->w - 1) * 4;
			int fx = sx & 255;
			for(int c = 0; c < 4; ++c)
			{
				int upper = top[left + c] * (256 - fx) + top[right + c] * fx;
				int lower = bottom[left + c] * (256 - fx) + bottom[right + c] * fx;
				out[x * 4 + c] = (upper * (256 - fy) + lower * fy + 32768) >> 16;
			}
		}
	}
	BGI_Free(columns);
	int strength = tint - READING_TINT_DEFAULT;
	if(strength)
		Blit_TintKeepAlpha(glass, glass, strength > 0 ? 0x162f43 : 0xf1f5f9,
			abs(strength) * (strength > 0 ? 41 : 18));
	int bottomFade = bottomVisible ? BGI_MAX(2, BGI_MIN(glass->h / 20, 24 * scale / 1024)) : 0;
	for(int y = 0; y < glass->h; ++y)
	{
		int coverage = opacity;
		if(y >= glass->h - bottomFade)
		{
			int t = (glass->h - 1 - y) * 256 / bottomFade;
			coverage = (int)((int64_t)opacity * t * t * (768 - 2 * t) / (256 * 256 * 256));
		}
		uint32_t* row = (uint32_t*)(glass->pixels + y * glass->pitch);
		for(int x = 0; x < glass->w; ++x)
			row[x] = (row[x] & 0xffffffu) | (((row[x] >> 24) * coverage / 255u) << 24);
	}
}

int FullReader_UsesAuthoredText(const Window_t* window)
{
	return gFallback || gFontsUnavailable || gReaderTextMissing || !gCount || gPassageWindow != window;
}

static int ReaderType(int width, int height, ReadingPrefs_t prefs)
{
	int textDelta = prefs.textSize == READING_TEXT_SMALL ? -2 :
		prefs.textSize == READING_TEXT_LARGE ? 3 : 0;
	return BGI_MAX(13, BGI_MIN(48, BGI_MIN(width, height) / 16 + textDelta));
}

static ReaderLayout_t ReaderTextLayout(int width, int height, int type, int spacing, MobileViewport_t text,
	int bodyHeight, int speakerHeight, int marker)
{
	int inset = BGI_MAX(type, BGI_MIN(width / 15, 54));
	inset = BGI_MIN(inset, BGI_MAX(0, (text.width - type - marker) / 2));
	int top = BGI_MAX(type * 2 / 3, BGI_MIN(height / 22, 44));
	top = BGI_MIN(top, BGI_MAX(0, (text.height - bodyHeight - speakerHeight) / 2));
	return (ReaderLayout_t){text.x + inset, text.x + text.width - inset, text.y + top, text.y + text.height - top,
		type + BGI_MAX(1, type * (spacing == 0 ? 2 : spacing == 2 ? 5 : 3) / 10),
		BGI_MAX(2, type / 3), BGI_MAX(2, type / 2), marker};
}

static const MobileLabel_t sampleName = {"Yuki", "由岐"};
static const MobileLabel_t sampleLine = {
	"The wind was stronger on the roof than it had been downstairs. I leaned against the railing and watched the clouds drift to the far side of the city.",
	"屋上は下の階よりも風が強かった。私は手すりにもたれかかり、雲が街の向こうへ流れていくのを眺めた。"};
static const MobileLabel_t sampleParagraph = {
	"When the light came back, the windows across the street caught it all at once. For a moment, I forgot what I had come up here to say.",
	"日が差すと、通りの向こうの窓が一斉に輝いた。何を言いに来たのか、一瞬だけ忘れてしまった。"};

static Passage_t SamplePassage(uint32_t id, const char* text, const char* name)
{
	return (Passage_t){.id = id, .text = (char*)text, .speaker = (char*)name,
		.revealed = strlen(text), .ready = 1, .colour = 0x09090au, .style = {2, 1, 1, 0xe5e5e5u, 256}};
}

void FullReader_PaintSampleDialogue(Bmp_t* out, MobileViewport_t text, int type, int speakerTop,
	int speakerType, int linePitch)
{
	if(type < 4 || speakerType < 4 || text.width < type || text.height < type)
		return;
	char textBuffer[320], nameBuffer[32];
	Passage_t passage = SamplePassage(1, MobileLabel_Text(sampleLine, textBuffer, sizeof textBuffer),
		MobileLabel_Text(sampleName, nameBuffer, sizeof nameBuffer));
	FontRaster_t* body = FontRaster_New();
	FontRaster_t* name = FontRaster_New();
	Bmp_t bodyGlyph = {0}, nameGlyph = {0};
	ReaderLayout_t layout = {text.x, text.x + text.width, text.y, text.y + text.height, linePitch, 0, 0, 0};
	if(InitReaderFont(name, &nameGlyph, "MS Gothic", speakerType, 1, 0, 64) &&
		speakerTop + speakerType + OutlineExtent(name, &passage, 2) <= layout.top)
	{
		const char* next;
		const char* end = LineEnd(name, passage.speaker, text.width, OutlineExtent(name, &passage, 1), &next);
		PaintLine(out, name, &nameGlyph, &layout, passage.speaker, end, end, speakerTop, &passage, 0);
	}
	if(InitReaderFont(body, &bodyGlyph, "MS Gothic", type, 1, 0, 192))
		DialoguePage(&layout, &passage, 0, out, body, &bodyGlyph, 0, &(ReaderLineEnd_t){0});
	Bmp_Free(&bodyGlyph);
	Bmp_Free(&nameGlyph);
	FontRaster_Delete(body);
	FontRaster_Delete(name);
}

void FullReader_PaintSample(Bmp_t* out, const Bmp_t* artwork, MobileViewport_t text, int steam,
	int bottomVisible, int live, ReadingPrefs_t prefs)
{
	Bmp_t paper;
	int opacity = PaperOpacity(NULL);
	if(!live || !ReaderPaper(NULL, &paper, steam))
	{
		const MobileViewport_t crop = FullReader_PaperBounds(steam);
		if(!artwork->pixels || artwork->w < crop.x + crop.width || artwork->h < crop.y + crop.height)
			return;
		paper = *artwork;
		Bmp_Crop(&paper, &(Rect_t){crop.x, crop.y, crop.x + crop.width - 1, crop.y + crop.height - 1});
	}
	else if(gGlass.pixels)
		opacity = gPaperOpacity;
	PaintGlass(out, &paper, opacity, BGI_MIN((int)prefs.fullPageTint, READING_VISUAL_STEPS - 1), bottomVisible);
	if(live && (gFallback || !gCount || !gFontFace[0] || (gAuthoredPage && gDialogueCleared)))
		return;

	char bodyBuffer[320], nameBuffer[32], paragraphBuffer[320];
	Passage_t samples[] = {
		SamplePassage(1, MobileLabel_Text(sampleLine, bodyBuffer, sizeof bodyBuffer),
			MobileLabel_Text(sampleName, nameBuffer, sizeof nameBuffer)),
		SamplePassage(2, MobileLabel_Text(sampleParagraph, paragraphBuffer, sizeof paragraphBuffer), NULL)
	};
	const Passage_t* passages = live ? gHistory : samples;
	int count = live ? gCount : (int)BGI_COUNTOF(samples);
	const Passage_t* newest = &passages[count - 1];
	const char* bodyFace = live ? gFontFace : "MS Gothic";
	int separateName = live && gSpeakerFace[0];
	const char* nameFace = separateName ? gSpeakerFace : bodyFace;
	int bold = !live || gNativeBold;
	int italic = live && gNativeItalic;
	int type = ReaderType(out->w, out->h, prefs);
	FontRaster_t* body = FontRaster_New();
	FontRaster_t* name = FontRaster_New();
	Bmp_t bodyGlyph = {0}, nameGlyph = {0};
	if(InitReaderFont(body, &bodyGlyph, bodyFace, type, bold, italic, 192) &&
		InitReaderFont(name, &nameGlyph, nameFace, type + type / 7, 1, !separateName && italic, 64))
	{
		int bodyHeight = body->size + OutlineExtent(body, newest, 2);
		int nameHeight = newest->speaker && *newest->speaker ?
			name->size + OutlineExtent(name, newest, 2) + BGI_MAX(2, type / 3) : 0;
		ReaderLayout_t layout = ReaderTextLayout(out->w, out->h, type, prefs.lineSpacing,
			text, bodyHeight, nameHeight, 0);
		Cursor_t cursor = {live ? newest->id : samples[0].id, 0};
		if(live && FullReader_UsesPage() && FindPassage(gPage.id) >= 0)
			cursor = gPage;
		if(layout.right > layout.left && layout.bottom - layout.top >= bodyHeight)
			LayoutPassages(&layout, cursor, passages, count, out, body, &bodyGlyph,
				name, &nameGlyph, 0, &(ReaderLineEnd_t){0});
	}
	Bmp_Free(&bodyGlyph);
	Bmp_Free(&nameGlyph);
	FontRaster_Delete(body);
	FontRaster_Delete(name);
}

void FullReader_Update(uint32_t now)
{
	if(gReaderHandoff && (int32_t)(now - gReaderHandoff) >= 0)
	{
		gReaderHandoff = 0;
		gDirty = 1;
		Present_RequestFull();
	}
}

const Bmp_t* FullReader_Render(const Window_t* window, int width, int height, int steam, int textLevel,
	MobileViewport_t text, int bottomVisible)
{
	ReadingPrefs_t prefs = Reading_GetPrefs();
	if(!window)
		return NULL;
	int authored = FullReader_IsNativePage(window);
	if((!prefs.readerMode && !authored) || width <= 0 || height <= 0)
		return NULL;
	Bmp_t paper;
	int source = ReaderPaper(window, &paper, steam);
	if(!source)
		return NULL;
	int opacity = PaperOpacity(window);
	if(source == 2)
		opacity = 255;

	int type = ReaderType(width, height, prefs);
	int fontsUnavailable = !gFallback && gCount > 0 && !FontReady(type);
	int marker = MarkWidth(window, type, steam);
	if(text.width < type + marker)
		marker = 0;
	int bodyHeight = type, speakerHeight = 0;
	if(!gFallback && !fontsUnavailable && gCount)
	{
		const Passage_t* newest = &gHistory[gCount - 1];
		bodyHeight = gBody->size + OutlineExtent(gBody, newest, 2);
		if(newest->speaker && *newest->speaker)
			speakerHeight = gSpeaker->size + OutlineExtent(gSpeaker, newest, 2) + BGI_MAX(2, type / 3);
	}
	ReaderLayout_t layout = ReaderTextLayout(width, height, type, prefs.lineSpacing, text,
		bodyHeight, speakerHeight, marker);
	int noTextArea = layout.right <= layout.left || layout.bottom - layout.top < bodyHeight;
	int nextVisible = gNewPassage && gCount && (gHistory[gCount - 1].revealed || gHistory[gCount - 1].ready);
	if(nextVisible || gPassageWindow != window)
		gReaderHandoff = 0;
	int handingOff = gReaderHandoff != 0;
	if(textLevel >= 256 && !gWait)
		gFreshPage = 1;
	if(handingOff && textLevel > gTextLevel)
		textLevel = gTextLevel;
	int readable = !gFallback && !fontsUnavailable && !noTextArea && gCount > 0 &&
		gPassageWindow == window && (!authored || !gDialogueCleared || handingOff);
	if(gReader.w != width || gReader.h != height || !gReader.pixels || !gGlass.pixels)
	{
		Bmp_Free(&gReader);
		Bmp_Free(&gGlass);
		if(!Bmp_Alloc(&gReader, width, height, PM_ARGB32) ||
			!Bmp_Alloc(&gGlass, width, height, PM_ARGB32))
			return NULL;
		gDirty = gGlassDirty = 1;
		gAutoPages = 0;
	}
	int tint = BGI_MIN((int)prefs.fullPageTint, READING_VISUAL_STEPS - 1);
	int mode = authored ? 2 : 1;
	if(gTint != tint || gSpacing != prefs.lineSpacing || gSteam != steam || gMode != mode ||
		gPaperOpacity != opacity || gPaperBottomVisible != bottomVisible)
	{
		gTint = tint;
		gSpacing = prefs.lineSpacing;
		gSteam = steam;
		gMode = mode;
		gPaperOpacity = opacity;
		gPaperBottomVisible = bottomVisible;
		gDirty = gGlassDirty = 1;
		gAutoPages = 0;
	}
	if(window)
	{
		gFontsUnavailable = fontsUnavailable;
		gReaderTextMissing = noTextArea;
		if(memcmp(&gLayout, &layout, sizeof layout))
		{
			gDirty = 1;
			gAutoPages = 0;
			gLayout = layout;
		}
	}
	if(gTextLevel != textLevel)
	{
		gTextLevel = textLevel;
		gDirty = 1;
	}
	if(!gDirty)
		return &gReader;

	if(gGlassDirty)
	{
		PaintGlass(&gGlass, &paper, opacity, tint, bottomVisible);
		gGlassDirty = 0;
	}
	Bmp_CopyRect(&gReader, &gGlass);
	if(!readable)
	{
		if(window)
			gNext = (Cursor_t){0, 0};
		gDirty = !window;
		return &gReader;
	}
	Passage_t* newest = &gHistory[gCount - 1];
	Cursor_t first = {newest->id, 0};
	Cursor_t page = FindPassage(gPage.id) < 0 ? first : gPage;
	if(nextVisible)
	{
		/* Keep the old page until the incoming passage actually starts typing. */
		if(gFreshPage || LayoutPage(&layout, page, NULL).id)
			page = first;
		gNewPassage = gFreshPage = 0;
	}
	ReaderLineEnd_t last = {0};
	Cursor_t next = LayoutPage(&layout, page, &last);
	if(window)
	{
		gPage = page;
		gNext = next;
		if(gWait && gStopForInput && newest->ready && gTextLevel < 256 && gCursorVisible)
			PaintAdvance(&gReader, window, &layout, last, steam, gTextLevel);
		gPageTurn = 0;
	}
	gDirty = 0;
	return &gReader;
}

static void TurnPage(void)
{
	if(FullReader_UsesPage())
	{
		gPage = gNext;
		gNext = (Cursor_t){0, 0};
	}
	else
	{
		gDialoguePage = gDialogueNext;
		gDialogueNext = 0;
		if(getenv("BGI_PREVIEW_PRESENTATION"))
			fprintf(stderr, "reading: %s dialogue continued at byte=%zu\n",
				SettingsPanel_InPortrait() ? "portrait" : "landscape", gDialoguePage);
	}
	gDirty = gPageTurn = 1;
	Present_RequestFull();
}

void FullReader_AutoProgress(const struct WaitTextOut* wait, int elapsed, int duration)
{
	int reader = FullReader_UsesPage();
	if(!FullReader_OwnsAdvance(wait) || !gCount || gPageTurn || !(reader ? gNext.id : gDialogueNext) ||
		!gHistory[gCount - 1].ready)
		return;
	if(duration <= 0 || elapsed < 0)
	{
		gAutoPages = 0;
		return;
	}
	if(!gAutoPages || gAutoDuration != duration || elapsed < gAutoLast)
	{
		gAutoStart = elapsed;
		gAutoDuration = duration;
		gAutoPage = 0;
		gAutoPages = 1;
		if(reader)
		{
			for(Cursor_t page = gNext; page.id; )
			{
				Cursor_t next = LayoutPage(&gLayout, page, NULL);
				if(next.id == page.id && next.offset == page.offset)
					break;
				++gAutoPages;
				page = next;
			}
		}
		else
			for(size_t page = gDialogueNext; page; ++gAutoPages)
				page = DialoguePage(&gDialogueLayout, &gHistory[gCount - 1], page, NULL, gBody, &gBodyGlyph, 0, NULL);
	}
	gAutoLast = elapsed;
	int available = duration - gAutoStart;
	if(available > 0 && (int64_t)(elapsed - gAutoStart) * gAutoPages >= (int64_t)available * (gAutoPage + 1))
	{
		++gAutoPage;
		TurnPage();
	}
}

int FullReader_OwnsAdvance(const struct WaitTextOut* wait)
{
	if(!wait || wait != gWait || gFallback || !gStopForInput)
		return 0;
	if(FullReader_UsesPage())
		return !gFontsUnavailable && !gReaderTextMissing;
	return gMobileReading && !gDialogueCleared && FullReader_HasDialogue(wait->win);
}

int FullReader_PresentSkip(struct WaitTextOut* wait, uint32_t now)
{
	Window_t* window = wait->win;
	DispObj_t* object = &window->obj;
	if(!gDisplayEnabled || !Present_IsAllowed() || !gWindowsShown || gWindowsLevel >= 256 ||
		!window->textVisible || window->textLevel >= 256 || !object->vt->isVisible(object))
		return 0;
	if(wait->skipPresentUntil && (int32_t)(now - wait->skipPresentUntil) < 0)
		return 1;
	if(wait->skipPresentUntil)
	{
		int more = FullReader_UsesPage() ? gNext.id != 0 : gDialogueNext != 0;
		if(!FullReader_OwnsAdvance(wait) || !more)
			return 0;
		TurnPage();
	}
	/* PresentFrame runs after the VM. Keep this text alive for a display
	 * refresh before the next script turn can clear or replace the window. */
	wait->skipPresentUntil = (now + (uint32_t)BGI_MAX(16, Present_GetInterval())) | 1u;
	Present_RequestFull();
	return 1;
}

int FullReader_PageInput(const struct WaitTextOut* wait, uint32_t input, int autoAdvance)
{
	if(!FullReader_OwnsAdvance(wait) || !gCount || !gHistory[gCount - 1].ready)
		return 0;
	/* The original wait owns Skip. Its final presentation may turn local pages. */
	if(input & 0x80000000u)
	{
		gAutoPages = 0;
		return 0;
	}
	if(!(input & 0x00002181u) && !autoAdvance)
		return 0;
	if(gPageTurn)
		return 1;
	int reader = FullReader_UsesPage();
	if(!(reader ? gNext.id : gDialogueNext))
	{
		/* An authored text clear between two waits should not expose an
		 * empty reader for a frame. Let longer scripted fades proceed. */
		if(reader && gTextLevel < 256)
			gReaderHandoff = (GetTicks() + 180u) | 1u;
		return 0;
	}
	gAutoPages = 0;
	TurnPage();
	return 1;
}
