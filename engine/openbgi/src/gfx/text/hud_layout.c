/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/display.h"
#include "bgi/engine.h"
#include "bgi/file.h"
#include "bgi/gfx/gfxmgr.h"
#include "bgi/gfx/full_reader.h"
#include "bgi/gfx/hud_layout.h"
#include "bgi/gfx/portrait_panel.h"
#include "bgi/gfx/reading.h"
#include "bgi/gfx/touch_feedback.h"
#include "bgi/gfx/window.h"
#include "bgi/sys.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SCENE, DIALOGUE, DOCK, CHOICES, ELEMENTS, LANDSCAPE = 0, PORTRAIT = 1, FADE_MS = 130 };
enum { HUD_DIALOGUE, HUD_READER, HUD_SCRIPTED, HUD_MODES, PROFILES = 2 * HUD_MODES };
enum { INACTIVE, OPENING, EDITING, CLOSING };
enum { CHOOSE_SCENE, CHOOSE_DIALOGUE, CHOOSE_DOCK, CHOOSE_CHOICES, CHOOSE_SCRIPTED, MOVE, RESIZE, SNAP, RESTORE, PREVIEW,
	TOOLS, RESET, CANCEL, APPLY, BUTTONS };
enum { OFFSET_UNIT = 500, OFFSET_LIMIT = 2000, MIN_SIZE = 25, MAX_SIZE = 250 };
typedef struct Placement { int x, y, size; } Placement_t;
typedef struct Button { MobileViewport_t rect; MobileLabel_t text; } Button_t;

enum { DOCK_DRAWER_X = 0x7f80, DOCK_DRAWER_Y = 0x7f81 };
static atomic_uint gSaved[PROFILES][ELEMENTS];
static atomic_uchar gDockExpanded, gDrawerPressed;
static uint32_t gDraft[PROFILES][ELEMENTS];
static Bmp_t gSample[ELEMENTS], gSampleInk, gTitleSample[ELEMENTS], gTitlePaper, gEditorPaper;
static Bmp_t gGame, gEditor, gShade, gEditorSettings, gScratch, gDialoguePlate, gDockFace, gDockGlow, gDrawerDock;
static Bmp_t gSteamDockBacking, gSteamDockRail;
static MobileViewport_t gOutput, gSafe;
static Button_t gButtons[BUTTONS];
static int gPhase, gSteam, gSelected, gSnap, gPreview, gToolsBelow, gSaveFailed;
static int gDragging, gPressed, gDragX, gDragY, gResize, gPinchSpan, gApplyExit;
static int gButtonInside, gHoldHaptic;
static uint32_t gPressAt;
static int gSampleNativeReader, gEditorMode, gEditorReaderPreference, gResizeGrip = -1;
static int gGuideX, gGuideY;
static int gPadFocus = -1, gPadAdjusting;
static uint32_t gPadOrigin, gPadMotionAt;
static int gPadProfile, gPadElement, gPadAxes[4];
static double gPadX, gPadY, gPadScale;
enum { EDITOR_RESTORE = 1, EDITOR_RESET, EDITOR_DISCARD };
static int gPadPrompt, gPadPromptPress;
static MobileViewport_t gPadPromptButtons[2];
static Placement_t gDragOrigin;
static MobileViewport_t gDragFrame;
static uint32_t gStart, gNext, gPixels, gMenu;
static int gRepaint, gSampleOrientation, gChoiceSampleSteam;
static ReadingPrefs_t gEditorPrefs;
static int gSampleSteam = -1, gTitleSampleSteam = -1, gEditorFromTitle;
static uint32_t gSampleTick;

#if defined(__ANDROID__) || defined(__APPLE__)
static const char kLayoutPath[] = "C:\\UserData\\mobile-layout-v5.dat";
static const char kV4Path[] = "C:\\UserData\\mobile-layout-v4.dat";
static const char kV3Path[] = "C:\\UserData\\mobile-layout-v3.dat";
static const char kPreviousPath[] = "C:\\UserData\\mobile-layout-v2.dat";
static const char kLegacyPath[] = "C:\\UserData\\mobile-layout-v1.dat";
#endif

static Placement_t Decode(uint32_t value)
{
	return (Placement_t){(int)(value & 4095) - (value ? 2048 : 0),
		(int)((value >> 12) & 4095) - (value ? 2048 : 0), value ? (int)(value >> 24) : 100};
}

static uint32_t Encode(Placement_t p)
{
	if(!p.x && !p.y && p.size == 100)
		return 0;
	return (uint32_t)(p.x + 2048) | (uint32_t)(p.y + 2048) << 12 | (uint32_t)p.size << 24;
}

void HudLayout_Load(void)
{
	uint32_t stored[PROFILES][ELEMENTS] = {{0}};
	int legacy = 0;
#if defined(__ANDROID__) || defined(__APPLE__)
	if(gMobileReading || gMobileJapanese)
	{
		OsFile_t* f = OS_FileOpenRead(kLayoutPath);
		if(f && OS_FileSize(f) == sizeof stored)
		{
			if(OS_FileRead(f, stored, sizeof stored) != sizeof stored)
				memset(stored, 0, sizeof stored);
		}
		else if(!f)
		{
			uint32_t previous[4 * ELEMENTS] = {0};
			size_t bytes = sizeof previous, stride = ELEMENTS;
			f = OS_FileOpenRead(kV4Path);
			if(!f)
			{
				stride = CHOICES;
				bytes = stride * 4 * sizeof previous[0];
				f = OS_FileOpenRead(kV3Path);
			}
			if(!f)
			{
				bytes /= 2;
				f = OS_FileOpenRead(kPreviousPath);
			}
			if(!f)
			{
				f = OS_FileOpenRead(kLegacyPath);
				legacy = f != NULL;
			}
			if(f && OS_FileSize(f) == bytes && OS_FileRead(f, previous, bytes) == bytes)
				for(size_t i = 0; i < bytes / (stride * sizeof previous[0]); ++i)
					memcpy(stored[i], previous + i * stride, stride * sizeof previous[0]);
		}
		OS_FileClose(f);
	}
#endif
	for(int orientation = 0; orientation < PROFILES; ++orientation)
		for(int element = 0; element < ELEMENTS; ++element)
		{
			uint32_t value = stored[orientation][element];
			Placement_t p = Decode(value);
			if(legacy && value)
				p = (Placement_t){((int)(value & 2047) - 1000) / 2,
					((int)((value >> 11) & 2047) - 1000) / 2, (int)(value >> 22)};
			if(abs(p.x) > OFFSET_LIMIT || abs(p.y) > OFFSET_LIMIT || p.size < MIN_SIZE || p.size > MAX_SIZE)
				p = (Placement_t){0, 0, 100};
			atomic_store(&gSaved[orientation][element], Encode(p));
		}
}

static int Save(void)
{
#if defined(__ANDROID__) || defined(__APPLE__)
	if(!OS_FileWriteAtomic(kLayoutPath, gDraft, sizeof gDraft))
		return 0;
#endif
	for(int orientation = 0; orientation < PROFILES; ++orientation)
		for(int element = 0; element < ELEMENTS; ++element)
			atomic_store(&gSaved[orientation][element], gDraft[orientation][element]);
	return 1;
}

static int Profile(int portrait, int reader)
{
	return portrait + 2 * reader;
}

static int PreferenceMode(void)
{
	return Reading_GetPrefs().readerMode ? HUD_READER : HUD_DIALOGUE;
}

static int EditorProfile(int portrait)
{
	return Profile(portrait, gEditorMode);
}

static int SourceMode(MobileViewport_t source)
{
	return (-source.y - 1) / 2;
}

int HudLayout_Custom(int portrait)
{
	return (gMobileReading || gMobileJapanese) && (portrait || Reading_GetPrefs().readerMode || Reading_DockStyle() != READING_DOCK_CLASSIC || Reading_LeftHandControls() ||
		atomic_load(&gSaved[portrait][SCENE]) || atomic_load(&gSaved[portrait][DIALOGUE]) ||
		atomic_load(&gSaved[portrait][DOCK]));
}

int HudLayout_Source(MobileViewport_t source) { return source.x < 0 && source.y < 0; }
int HudLayout_PortraitSource(MobileViewport_t source) { return HudLayout_Source(source) && (-source.y & 1); }
int HudLayout_ScriptedSource(MobileViewport_t source) { return HudLayout_Source(source) && SourceMode(source) == HUD_SCRIPTED; }
int HudLayout_SteamSource(MobileViewport_t source) { return HudLayout_Source(source) && source.x == -2; }

static MobileViewport_t HudDisplayArea(MobileViewport_t area)
{
	if(gOutput.height > 0 && area.height > 0)
		area.height = BGI_MAX(area.height, gOutput.y + gOutput.height - area.y);
	return area;
}

MobileViewport_t HudLayout_Canvas(MobileViewport_t area, int portrait)
{
	area = HudDisplayArea(area);
	int width = portrait ? 720 : 960;
	int height = area.width > 0 ? (int)((int64_t)width * area.height / area.width) : 0;
	return (MobileViewport_t){0, 0, width, height};
}

static MobileViewport_t GameSafe(MobileViewport_t canvas)
{
	if(gSafe.width > 0)
		canvas.height = BGI_MIN(canvas.height, canvas.width * gSafe.height / gSafe.width);
	return canvas;
}

static int Contains(MobileViewport_t box, int x, int y)
{
	return x >= box.x && y >= box.y && x < box.x + box.width && y < box.y + box.height;
}

static MobileViewport_t Project(MobileViewport_t box, MobileViewport_t band)
{
	return (MobileViewport_t){band.x + box.x * band.width / 1280, band.y + box.y * band.width / 1280,
		box.width * band.width / 1280, box.height * band.width / 1280};
}

static MobileViewport_t Body(int steam)
{
	return steam ? (MobileViewport_t){38, 610, 1204, 283} : (MobileViewport_t){0, 628, 1280, 332};
}

static MobileViewport_t Dock(int steam, int portrait, int visual)
{
	MobileViewport_t authored, shown;
	Reading_DialogueToolbar(steam ? 1204 : 1280, &authored, &shown);
	return visual && portrait ? shown : authored;
}

static int DockPadding(int steam)
{
	return steam ? 8 : 7;
}

static void DefaultFrames(MobileViewport_t canvas, int steam, int portrait, int reader, MobileViewport_t frames[ELEMENTS])
{
	MobileViewport_t scene = MobileViewport_Fit(1280, 960, canvas);
	MobileViewport_t hud = scene;
	MobileViewport_t body = Body(steam);
	MobileViewport_t dock = Dock(steam, portrait, 1);
	if(portrait)
	{
		ReadingLayout_t layout;
		if(Reading_AuthoredLayout(&layout, canvas, 1280, 960, 1, 1, canvas.width / 36))
			scene = layout.picture;
		hud = (MobileViewport_t){canvas.x, canvas.y + canvas.height - canvas.width * 3 / 4,
			canvas.width, canvas.width * 3 / 4};
		body.y -= 64;
		if(steam)
			body.y -= 29;
		body.height = BGI_MIN(body.height + 64, dock.y - body.y - 14);
	}
	frames[SCENE] = scene;
	frames[DIALOGUE] = Project(body, hud);
	frames[DOCK] = Project(dock, hud);
	if(portrait)
	{
		/* Reserve the expanded dock at all times so opening a drawer cannot
		 * repaginate dialogue or move a continuation marker. */
		int inset = BGI_MAX(6, canvas.width / 36);
		int row = BGI_MAX(1, canvas.width * 12 / 100);
		frames[DOCK] = (MobileViewport_t){canvas.x + inset,
			canvas.y + canvas.height - inset - 2 * row, canvas.width - 2 * inset, 2 * row};
		int bottom = frames[DOCK].y - BGI_MAX(6, canvas.width / 58);
		frames[DIALOGUE].y = BGI_MAX(canvas.y, bottom - frames[DIALOGUE].height);
		frames[DIALOGUE].height = BGI_MAX(1, bottom - frames[DIALOGUE].y);
	}
	const Bmp_t* choiceSample = gSample[CHOICES].pixels && gChoiceSampleSteam == steam ?
		&gSample[CHOICES] : &gTitleSample[CHOICES];
	int sampled = choiceSample->pixels != NULL;
	frames[CHOICES] = RouteChoice_DefaultPanel(canvas, scene,
		sampled ? choiceSample->w : 760, sampled ? choiceSample->h : 220);
	if(!portrait)
	{
		/* Reserve both rows even when a drawer is closed. Keep the dock
		 * inset from the scene and size the rows against its short edge. */
		int sideInset = scene.width / 44;
		int row = BGI_MAX(1, scene.height / 11);
		int bottom = scene.y + scene.height - BGI_MAX(3, canvas.height / 85);
		frames[DOCK] = (MobileViewport_t){scene.x + sideInset, bottom - 2 * row,
			scene.width - 2 * sideInset, 2 * row};
		MobileViewport_t* message = &frames[DIALOGUE];
		/* Steam keeps a small gap. FVHD can put its unlettered fade
		 * behind the dock while keeping the reading area above it. */
		int clearance = steam ? 4 : -message->height / 4;
		message->y = BGI_MIN(message->y, frames[DOCK].y - message->height - clearance);
	}
	if(reader == HUD_SCRIPTED)
	{
		MobileViewport_t paper = Project(FullReader_PaperBounds(steam), scene);
		frames[DIALOGUE] = paper;
	}
	else if(reader == HUD_READER)
	{
		int top = canvas.y + canvas.height / (portrait ? 4 : 5);
		int bottom = frames[DOCK].y + frames[DOCK].height;
		frames[DIALOGUE] = (MobileViewport_t){scene.x, top, scene.width, BGI_MAX(1, bottom - top)};
	}
	if(reader != HUD_DIALOGUE)
	{
		/* The original full-page glass sits behind the dock. Base the
		 * default plate on that footprint before applying separate edits. */
		MobileViewport_t* paper = &frames[DIALOGUE];
		const MobileViewport_t* buttons = &frames[DOCK];
		int pad = BGI_MAX(3, canvas.height / 64);
		int bottom = BGI_MIN(canvas.y + canvas.height,
			BGI_MAX(paper->y + paper->height, buttons->y + buttons->height + pad));
		paper->height = bottom - paper->y;
	}
}

static MobileViewport_t Place(MobileViewport_t box, MobileViewport_t canvas, uint32_t placement)
{
	if(!placement)
		return box;
	Placement_t p = Decode(placement);
	int width = BGI_MAX(1, box.width * p.size / 100), height = BGI_MAX(1, box.height * p.size / 100);
	int x = box.x + (box.width - width) / 2 + p.x * canvas.width / OFFSET_UNIT;
	int y = box.y + (box.height - height) / 2 + p.y * canvas.height / OFFSET_UNIT;
	return (MobileViewport_t){x, y, width, height};
}

static MobileViewport_t FitInside(MobileViewport_t box, MobileViewport_t safe)
{
	if(safe.width <= 0 || safe.height <= 0 || box.width <= 0 || box.height <= 0)
		return box;
	if(box.width > safe.width || box.height > safe.height)
	{
		MobileViewport_t fit = MobileViewport_Fit(box.width, box.height, safe);
		box.x += (box.width - fit.width) / 2;
		box.y += (box.height - fit.height) / 2;
		box.width = fit.width;
		box.height = fit.height;
	}
	box.x = BGI_MAX(safe.x, BGI_MIN(box.x, safe.x + safe.width - box.width));
	box.y = BGI_MAX(safe.y, BGI_MIN(box.y, safe.y + safe.height - box.height));
	return box;
}

MobileViewport_t HudLayout_ChoiceViewport(MobileViewport_t safe, MobileViewport_t panel, int portrait)
{
	int profile = Profile(portrait, FullReader_Scripted() ? HUD_SCRIPTED : PreferenceMode());
	uint32_t placement = atomic_load(&gSaved[profile][CHOICES]);
	return placement ? FitInside(Place(panel, safe, placement), safe) : panel;
}

static void Frames(MobileViewport_t canvas, int steam, int portrait, int reader, int draft, MobileViewport_t frames[ELEMENTS])
{
	DefaultFrames(canvas, steam, portrait, reader, frames);
	int profile = Profile(portrait, reader);
	for(int i = 0; i < ELEMENTS; ++i)
		frames[i] = Place(frames[i], canvas, draft ? gDraft[profile][i] : atomic_load(&gSaved[profile][i]));
	/* Keep the whole two-row footprint inside the safe area so both
	 * Options and the drawer switch remain reachable after a move. */
	frames[DOCK] = FitInside(frames[DOCK], canvas);
	if(!portrait && reader == HUD_READER &&
		!(draft ? gDraft[profile][DIALOGUE] : atomic_load(&gSaved[profile][DIALOGUE])))
	{
		frames[DIALOGUE].x = frames[SCENE].x;
		frames[DIALOGUE].width = frames[SCENE].width;
	}
}

int HudLayout_GameLayout(ReadingLayout_t* layout, MobileViewport_t safe, MobileViewport_t source, int gap)
{
	if(!HudLayout_Source(source) || safe.width <= 0 || safe.height <= 0)
		return 0;
	int portrait = HudLayout_PortraitSource(source);
	int profile = Profile(portrait, SourceMode(source));
	MobileViewport_t area = HudDisplayArea(safe);
	*layout = (ReadingLayout_t){.source = source, .panel = area};
	if(!atomic_load(&gSaved[profile][SCENE]))
	{
		ReadingLayout_t authored;
		layout->picture = portrait && Reading_AuthoredLayout(&authored, safe, 1280, 960, 1, 1, gap) ?
			authored.picture : MobileViewport_Fit(1280, 960, safe);
		return 1;
	}
	MobileViewport_t frames[ELEMENTS];
	Frames(GameSafe((MobileViewport_t){0, 0, source.width, source.height}),
		HudLayout_SteamSource(source), portrait, SourceMode(source), 0, frames);
	MobileViewport_t scene = frames[SCENE];
	layout->picture = (MobileViewport_t){
		safe.x + scene.x * safe.width / source.width, safe.y + scene.y * area.height / source.height,
		scene.width * safe.width / source.width, scene.height * area.height / source.height};
	return 1;
}

static int Resize(Bmp_t* b, int w, int h, int mode)
{
	if(b->pixels && b->w == w && b->h == h && b->mode == mode)
		return 1;
	Bmp_Free(b);
	return w > 0 && h > 0 && Bmp_Alloc(b, w, h, mode);
}

static void StampFaded(Bmp_t* out, const Bmp_t* in, MobileViewport_t rect, int level)
{
	if(!in || !in->pixels || rect.width <= 0 || rect.height <= 0 || level >= 256)
		return;
	int x = BGI_MAX(0, rect.x), y = BGI_MAX(0, rect.y);
	int w = BGI_MIN(out->w, rect.x + rect.width) - x;
	int h = BGI_MIN(out->h, rect.y + rect.height) - y;
	if(!Resize(&gScratch, w, h, in->mode))
		return;
	int sx = (rect.width << 16) / in->w, sy = (rect.height << 16) / in->h;
	if(w == rect.width && h == rect.height)
		Blit_Scale(&gScratch, in, sx, sy);
	else
	{
		int ox = (int)((int64_t)(x - rect.x) * in->w * 65536 / rect.width);
		int oy = (int)((int64_t)(y - rect.y) * in->h * 65536 / rect.height);
		if(Blit_ScaleTo(&gScratch, in, ox, oy, in->w << 16, in->h << 16, sx, sy, 0, 0, 0, 0, 1) != 0)
			return;
	}
	Bmp_Blit(out, x, y, &gScratch, in->mode == PM_ARGB32 ? 1 : 0, level);
}

static void Stamp(Bmp_t* out, const Bmp_t* in, MobileViewport_t rect)
{
	StampFaded(out, in, rect, 0);
}


static int DialogueGlassBottom(MobileViewport_t safe, int bottom, int steam, int portrait,
	int mode, MobileViewport_t message)
{
	MobileViewport_t defaults[ELEMENTS];
	DefaultFrames(safe, steam, portrait, mode, defaults);
	MobileViewport_t original = defaults[DIALOGUE];
	int extension = BGI_MAX(0, bottom - original.y - original.height);
	return message.y + message.height + extension * message.height / BGI_MAX(1, original.height);
}

static void PaintDialoguePlate(Bmp_t* out, const Bmp_t* plate, MobileViewport_t text, int bottom, int steam)
{
	if(!plate || !plate->pixels)
		return;
	if(steam || plate->mode != PM_ARGB32 || text.height <= 0 || bottom <= text.y + text.height)
	{
		Stamp(out, plate, text);
		return;
	}

	/* Continue the authored glass in source space so the entire panel
	 * has the same color, opacity and sampling behind the dock. */
	int edge = plate->h * 7 / 8;
	int rows = BGI_MAX(edge + 1, (bottom - text.y) * plate->h / text.height);
	if(!Resize(&gDialoguePlate, plate->w, rows, PM_ARGB32))
		return;
	for(int y = 0; y < rows; ++y)
		memcpy(gDialoguePlate.pixels + y * gDialoguePlate.pitch,
			plate->pixels + BGI_MIN(y, edge) * plate->pitch, plate->w * 4u);
	text.height = bottom - text.y;
	Stamp(out, &gDialoguePlate, text);
}


typedef struct DockStrip
{
	MobileViewport_t shown, grid;
	int first, count, step, mirrored, expanded;
	int inset, firstRow, columns, toggle, rowUnits;
} DockStrip_t;

static DockStrip_t DockStrip(MobileViewport_t dock, int steam, int portrait, int editing)
{
	int style = Reading_DockStyle();
	int buttons = steam ? 7 : 9;
	int drawer = style != READING_DOCK_CLASSIC;
	int expanded = editing || atomic_load(&gDockExpanded);
	DockStrip_t strip = {
		.shown = dock, .grid = dock,
		.step = steam ? 166 : 118,
		.mirrored = !drawer && Reading_LeftHandControls(), .expanded = expanded,
		.inset = steam ? 17 : 0,
		/* Landscape uses a shallower rail inset around the same Steam art. */
		.rowUnits = Dock(steam, portrait, 0).height + DockPadding(steam) - (steam && !portrait ? 10 : 0)
	};
	if(drawer && !expanded)
		strip.first = style == READING_DOCK_IMMERSIVE ? buttons : steam ? 2 : 4;
	strip.count = buttons - strip.first + drawer;
	strip.toggle = drawer ? strip.count - 1 : -1;
	int shortcuts = steam ? 2 : 4;
	strip.firstRow = drawer && !expanded ? strip.count : shortcuts;
	if(portrait && drawer && expanded)
	{
		++strip.firstRow;
		if(!steam)
			strip.toggle = shortcuts;
	}
	strip.columns = BGI_MAX(strip.firstRow, strip.count - strip.firstRow);
	if(!portrait && drawer)
		strip.columns = 6;
	if(strip.count == strip.firstRow)
	{
		strip.shown.y += dock.height / 2;
		strip.shown.height -= dock.height / 2;
		if(portrait && strip.count == 1)
		{
			strip.shown.width = dock.width / 5;
			if(!Reading_LeftHandControls())
				strip.shown.x += dock.width - strip.shown.width;
		}
	}
	return strip;
}

static int StripButton(DockStrip_t strip, int column)
{
	int relative = column;
	if(strip.mirrored)
	{
		int start = column >= strip.firstRow ? strip.firstRow : 0;
		int end = start ? strip.count : strip.firstRow;
		relative = start + end - 1 - column;
	}
	if(relative == strip.toggle)
		return -1;
	return strip.first + relative - (strip.toggle >= 0 && relative > strip.toggle);
}

static MobileViewport_t StripCell(DockStrip_t strip, int i)
{
	int lower = i >= strip.firstRow;
	int count = lower ? strip.count - strip.firstRow : strip.firstRow;
	int column = lower ? i - strip.firstRow : i;
	int height = strip.count == strip.firstRow ? strip.shown.height : strip.grid.height / 2;
	int width = strip.shown.width / strip.columns;
	int left = strip.shown.x + (strip.shown.width - width * count) / 2;
	return (MobileViewport_t){left + column * width, strip.shown.y + lower * height, width, height};
}

/* The wider hit cell includes the spacing around the authored face. */
static MobileViewport_t DockFaceRect(DockStrip_t strip, int column, int steam)
{
	MobileViewport_t cell = StripCell(strip, column);
	int faceWidth = steam ? 159 : 113, faceHeight = steam ? 42 : 40;
	int padding = DockPadding(steam);
	int gap = BGI_MAX(3, cell.width / 27);
	/* Reserve space between the painted faces while keeping the touch cells full size. */
	int rowGap = strip.firstRow < strip.count && cell.height > 1 ?
		BGI_MIN(cell.height - 1, BGI_MAX(4, cell.height / 8)) : 0;
	int scale = BGI_MIN((cell.width - 2 * gap) * 1024 / strip.step,
		cell.height * 1024 / strip.rowUnits);
	scale = BGI_MIN(scale, (cell.height - rowGap) * 1024 / (faceHeight + padding));
	int width = BGI_MAX(1, faceWidth * scale / 1024);
	int height = BGI_MAX(1, (faceHeight + padding) * scale / 1024);
	int y = cell.y + (cell.height - height) / 2;
	if(steam && strip.firstRow < strip.count && column < strip.firstRow)
	{
		y += BGI_MAX(0, cell.height - height - 2 * BGI_MAX(2, height / 4) + 1);
		y = BGI_MIN(y, cell.y + cell.height - height - (rowGap + 1) / 2);
	}
	return (MobileViewport_t){cell.x + (cell.width - width) / 2, y, width, height};
}

static MobileViewport_t DockHitCell(DockStrip_t strip, int column, int steam)
{
	MobileViewport_t cell = StripCell(strip, column);
	if(steam && strip.firstRow < strip.count)
	{
		MobileViewport_t lower = DockFaceRect(strip, strip.firstRow, 1);
		int seam = lower.y - BGI_MAX(2, lower.height / 4);
		if(column < strip.firstRow)
			cell.height = seam - cell.y;
		else
		{
			int bottom = cell.y + cell.height + BGI_MAX(3, strip.grid.width / 36);
			cell.y = seam;
			cell.height = bottom - seam;
		}
	}
	return cell;
}

static MobileViewport_t DockFocusCell(DockStrip_t strip, int index, int steam)
{
	for(int column = 0; column < strip.count; ++column)
	{
		if(StripButton(strip, column) != index)
			continue;
		return DockFaceRect(strip, column, steam);
	}
	return (MobileViewport_t){0};
}

MobileViewport_t HudLayout_PadDockCell(int steam, int portrait, int scripted, int index)
{
	MobileViewport_t canvas = GameSafe(HudLayout_Canvas(gSafe, portrait)), frames[ELEMENTS];
	if(canvas.width <= 0 || canvas.height <= 0)
		return (MobileViewport_t){0};
	Frames(canvas, steam, portrait, scripted ? HUD_SCRIPTED : PreferenceMode(), 0, frames);
	MobileViewport_t cell = DockFocusCell(DockStrip(frames[DOCK], steam, portrait, 0), index, steam);
	if(cell.x >= canvas.width || cell.y >= canvas.height ||
		cell.x + cell.width <= 0 || cell.y + cell.height <= 0)
		return (MobileViewport_t){0};
	return cell;
}

static void DockTile(const Bmp_t* dock, Bmp_t* tile, int index, int steam)
{
	int x = steam ? 17 + index * 166 : index * 118;
	int width = steam ? 159 : 113;
	int y = steam ? 11 : 0;
	*tile = *dock;
	Bmp_Crop(tile, &(Rect_t){x, y, x + width - 1, y + (steam ? 42 : 40) - 1});
}

static int PrepareDockToggle(Bmp_t face, int steam, int expanded, int liveFeedback)
{
	if(!Resize(&gDrawerDock, face.w, face.h, face.mode))
		return 0;
	Bmp_CopyRect(&gDrawerDock, &face);
	int cap = steam ? 9 : 14;
	int pressed = liveFeedback && (atomic_load(&gDrawerPressed) || Reading_DockFeedback(steam ? 7 : 9));
	for(int y = 0; y < face.h; ++y)
	{
		uint32_t* row = (uint32_t*)(gDrawerDock.pixels + y * gDrawerDock.pitch);
		uint32_t fill = row[cap];
		if(pressed && y > 3 && y < face.h - 4)
			fill = (fill & 0xff000000u) | (((fill & 0x00fcfcfcu) >> 2) * 3 + 0x00303030u);
		for(int x = cap; x < face.w - cap; ++x)
			row[x] = fill;
	}
	int cx = face.w / 2, cy = face.h / 2, radius = face.h / 6;
	int direction = expanded ? 1 : -1;
	uint32_t ink = steam ? 0xff122b31u : 0xff302528u;
	for(int d = -radius; d <= radius; ++d)
	{
		int tip = direction * (radius / 2 - abs(d));
		Rect_t stroke = {cx + d, cy + tip - 1, cx + d, cy + tip + 1};
		Bmp_Fill(&gDrawerDock, &stroke, ink);
	}
	return 1;
}

static void PadFvhdDockFace(Bmp_t* padded, const Bmp_t* face, int padding)
{
	/* The label and icon are baked into rows 9 through 30. Copy that
	 * band exactly and interpolate only the unlettered shoulders from
	 * the continuous original plate, with no filtered slice edges. */
	int above = padding / 2;
	int top = 8 + above, bottom = face->h - 9 + above;
	for(int y = 0; y < padded->h; ++y)
	{
		unsigned sourceY = y < top ? y * (8 * 256) / top :
			y > bottom ? (face->h - 9) * 256 + (y - bottom) * (8 * 256) / (padded->h - 1 - bottom) :
			(y - above) * 256;
		int row = sourceY >> 8, fraction = sourceY & 255;
		const uint8_t* first = face->pixels + row * face->pitch;
		uint8_t* out = padded->pixels + y * padded->pitch;
		if(!fraction)
		{
			memcpy(out, first, face->w * 4);
			continue;
		}
		const uint8_t* second = first + face->pitch;
		for(int x = 0; x < face->w; ++x, first += 4, second += 4, out += 4)
		{
			int a = first[3] * (256 - fraction), b = second[3] * fraction;
			int alpha = a + b;
			out[3] = (alpha + 128) >> 8;
			for(int channel = 0; channel < 3; ++channel)
				out[channel] = alpha ? (first[channel] * a + second[channel] * b + alpha / 2) / alpha : 0;
		}
	}
}

static void PaintDockFace(Bmp_t* result, Bmp_t face, MobileViewport_t target, int steam)
{
	int padding = DockPadding(steam);
	if(face.h != (steam ? 42 : 40) || face.mode != PM_ARGB32 ||
		!Resize(&gDockFace, face.w, face.h + padding, face.mode))
	{
		Stamp(result, &face, target);
		return;
	}
	if(!steam)
	{
		PadFvhdDockFace(&gDockFace, &face, padding);
		Stamp(result, &gDockFace, target);
		return;
	}
	int inset = 5, above = padding / 2;
	int from[] = {0, 2, inset, face.h - inset, face.h - 2, face.h};
	int to[] = {0, 2, inset + above, face.h - inset + above, gDockFace.h - 2, gDockFace.h};
	/* Add padding in the blank shoulders. Copy the outer rim and the
	 * entire lettering band one-to-one, then scale the assembled tile uniformly. */
	for(int i = 0; i < 5; ++i)
	{
		Bmp_t source = face, dest = gDockFace;
		Bmp_Crop(&source, &(Rect_t){0, from[i], face.w - 1, from[i + 1] - 1});
		Bmp_Crop(&dest, &(Rect_t){0, to[i], face.w - 1, to[i + 1] - 1});
		if(source.h == dest.h)
			Bmp_CopyRect(&dest, &source);
		else
			Blit_Scale(&dest, &source, 65536, (dest.h << 16) / source.h);
	}
	Stamp(result, &gDockFace, target);
}

static MobileViewport_t DockRowBounds(DockStrip_t strip, int steam, int start, int end)
{
	MobileViewport_t row = DockFaceRect(strip, start, steam);
	MobileViewport_t last = DockFaceRect(strip, end - 1, steam);
	int padX = BGI_MAX(2, row.width / (steam ? 10 : 19));
	int padY = BGI_MAX(2, row.height / (steam ? 4 : 9));
	return (MobileViewport_t){row.x - padX, row.y - padY,
		last.x + last.width - row.x + 2 * padX, row.height + 2 * padY};
}

static void PaintSteamDockBacking(Bmp_t* result, const Bmp_t* dock, MobileViewport_t first, MobileViewport_t last)
{
	int left = BGI_MIN(first.x, last.x), top = first.y;
	int right = BGI_MAX(first.x + first.width, last.x + last.width);
	int bottom = BGI_MAX(first.y + first.height, last.y + last.height);
	if(!Resize(&gSteamDockRail, right - left, bottom - top, PM_ARGB32))
		return;
	if(!gSteamDockBacking.pixels)
		Reading_LoadHudSampleArt(&gSteamDockBacking, "sysgrp.arc", "SGMsgWnd900000", 1);
	const Bmp_t* plate = gSteamDockBacking.pixels && gSteamDockBacking.h == dock->h ? &gSteamDockBacking : dock;
	int liveAlpha = dock->pixels[(dock->h / 2) * dock->pitch + 12 * 4 + 3];
	int fullAlpha = plate->pixels[(plate->h / 2) * plate->pitch + 12 * 4 + 3];
	int fade = fullAlpha ? 256 - BGI_MIN(256, liveAlpha * 256 / fullAlpha) : 0;
	int joined = first.y < last.y && first.y + first.height >= last.y;
	Bmp_Clear(&gSteamDockRail, NULL);
	for(int y = top; y < bottom; ++y)
	{
		MobileViewport_t row = y < last.y ? first : last;
		int sy = (y - row.y) * plate->h / row.height;
		if(sy >= plate->h)
			continue;
		int leading = BGI_MAX(2, row.height * 17 / 64);
		int trailing = BGI_MAX(2, row.height * 13 / 64);
		const uint32_t* edge = (const uint32_t*)(plate->pixels + sy * plate->pitch);
		int innerY = y < last.y ? BGI_MIN(sy, plate->h - 7) : BGI_MAX(sy, 6);
		const uint32_t* inner = (const uint32_t*)(plate->pixels + innerY * plate->pitch);
		uint32_t* out = (uint32_t*)(gSteamDockRail.pixels + (y - top) * gSteamDockRail.pitch);
		for(int x = 0; x < row.width; ++x)
		{
			int sx = plate != dock ? plate->w / 2 : 12;
			int fromRight = row.width - 1 - x;
			if(x < leading)
				sx = x * 17 / leading;
			else if(fromRight < trailing && plate != dock)
				sx = plate->w - 1 - fromRight * 13 / trailing;

			/* Sample the fill through the shared edge. Only the exterior
			 * perimeter gets the bevel, and translucency is applied once. */
			int screenX = row.x + x;
			int inset = BGI_MIN(screenX - first.x, first.x + first.width - 1 - screenX);
			uint32_t pixel = edge[sx];
			if(joined && inset >= 0)
			{
				int mix = BGI_MIN(4, inset + 1);
				uint32_t alpha = ((pixel >> 24) * (4 - mix) + (inner[sx] >> 24) * mix) / 4;
				pixel = (pixel & 0xffffffu) | (alpha << 24);
			}
			out[screenX - left] = pixel;
		}
	}
	Bmp_Blit(result, left, top, &gSteamDockRail, 1, fade);
}

static int RoundedDockDistance(MobileViewport_t row, int x, int y, int radius)
{
	int dx = radius - BGI_MIN(x - row.x, row.x + row.width - 1 - x);
	int dy = radius - BGI_MIN(y - row.y, row.y + row.height - 1 - y);
	return BGI_MAX(dx, dy) + BGI_MAX(0, BGI_MIN(dx, dy)) * 3 / 8 - radius;
}

static void PaintDockGlow(Bmp_t* result, MobileViewport_t first, MobileViewport_t last, int steam, int button)
{
	if(first.width <= 0 || first.height <= 0)
		return;
	int outer = BGI_MAX(6, BGI_MIN(button ? 11 : 21, first.height / 2));
	if(!steam && !button)
		outer = BGI_MAX(12, BGI_MIN(28, first.height));
	int x0 = BGI_MIN(first.x, last.x) - outer, x1 = BGI_MAX(first.x + first.width, last.x + last.width) + outer;
	int y0 = first.y - outer, y1 = last.y + last.height + outer;
	if(!Resize(&gDockGlow, x1 - x0, y1 - y0, PM_ARGB32))
		return;
	int radius = steam ? 5 : first.height / (button ? 2 : 4);
	uint32_t tint = steam ? 0x00e2f8ffu : 0x00fff0dcu;
	for(int y = y0; y < y1; ++y)
	{
		uint32_t* out = (uint32_t*)(gDockGlow.pixels + (y - y0) * gDockGlow.pitch);
		for(int x = x0; x < x1; ++x)
		{
			int distance = BGI_MIN(RoundedDockDistance(first, x, y, radius),
				RoundedDockDistance(last, x, y, radius));
			int edge = button ? abs(distance + 1) : BGI_MAX(0, distance + (steam ? 2 : outer / 3));
			int t = BGI_MAX(0, outer - edge) * 256 / outer;
			int alpha = (button ? 168 : steam ? 107 : 76) * (t * t * (768 - 2 * t) / 65536) / 256;
			out[x - x0] = (uint32_t)alpha << 24 | tint;
		}
	}
	Bmp_Blit(result, x0, y0, &gDockGlow, 1, 0);
}

static void PaintFocusedAutoHalo(Bmp_t* result, DockStrip_t strip, int steam, int focus)
{
	/* Auto is already lit while running, so its hover plate alone
	 * cannot always distinguish controller focus. */
	if(focus == (steam ? 2 : 4))
	{
		MobileViewport_t cell = DockFocusCell(strip, focus, steam);
		PaintDockGlow(result, cell, cell, steam, 1);
	}
}

void HudLayout_PaintDockFocus(Bmp_t* result, MobileViewport_t dock, int steam, int portrait)
{
	int focus = Reading_PadDockFocus();
	if(focus < 0)
		return;
	DockStrip_t strip = DockStrip(dock, steam, portrait, 0);
	PaintDockGlow(result, strip.shown, strip.shown, steam, 0);
	PaintFocusedAutoHalo(result, strip, steam, focus);
}

static void PaintDock(Bmp_t* result, const Bmp_t* dock, MobileViewport_t target, int steam, int portrait, int editing)
{
	if(!dock || !dock->pixels || target.width <= 0 || target.height <= 0)
		return;
	DockStrip_t strip = DockStrip(target, steam, portrait, editing);
	int liveFeedback = result != &gEditor;
	int focus = liveFeedback ? Reading_PadDockFocus() : -1;
	int split = strip.firstRow;
	MobileViewport_t first = DockRowBounds(strip, steam, 0, split);
	MobileViewport_t last = split < strip.count ? DockRowBounds(strip, steam, split, strip.count) : first;
	if(focus >= 0)
		PaintDockGlow(result, first, last, steam, 0);
	if(steam)
		PaintSteamDockBacking(result, dock, first, last);
	for(int i = 0; i < strip.count; ++i)
	{
		int index = StripButton(strip, i);
		Bmp_t face;
		DockTile(dock, &face, BGI_MAX(0, index), steam);
		if(index < 0)
		{
			if(!PrepareDockToggle(face, steam, strip.expanded, liveFeedback))
				continue;
			face = gDrawerDock;
		}
		PaintDockFace(result, face, DockFaceRect(strip, i, steam), steam);
	}
	PaintFocusedAutoHalo(result, strip, steam, focus);
}

void HudLayout_CloseDrawer(void)
{
	atomic_store(&gDockExpanded, 0);
	atomic_store(&gDrawerPressed, 0);
}

int HudLayout_ExposeDrawer(void)
{
	if(Reading_DockStyle() == READING_DOCK_CLASSIC)
		return 0;
	int opened = !atomic_exchange(&gDockExpanded, 1);
	if(opened)
		Present_RequestFull();
	return opened;
}

int HudLayout_DrawerHit(int x, int y)
{
	return x == DOCK_DRAWER_X && y == DOCK_DRAWER_Y;
}

int HudLayout_DrawerButton(int x, int y, int down)
{
	if(!HudLayout_DrawerHit(x, y))
	{
		if(!down && atomic_exchange(&gDrawerPressed, 0))
			Present_RequestFull();
		return 0;
	}
	if(down)
		atomic_store(&gDrawerPressed, 1);
	else if(atomic_exchange(&gDrawerPressed, 0))
		atomic_store(&gDockExpanded, !atomic_load(&gDockExpanded));
	Present_RequestFull();
	return 1;
}

static MobileViewport_t ReaderTextBounds(MobileViewport_t paper, MobileViewport_t dock)
{
	/* Keep the first line attached to the paper. Reserve space for a
	 * lower dock without letting the dock or viewport move the text origin. */
	int height = paper.height;
	int dockTop = dock.y - paper.y;
	if(dock.width > 0 && dock.height > 0 && dock.x < paper.x + paper.width && dock.x + dock.width > paper.x &&
		dockTop > 0 && dockTop >= paper.height / 4)
		height = BGI_MIN(height, dockTop);
	return (MobileViewport_t){0, 0, paper.width, height};
}

static MobileViewport_t ReaderGlassFrame(MobileViewport_t paper, MobileViewport_t dock, int bottom)
{
	if(!bottom && paper.x < dock.x + dock.width && dock.x < paper.x + paper.width &&
		paper.y < dock.y && dock.y < paper.y + paper.height)
		bottom = dock.y + dock.height;
	paper.height = BGI_MAX(paper.height, bottom - paper.y);
	return paper;
}

static void PaintReader(const Window_t* window, MobileViewport_t rect, MobileViewport_t dock,
	MobileViewport_t canvas, int steam)
{
	int frameLevel = 256 - (256 - DispObj_EffectiveLevel((DispObj_t*)&window->obj)) * (256 - gWindowsLevel) / 256;
	int textLevel = window->textVisible ? window->textLevel : 256;
	if(!gWindowsShown)
		return;
	MobileViewport_t textBounds = ReaderTextBounds(rect, dock);
	const Bmp_t* page = FullReader_Render(window, rect.width, rect.height, steam, textLevel, textBounds, rect.y + rect.height < canvas.height);
	StampFaded(&gGame, page, rect, frameLevel);
	if((page && !FullReader_UsesAuthoredText(window)) || frameLevel >= 256 || textLevel >= 256 ||
		!window->textVisible || !window->text.pixels || !textBounds.width || !textBounds.height)
		return;

	/* Native markup and special glyphs use their original text layer
	 * inside the Reader. The dialogue window art stays out of this path. */
	Rect_t textArea, bounds;
	Window_UsableArea((Window_t*)window, &textArea);
	Rect_FromBmp(&bounds, &window->text);
	if(!Rect_Clip(&textArea, &bounds))
		return;
	Bmp_t text = window->text;
	Bmp_Crop(&text, &textArea);
	int padding = BGI_MIN(BGI_MAX(6, rect.width / 16), BGI_MIN(textBounds.width, textBounds.height) / 4);
	MobileViewport_t available = {rect.x + textBounds.x + padding, rect.y + textBounds.y + padding,
		textBounds.width - 2 * padding, textBounds.height - 2 * padding};
	MobileViewport_t fit = MobileViewport_Fit(text.w, text.h, available);
	fit.y = available.y;
	int level = 256 - (256 - frameLevel) * (256 - textLevel) / 256;
	StampFaded(&gGame, &text, fit, level);

	const WinItem_t* marker = &window->item[0];
	if(marker->advance && marker->enabled && marker->bmp.pixels && marker->level < 256)
	{
		MobileViewport_t cursor = {
			fit.x + (marker->x - textArea.l) * fit.width / text.w,
			fit.y + (marker->y - textArea.t) * fit.height / text.h,
			BGI_MAX(1, marker->bmp.w * fit.width / text.w),
			BGI_MAX(1, marker->bmp.h * fit.height / text.h)
		};
		StampFaded(&gGame, &marker->bmp, cursor, 256 - (256 - level) * (256 - marker->level) / 256);
	}
}

const Bmp_t* HudLayout_Compose(const Window_t* window, const Bmp_t* body, const Bmp_t* dock,
	int steam, int portrait, int separateInk, MobileViewport_t* source)
{
	MobileViewport_t canvas = HudLayout_Canvas(gSafe, portrait);
	if(!Resize(&gGame, canvas.width, canvas.height, PM_ARGB32))
		return NULL;
	MobileViewport_t frames[ELEMENTS];
	int reader = FullReader_IsNativePage(window) ? HUD_SCRIPTED : PreferenceMode();
	MobileViewport_t safe = GameSafe(canvas);
	Frames(safe, steam, portrait, reader, 0, frames);
	Bmp_Clear(&gGame, NULL);
	int profile = Profile(portrait, reader);
	int glassBottom = steam ? (dock && !atomic_load(&gSaved[profile][DIALOGUE]) ? canvas.height : 0) :
		DialogueGlassBottom(safe, canvas.height, steam, portrait, reader, frames[DIALOGUE]);
	if(reader)
	{
		MobileViewport_t buttons = dock ? frames[DOCK] : (MobileViewport_t){0};
		MobileViewport_t paper = ReaderGlassFrame(frames[DIALOGUE], buttons, glassBottom);
		PaintReader(window, paper, buttons, canvas, steam);
	}
	else
	{
		PaintDialoguePlate(&gGame, body, frames[DIALOGUE], glassBottom, steam);
	}
	if(separateInk)
		Reading_DrawCustomDialogue(window, &gGame, frames[DIALOGUE],
			dock ? frames[DOCK] : (MobileViewport_t){0}, steam, portrait, 0);
	PaintDock(&gGame, dock, frames[DOCK], steam, portrait, 0);
	*source = (MobileViewport_t){steam ? -2 : -1, (portrait ? -1 : -2) - 2 * reader, canvas.width, canvas.height};
	return &gGame;
}

static void PaintChoices(Bmp_t* target, const Bmp_t* choices, MobileViewport_t box, int portrait)
{
	const int rows = choices->h / ROUTE_CHOICE_PLATE_ROW_HEIGHT;
	if(!portrait || !rows || choices->mode != PM_ARGB32)
	{
		Stamp(target, choices, box);
		return;
	}
	for(int row = 0; row < rows; ++row)
	{
		int start = row * ROUTE_CHOICE_PLATE_ROW_HEIGHT;
		int end = start + ROUTE_CHOICE_PLATE_ROW_HEIGHT;
		int first = end, last = start;
		for(int y = start; y < end; ++y)
		{
			const uint8_t* pixel = choices->pixels + y * choices->pitch + 3;
			int span = 0;
			for(int x = 0; x < choices->w; ++x)
				span += pixel[x * 4] > 16;
			if(span > choices->w / 2)
			{
				first = BGI_MIN(first, y);
				last = y;
			}
		}
		int cap = (last - first + 1) / 9;
		int grow = cap > 0 ? BGI_MIN(first - start - 5, end - last - 6) : 0;
		if(grow <= 0)
		{
			Bmp_t source = *choices;
			Bmp_Crop(&source, &(Rect_t){0, start, choices->w - 1, end - 1});
			int top = box.y + start * box.height / choices->h;
			int bottom = box.y + end * box.height / choices->h;
			Stamp(target, &source, (MobileViewport_t){box.x, top, box.width, bottom - top});
			continue;
		}
		/* Add height to the glass above and below the original label. The
		 * center strip retains the native glyph proportions and baseline. */
		int cuts[] = {first, first + cap, last + 1 - cap, last + 1};
		int ends[] = {first - grow, cuts[1], cuts[2], last + 1 + grow};
		for(int i = 0; i < 3; ++i)
		{
			Bmp_t source = *choices;
			Bmp_Crop(&source, &(Rect_t){0, cuts[i], choices->w - 1, cuts[i + 1] - 1});
			int top = box.y + ends[i] * box.height / choices->h;
			int bottom = box.y + ends[i + 1] * box.height / choices->h;
			Stamp(target, &source, (MobileViewport_t){box.x, top, box.width, bottom - top});
		}
	}
}

const Bmp_t* HudLayout_ComposeChoices(const Bmp_t* choices, const Bmp_t* dock,
	int steam, int portrait, int scripted, MobileViewport_t* source, MobileViewport_t* hit)
{
	MobileViewport_t canvas = HudLayout_Canvas(gSafe, portrait);
	if(!Resize(&gGame, canvas.width, canvas.height, PM_ARGB32))
		return NULL;
	int mode = scripted ? HUD_SCRIPTED : PreferenceMode();
	MobileViewport_t safe = GameSafe(canvas), frames[ELEMENTS];
	Frames(safe, steam, portrait, mode, 0, frames);

	/* Use the same default scene and saved offsets as the Choices editor.
	 * A different number of authored rows changes the stack's natural height. */
	Bmp_Clear(&gGame, NULL);
	PaintDock(&gGame, dock, frames[DOCK], steam, portrait, 0);
	*hit = (MobileViewport_t){0};
	if(choices)
	{
		MobileViewport_t defaults[ELEMENTS];
		DefaultFrames(safe, steam, portrait, mode, defaults);
		MobileViewport_t box = RouteChoice_DefaultPanel(safe, defaults[SCENE], choices->w, choices->h);
		uint32_t placement = atomic_load(&gSaved[Profile(portrait, mode)][CHOICES]);
		*hit = placement ? FitInside(Place(box, safe, placement), safe) : box;
		PaintChoices(&gGame, choices, *hit, portrait);
	}
	*source = (MobileViewport_t){steam ? -2 : -1, (portrait ? -1 : -2) - 2 * mode, canvas.width, canvas.height};
	return &gGame;
}

int HudLayout_DockPreviewPoints(MobileViewport_t source, int points[HUD_DOCK_PREVIEW_VALUES])
{
	if(!HudLayout_Source(source))
		return 0;
	int steam = HudLayout_SteamSource(source), portrait = HudLayout_PortraitSource(source);
	MobileViewport_t frames[ELEMENTS];
	Frames(GameSafe((MobileViewport_t){0, 0, source.width, source.height}), steam, portrait, SourceMode(source), 0, frames);
	DockStrip_t strip = DockStrip(frames[DOCK], steam, portrait, 0);
	int count = 0;
	for(int i = 0; i < strip.count; ++i)
	{
		MobileViewport_t cell = DockFaceRect(strip, i, steam);
		int x = cell.x + cell.width / 2, y = cell.y + cell.height / 2;
		if(x < 0 || y < 0 || x >= source.width || y >= source.height)
			continue;
		int slot = StripButton(strip, i);
		points[count++] = slot < 0 ? (steam ? 7 : 9) : slot;
		points[count++] = x;
		points[count++] = y;
	}
	return count;
}

static int GameDockPoint(MobileViewport_t source, int* x, int* y, int* slot)
{
	int steam = HudLayout_SteamSource(source), portrait = HudLayout_PortraitSource(source);
	MobileViewport_t frames[ELEMENTS];
	Frames(GameSafe((MobileViewport_t){0, 0, source.width, source.height}), steam, portrait, SourceMode(source), 0, frames);
	MobileViewport_t native = Dock(steam, portrait, 0);
	DockStrip_t strip = DockStrip(frames[DOCK], steam, portrait, 0);
	for(int i = 0; i < strip.count; ++i)
	{
		int index = StripButton(strip, i);
		int left = strip.inset + BGI_MAX(0, index) * strip.step;
		int width = steam ? 159 : 113, height = steam ? 42 : 40;
		if(MobileViewport_PicturePoint(DockHitCell(strip, i, steam), width, height, x, y))
		{
			*x = index < 0 ? DOCK_DRAWER_X : native.x + left + *x;
			*y = index < 0 ? DOCK_DRAWER_Y : native.y + (steam ? 11 : 0) + *y;
			if(slot)
				*slot = index < 0 ? (steam ? 7 : 9) : index;
			return 1;
		}
	}
	return 0;
}

int HudLayout_GameDockPoint(MobileViewport_t source, int* x, int* y)
{
	return GameDockPoint(source, x, y, NULL);
}

int HudLayout_DockSlotAt(MobileViewport_t source, int x, int y)
{
	int slot = -1;
	GameDockPoint(source, &x, &y, &slot);
	return slot;
}

void HudLayout_GamePoint(MobileViewport_t source, int* x, int* y)
{
	int steam = HudLayout_SteamSource(source), portrait = HudLayout_PortraitSource(source);
	MobileViewport_t frames[ELEMENTS];
	Frames(GameSafe((MobileViewport_t){0, 0, source.width, source.height}), steam, portrait, SourceMode(source), 0, frames);
	/* Hosts add the source origin before mapping projected controls. */
	*x -= source.x;
	*y -= source.y;
	if(HudLayout_GameDockPoint(source, x, y))
		return;
	MobileViewport_t native = Body(steam);
	if(MobileViewport_PicturePoint(frames[DIALOGUE], native.width, native.height, x, y))
	{
		*x += native.x;
		/* Body taps advance. Keep their authored hit clear of the dock. */
		*y = native.y + BGI_MIN(*y, 192);
		return;
	}
	if(!MobileViewport_PicturePoint(frames[SCENE], 1280, 960, x, y))
	{
		/* A backdrop tap is either an explicit advance or a miss. Never
		 * pass unprojected phone coordinates into the authored controls. */
		if(!Reading_TapAnywhereEnabled())
			*x = *y = -1;
		else
		{
			*x = 640;
			*y = 400;
		}
		return;
	}
	/* The old dock footprint now belongs to the scene or backdrop. */
	*y = BGI_MIN(*y, 590);
}

int HudLayout_SampleDue(int portrait)
{
	return !gSample[DIALOGUE].pixels || gSampleOrientation != portrait || GetTicks() - gSampleTick >= 750;
}

void HudLayout_Sample(const Bmp_t* scene, const Bmp_t* body, const Bmp_t* ink, const Bmp_t* dock, int portrait, int steam)
{
	if(gSampleSteam != steam)
	{
		for(int i = SCENE; i <= DOCK; ++i)
			Bmp_Free(&gSample[i]);
		Bmp_Free(&gSampleInk);
	}
	gSampleSteam = steam;
	gSampleTick = GetTicks();
	gSampleOrientation = portrait;
	gSampleNativeReader = 0;
	if(body && body->pixels)
	{
		if(!ink || !ink->pixels)
			Bmp_Free(&gSampleInk);
		else if(Resize(&gSampleInk, ink->w, ink->h, ink->mode))
			Blit_Copy(&gSampleInk, ink);
	}
	const Bmp_t* bitmaps[] = {scene, body, dock};
	for(int i = 0; i < (int)BGI_COUNTOF(bitmaps); ++i)
		if(bitmaps[i] && bitmaps[i]->pixels && Resize(&gSample[i], bitmaps[i]->w, bitmaps[i]->h, bitmaps[i]->mode))
			Blit_Copy(&gSample[i], bitmaps[i]);
}

void HudLayout_SampleReader(const Bmp_t* scene, const Bmp_t* dock, int portrait, int steam)
{
	HudLayout_Sample(scene, NULL, NULL, dock, portrait, steam);
	gSampleNativeReader = 1;
}

void HudLayout_SampleChoices(const Bmp_t* plate, int steam)
{
	if(plate && plate->pixels && Resize(&gSample[CHOICES], plate->w, plate->h, plate->mode))
	{
		Blit_Copy(&gSample[CHOICES], plate);
		gChoiceSampleSteam = steam;
	}
}

static void FreeTitleSample(void)
{
	for(int i = 0; i < ELEMENTS; ++i)
		Bmp_Free(&gTitleSample[i]);
	Bmp_Free(&gTitlePaper);
	gTitleSampleSteam = -1;
}

static int LoadChoiceSample(Bmp_t* choices, int steam)
{
	static const char* const names[] = {"1-1_0715_01-1", "1-1_0715_01-2"};
	enum { WIDTH = 760, ROW_HEIGHT = ROUTE_CHOICE_PLATE_ROW_HEIGHT };
	if(!Bmp_Alloc(choices, WIDTH, ROW_HEIGHT * BGI_COUNTOF(names), PM_ARGB32))
		return 0;
	Bmp_Clear(choices, NULL);
	for(int row = 0; row < (int)BGI_COUNTOF(names); ++row)
	{
		Bmp_t atlas = {0};
		int loaded = 0;
		if(!steam && !gMobileJapanese)
		{
			char override[48];
			snprintf(override, sizeof override, "Graphic\\CVTD\\%s", names[row]);
			loaded = Reading_LoadHudSampleArt(&atlas, NULL, override, 1);
		}
		if(!loaded)
			loaded = Reading_LoadHudSampleArt(&atlas, "data02999.arc", names[row], 1);
		if(!loaded || atlas.w % 3 != 0)
		{
			Bmp_Free(&atlas);
			Bmp_Free(choices);
			return 0;
		}
		Bmp_t normal = atlas;
		Bmp_Crop(&normal, &(Rect_t){0, 0, atlas.w / 3 - 1, atlas.h - 1});
		MobileViewport_t fit = MobileViewport_Fit(normal.w, normal.h,
			(MobileViewport_t){18, row * ROW_HEIGHT + 12, WIDTH - 36, ROW_HEIGHT - 24});
		Stamp(choices, &normal, fit);
		Bmp_Free(&atlas);
	}
	return 1;
}

static void PrepareTitleSample(int steam)
{
	if(gTitleSampleSteam != steam)
	{
		FreeTitleSample();
		gTitleSampleSteam = steam;
	}
	if((gEditorFromTitle || gSampleSteam != steam || !gSample[SCENE].pixels || !gSample[DIALOGUE].pixels || !gSample[DOCK].pixels) &&
		!gTitleSample[SCENE].pixels)
		Reading_BuildHudSample(steam, &gTitleSample[SCENE], &gTitleSample[DIALOGUE], &gTitleSample[DOCK]);
	if((gEditorFromTitle || gChoiceSampleSteam != steam || !gSample[CHOICES].pixels) && !gTitleSample[CHOICES].pixels)
		LoadChoiceSample(&gTitleSample[CHOICES], steam);
	if(!gTitlePaper.pixels)
		Reading_LoadHudSampleArt(&gTitlePaper, "sysgrp.arc", "SGMsgWnd990100", 1);
}

static const Bmp_t* EditorSample(int element)
{
	int edition = element == CHOICES ? gChoiceSampleSteam : gSampleSteam;
	const Bmp_t* sample = &gSample[element];
	if(!gEditorFromTitle && edition == gSteam && sample->pixels)
		return sample;
	return &gTitleSample[element];
}

static void ReleaseEditor(void)
{
	Bmp_Free(&gEditor);
	Bmp_Free(&gEditorPaper);
	Bmp_Free(&gShade);
	Bmp_Free(&gEditorSettings);
	gPhase = INACTIVE;
}

void HudLayout_Reset(void)
{
	HudLayout_CloseDrawer();
	ReleaseEditor();
	gSampleNativeReader = 0;
	gSampleSteam = -1;
	FreeTitleSample();
	Bmp_Free(&gGame);
	Bmp_Free(&gScratch);
	Bmp_Free(&gDialoguePlate);
	Bmp_Free(&gDrawerDock);
	Bmp_Free(&gDockFace);
	Bmp_Free(&gDockGlow);
	Bmp_Free(&gSteamDockBacking);
	Bmp_Free(&gSteamDockRail);
	Bmp_Free(&gSampleInk);
	for(int i = 0; i < ELEMENTS; ++i)
		Bmp_Free(&gSample[i]);
}

int HudLayout_Active(void) { return gPhase != INACTIVE; }

int HudLayout_Open(int steam, ReadingPrefs_t prefs)
{
	if(HudLayout_Active() || gSafe.width <= 0 || gSafe.height <= 0)
		return 0;
	for(int i = 0; i < PROFILES; ++i)
		for(int j = 0; j < ELEMENTS; ++j)
			gDraft[i][j] = atomic_load(&gSaved[i][j]);
	gSteam = steam;
	/* Config can hide the story windows before the editor opens. The
	 * captured scene survives that transition. */
	gEditorFromTitle = Reading_TitleOwns(PORTRAIT_SETTINGS_SERIAL) ||
		gSampleSteam != steam || !gSample[SCENE].pixels;
	PrepareTitleSample(steam);
	gEditorPrefs = prefs;
	gEditorReaderPreference = prefs.readerMode ? HUD_READER : HUD_DIALOGUE;
	gEditorMode = gEditorReaderPreference == HUD_DIALOGUE &&
		!gEditorFromTitle && gSampleSteam == steam && gSampleNativeReader ? HUD_SCRIPTED : gEditorReaderPreference;
	gSelected = DIALOGUE;
	gPadFocus = -1;
	gPadAdjusting = gPadPrompt = gPadPromptPress = 0;
	gSnap = 1;
	gToolsBelow = gEditorMode != HUD_DIALOGUE;
	gPreview = gSaveFailed = gResize = gPinchSpan = gApplyExit = 0;
	gDragging = gPressed = gGuideX = gGuideY = -1;
	gRepaint = 1;
	gPhase = OPENING;
	gStart = gNext = GetTicks();
	gMenu = HUD_EDITOR_SERIAL | ((gMenu + 1) & 0x0fffffffu);
	Present_RequestFull();
	return 1;
}

void HudLayout_Viewport(MobileViewport_t output, MobileViewport_t safe)
{
	if(memcmp(&output, &gOutput, sizeof output) || memcmp(&safe, &gSafe, sizeof safe))
	{
		HudLayout_ClearPadFocus();
		gOutput = output;
		gSafe = safe;
		gDragging = gPressed = gGuideX = gGuideY = -1;
		gPinchSpan = 0;
		gRepaint = 1;
	}
}

static void Fill(Bmp_t* b, MobileViewport_t area, uint32_t color)
{
	if(area.width > 0 && area.height > 0)
		Bmp_Fill(b, &(Rect_t){area.x, area.y, area.x + area.width - 1, area.y + area.height - 1}, color);
}

static void Outline(MobileViewport_t r, uint32_t color)
{
	Fill(&gEditor, (MobileViewport_t){r.x, r.y, r.width, 1}, color);
	Fill(&gEditor, (MobileViewport_t){r.x, r.y + r.height - 1, r.width, 1}, color);
	Fill(&gEditor, (MobileViewport_t){r.x, r.y, 1, r.height}, color);
	Fill(&gEditor, (MobileViewport_t){r.x + r.width - 1, r.y, 1, r.height}, color);
}

static int OnScreen(MobileViewport_t frame, MobileViewport_t area)
{
	return frame.x < area.x + area.width && frame.y < area.y + area.height &&
		frame.x + frame.width > area.x && frame.y + frame.height > area.y;
}

static int ResizeHandles(void)
{
	return gEditorMode != HUD_DIALOGUE && gSelected == DIALOGUE ? 8 : 4;
}

static const int kGripX[] = {-1, 1, -1, 1, 0, 0, -1, 1};
static const int kGripY[] = {-1, -1, 1, 1, -1, 1, 0, 0};

static MobileViewport_t Handle(MobileViewport_t frame, int index, int size)
{
	int x = frame.x + frame.width * (kGripX[index] + 1) / 2;
	int y = frame.y + frame.height * (kGripY[index] + 1) / 2;
	return (MobileViewport_t){x - size / 2, y - size / 2, size, size};
}

static int ReaderGrip(MobileViewport_t frame, int x, int y)
{
	enum { GRIP_MARGIN = 24 };
	for(int i = 0; i < 8; ++i)
		if(Contains(Handle(frame, i, 2 * GRIP_MARGIN), x, y))
			return i;
	if(x >= frame.x && x < frame.x + frame.width)
	{
		if(abs(y - frame.y) <= GRIP_MARGIN)
			return 4;
		if(abs(y - frame.y - frame.height) <= GRIP_MARGIN)
			return 5;
	}
	if(y >= frame.y && y < frame.y + frame.height)
	{
		if(abs(x - frame.x) <= GRIP_MARGIN)
			return 6;
		if(abs(x - frame.x - frame.width) <= GRIP_MARGIN)
			return 7;
	}
	return -1;
}

static void Stroke(int x1, int y1, int x2, int y2, uint32_t color)
{
	int steps = BGI_MAX(abs(x2 - x1), abs(y2 - y1));
	for(int i = 0; i <= steps; ++i)
	{
		int x = x1 + (x2 - x1) * i / BGI_MAX(1, steps);
		int y = y1 + (y2 - y1) * i / BGI_MAX(1, steps);
		Fill(&gEditor, (MobileViewport_t){x, y, 2, 2}, color);
	}
}

static void ToolIcon(int id, int x, int y, uint32_t ink)
{
	MobileViewport_t r = {x - 10, y - 7, 21, 15};
	switch(id)
	{
		case CHOOSE_SCENE:
			Outline(r, ink);
			Stroke(x - 6, y + 4, x - 1, y - 3, ink);
			Stroke(x - 1, y - 3, x + 6, y + 4, ink);
			break;
		case CHOOSE_CHOICES:
			for(int dy = -4; dy <= 4; dy += 8)
			{
				Outline((MobileViewport_t){x - 9, y + dy - 2, 5, 5}, ink);
				Stroke(x, y + dy, x + 8, y + dy, ink);
			}
			break;
		case CHOOSE_DIALOGUE:
		case CHOOSE_SCRIPTED:
		case CHOOSE_DOCK:
			Outline(r, ink);
			Stroke(x - 6, y, x + 6, y, ink);
			if(id == CHOOSE_DOCK || id == CHOOSE_SCRIPTED)
				Stroke(x - 6, y + 4, x + 6, y + 4, ink);
			if(id == CHOOSE_SCRIPTED)
				Stroke(x - 6, y - 4, x + 6, y - 4, ink);
			break;
		case MOVE:
			Stroke(x - 9, y, x + 9, y, ink);
			Stroke(x, y - 8, x, y + 8, ink);
			for(int side = -1; side <= 1; side += 2)
			{
				Stroke(x - 3, y + side * 5, x, y + side * 8, ink);
				Stroke(x + 3, y + side * 5, x, y + side * 8, ink);
				Stroke(x + side * 6, y - 3, x + side * 9, y, ink);
				Stroke(x + side * 6, y + 3, x + side * 9, y, ink);
			}
			break;
		case RESIZE:
			Stroke(x - 8, y + 8, x + 8, y - 8, ink);
			Stroke(x + 8, y - 8, x + 2, y - 8, ink);
			Stroke(x + 8, y - 8, x + 8, y - 2, ink);
			Stroke(x - 8, y + 8, x - 2, y + 8, ink);
			Stroke(x - 8, y + 8, x - 8, y + 2, ink);
			break;
		case SNAP:
			Stroke(x, y - 9, x, y + 9, ink);
			Stroke(x - 9, y, x + 9, y, ink);
			Outline((MobileViewport_t){x - 4, y - 4, 9, 9}, ink);
			break;
		case RESTORE:
		case RESET:
			Stroke(x - 9, y - 4, x + 5, y - 4, ink);
			Stroke(x + 5, y - 4, x + 9, y + 1, ink);
			Stroke(x + 9, y + 1, x + 5, y + 6, ink);
			Stroke(x + 5, y + 6, x - 2, y + 6, ink);
			Stroke(x - 9, y - 4, x - 4, y - 8, ink);
			Stroke(x - 9, y - 4, x - 4, y, ink);
			break;
		case PREVIEW:
			Stroke(x - 10, y, x, y - 6, ink);
			Stroke(x, y - 6, x + 10, y, ink);
			Stroke(x - 10, y, x, y + 6, ink);
			Stroke(x, y + 6, x + 10, y, ink);
			Fill(&gEditor, (MobileViewport_t){x - 2, y - 2, 5, 5}, ink);
			break;
		case TOOLS:
			Stroke(x - 9, y - 4, x + 9, y - 4, ink);
			Stroke(x - 5, y + (gToolsBelow ? 2 : 3), x, y + (gToolsBelow ? -2 : 8), ink);
			Stroke(x, y + (gToolsBelow ? -2 : 8), x + 5, y + (gToolsBelow ? 2 : 3), ink);
			break;
		case CANCEL:
			Stroke(x - 6, y - 6, x + 6, y + 6, ink);
			Stroke(x - 6, y + 6, x + 6, y - 6, ink);
			break;
		case APPLY:
			Stroke(x - 7, y, x - 2, y + 5, ink);
			Stroke(x - 2, y + 5, x + 8, y - 6, ink);
			break;
	}
}

static void ToolsRow(int left, int top, int height, int width, const int* ids, int n)
{
	static const MobileLabel_t labels[] = {
		{"Scene", "画面"}, {"Dialogue", "会話欄"}, {"Dock", "操作バー"}, {"Choices", "選択肢"},
		{"Scripted", "演出用"}, {"Move", "移動"}, {"Resize", "拡縮"}, {"Snap", "吸着"},
		{"Restore", "元に戻す"}, {"Preview", "プレビュー"}, {"Toolbar", "ツール"},
		{"Reset", "初期化"}, {"Cancel", "取消"}, {"Apply", "適用"}
	};
	for(int i = 0; i < n; ++i)
	{
		int id = ids[i];
		int x = left + i * width / n, right = left + (i + 1) * width / n;
		MobileLabel_t label = id == CHOOSE_DIALOGUE && gEditorReaderPreference == HUD_READER ?
			(MobileLabel_t){"Reader", "全画面"} : labels[id];
		gButtons[id] = (Button_t){{x + 3, top, right - x - 6, height}, label};
	}
}

static void PrepareTools(MobileViewport_t safe, int portrait)
{
	memset(gButtons, 0, sizeof gButtons);
	if(gPreview)
	{
		int width = portrait ? 150 : 96, height = portrait ? 78 : 38;
		gButtons[PREVIEW] = (Button_t){{safe.x + safe.width - width - 15, safe.y + 12, width, height}, {"Edit", "編集"}};
		return;
	}
	/* The editor is presented at the phone viewport's scale for either edition. */
	int rows = portrait ? 4 : 3;
	int row = BGI_MIN(portrait ? 82 : 40, (safe.height - 30) / (rows + 2));
	int width = BGI_MIN(safe.width - 22, safe.width * (portrait ? 96 : 68) / 100);
	int left = safe.x + (safe.width - width) / 2;
	int top = gToolsBelow ? safe.y + safe.height - rows * row - 13 : safe.y + 14;
	static const int targets[] = {CHOOSE_SCENE, CHOOSE_DIALOGUE, CHOOSE_SCRIPTED, CHOOSE_DOCK, CHOOSE_CHOICES, TOOLS};
	static const int options[] = {MOVE, RESIZE, SNAP, RESTORE, PREVIEW};
	static const int footer[] = {RESET, CANCEL, APPLY};
	if(portrait)
	{
		ToolsRow(left, top, row, width, targets, 3);
		top += row;
		ToolsRow(left, top, row, width, targets + 3, 3);
	}
	else
		ToolsRow(left, top, row, width, targets, BGI_COUNTOF(targets));
	ToolsRow(left, top + row, row, width, options, BGI_COUNTOF(options));
	int footerWidth = width * 85 / 100;
	int footerLeft = gEditorPrefs.leftHandControls ? left : left + width - footerWidth;
	ToolsRow(footerLeft, top + row * 2, row, footerWidth, footer, BGI_COUNTOF(footer));
}

static MobileViewport_t ToolsSlab(void)
{
	MobileViewport_t first = gButtons[CHOOSE_SCENE].rect, right = gButtons[TOOLS].rect;
	MobileViewport_t last = gButtons[APPLY].rect;
	return (MobileViewport_t){first.x - 5, first.y - 4, right.x + right.width - first.x + 10,
		last.y + last.height - first.y + 8};
}

static void PaintTools(int portrait)
{
	if(!gPreview)
	{
		MobileViewport_t slab = ToolsSlab();
		uint32_t shadow = gSteam ? 0x00132136 : 0x00241a2a;
		Rect_t area = {slab.x, slab.y, slab.x + slab.width - 1, slab.y + slab.height - 1};
		Bmp_t region = gEditor;
		Bmp_Crop(&region, &area);
		Blit_Dim(&region, &region, 168);
		Outline(slab, gSteam ? 0x00859aaf : 0x00b1a2a9);
		Fill(&gEditor, (MobileViewport_t){slab.x + 1, slab.y + 1, slab.width - 2, 2}, shadow);
	}
	for(int i = 0; i < BUTTONS; ++i)
	{
		MobileViewport_t r = gButtons[i].rect;
		if(!r.width)
			continue;
		int selectedTab = gSelected == DIALOGUE && gEditorMode == HUD_SCRIPTED ? CHOOSE_SCRIPTED : gSelected;
		int directPress = (gPreview || i == CANCEL) ? MobilePad_ActionHeld(PAD_BACK) :
			i == RESET ? MobilePad_ActionHeld(PAD_TITLE) : i == RESTORE ? MobilePad_ActionHeld(PAD_DOCK) : 0;
		int focus = i == gPadFocus && !gPreview;
		int pressed = directPress || i == gPressed || (focus && MobilePad_ConfirmHeld());
		int active = pressed || i == selectedTab || (i == SNAP && gSnap) ||
			(i == MOVE && !gResize) || (i == RESIZE && gResize);
		const Bmp_t* plate = SettingsPanel_HudPlate(pressed ? 2 : focus);
		MobileViewport_t paintedPlate = {0};
		if(plate && (i >= RESET || gPreview))
		{
			int height = BGI_MIN(r.height - 4, portrait ? 64 : 43);
			paintedPlate = (MobileViewport_t){r.x + 8, r.y + (r.height - height) / 2, r.width - 16, height};
			Stamp(&gEditor, plate, paintedPlate);
		}
		else if(active)
		{
			Fill(&gEditor, (MobileViewport_t){r.x + 3, r.y + r.height - 6, r.width - 6, 2},
				gSteam ? 0x006f8b93 : 0x00d4b4c3);
		}
		if(focus && !(plate && i >= RESET))
			PortraitPanel_PadAura(&gEditor, r, gSteam);
		uint32_t ink = plate && (i >= RESET || gPreview) ?
			(gSteam ? 0x001a3538 : FVHD_BUTTON_INK) : active ? 0x00fff8f2 : 0x00d9dce1;
		int iconX = r.x + (portrait ? 20 : 16), iconY = r.y + r.height / 2;
		uint32_t labelInk = plate && (i >= RESET || gPreview) ? 0x00ffffff : ink;
		MobilePadAction_t hint = gPreview || i == CANCEL ? PAD_BACK :
			i == RESET ? PAD_TITLE : i == RESTORE ? PAD_DOCK : focus ? PAD_CONFIRM : PAD_NO_ACTION;
		int binding = MobilePad_IsActive() ? MobilePad_GetBinding(hint) : PAD_UNBOUND;
		if(gSteam && paintedPlate.width > 0)
		{
			MobileViewport_t caption, glyph;
			int textWidth = SettingsPanel_HudLabelWidth(gButtons[i].text, paintedPlate.height);
			PortraitPanel_ButtonContent(paintedPlate, textWidth,
				binding == PAD_UNBOUND ? 0 : BGI_MIN(20, paintedPlate.height * 3 / 5), 0, &caption, &glyph);
			SettingsPanel_HudLabel(&gEditor, caption, gButtons[i].text, labelInk);
			if(glyph.width)
				PortraitPanel_PadGlyph(&gEditor, glyph, binding, ink);
			continue;
		}
		int size = BGI_MIN(r.height * 3 / 4, portrait ? 28 : 20);
		static const int footerIconWidths[] = {20, 14, 17};
		int iconWidth = binding != PAD_UNBOUND || i < RESET ? size : footerIconWidths[i - RESET];
		int gap = BGI_MAX(3, iconWidth / 4);
		int textWidth = SettingsPanel_HudLabelWidth(gButtons[i].text, r.height);
		textWidth = BGI_MAX(0, BGI_MIN(textWidth, r.width - iconWidth - gap - 8));
		int left = r.x + (r.width - iconWidth - gap - textWidth) / 2;
		iconX = left + iconWidth / 2;
		r.x = left + iconWidth + gap;
		r.width = textWidth;
		MobileViewport_t icon = {iconX - size / 2, iconY - size / 2, size, size};
		if(!PortraitPanel_PadGlyph(&gEditor, icon, binding, ink))
			ToolIcon(i, iconX, iconY, ink);
		SettingsPanel_HudLabel(&gEditor, r, gButtons[i].text, labelInk);
	}
}

static MobileViewport_t EditorDialogueFrame(const MobileViewport_t frames[ELEMENTS], MobileViewport_t safe, int portrait)
{
	MobileViewport_t paper = frames[DIALOGUE];
	int profile = Profile(portrait, gEditorMode);
	int bottom = gSteam ? (!gDraft[profile][DIALOGUE] ? gEditor.h : 0) :
		DialogueGlassBottom(safe, gEditor.h, gSteam, portrait, gEditorMode, paper);
	if(gEditorMode != HUD_DIALOGUE)
		return ReaderGlassFrame(paper, frames[DOCK], bottom);
	const Bmp_t* sample = EditorSample(DIALOGUE);
	if(gSteam && portrait && sample->pixels)
	{
		MobileViewport_t fit = MobileViewport_Fit(sample->w, sample->h, paper);
		fit.y = paper.y;
		return fit;
	}
	if(!gSteam)
		paper.height = bottom - paper.y;
	return paper;
}

static void EditorFrames(MobileViewport_t safe, int portrait, MobileViewport_t frames[ELEMENTS])
{
	Frames(safe, gSteam, portrait, gEditorMode, 1, frames);
	frames[DIALOGUE] = EditorDialogueFrame(frames, safe, portrait);
}

static void PaintSample(MobileViewport_t safe, int portrait)
{
	MobileViewport_t frames[ELEMENTS];
	Frames(safe, gSteam, portrait, gEditorMode, 1, frames);
	PrepareTools(safe, portrait);
	Bmp_Clear(&gEditor, NULL);
	const Bmp_t* scene = EditorSample(SCENE);
	if(!scene->pixels)
		scene = &gGfx->back;
	const Bmp_t* backdrop = Reading_SceneBackdrop(scene,
		(MobileViewport_t){0, 0, gEditor.w, gEditor.h}, frames[SCENE]);
	if(backdrop)
		Stamp(&gEditor, backdrop, (MobileViewport_t){0, 0, gEditor.w, gEditor.h});
	Stamp(&gEditor, scene, frames[SCENE]);
	if(gSelected == CHOICES)
	{
		MobileViewport_t box = frames[CHOICES];
		const Bmp_t* sample = EditorSample(CHOICES);
		if(sample->pixels)
			PaintChoices(&gEditor, sample, MobileViewport_Fit(sample->w, sample->h, box), portrait);
		else
			for(int i = 0; i < 2; ++i)
			{
				MobileViewport_t row = {box.x, box.y + i * box.height / 2, box.width, box.height * 2 / 5};
				const Bmp_t* plate = SettingsPanel_HudPlate(0);
				if(plate)
					Stamp(&gEditor, plate, row);
				else
					Outline(row, 0x00c4d2df);
				SettingsPanel_HudLabel(&gEditor, row, i ? (MobileLabel_t){"Choice 2", "選択肢 2"} : (MobileLabel_t){"Choice 1", "選択肢 1"}, 0x00ffffff);
			}
	}
	else
	{
		MobileViewport_t reader = EditorDialogueFrame(frames, safe, portrait);
		int pageMode = gEditorMode != HUD_DIALOGUE;
		int bottomVisible = reader.y + reader.height < gEditor.h;
		const Bmp_t* sample = EditorSample(DIALOGUE);
		if(pageMode && Resize(&gEditorPaper, reader.width, reader.height, PM_ARGB32))
		{
			/* The toolbar overlays the canvas. Lay out the passage in paper
			 * coordinates, then clip the composed paper at the viewport. */
			MobileViewport_t text = ReaderTextBounds(reader, frames[DOCK]);
			Bmp_Clear(&gEditorPaper, NULL);
			FullReader_PaintSample(&gEditorPaper, &gTitlePaper, text, gSteam, bottomVisible, !gEditorFromTitle, gEditorPrefs);
			Bmp_Blit(&gEditor, reader.x, reader.y, &gEditorPaper, 1, 0);
		}
		else if(sample->pixels)
		{
			MobileViewport_t body = !gSteam && !pageMode ? frames[DIALOGUE] : reader;
			PaintDialoguePlate(&gEditor, sample, body, reader.y + reader.height, gSteam || pageMode);
			if(gEditorFromTitle && !pageMode)
				Reading_PaintHudSampleDialogue(&gEditor, body, frames[DOCK], gSteam, portrait, gEditorPrefs);
			else if(!pageMode && sample == &gSample[DIALOGUE])
				Stamp(&gEditor, &gSampleInk, body);
		}
		else
		{
			Fill(&gEditor, reader, gSteam ? 0x00667c90 : 0x008d899e);
			Outline(reader, 0x00c4d2df);
			SettingsPanel_HudLabel(&gEditor, reader, (MobileLabel_t){"Dialogue preview", "会話サンプル"}, 0x00ffffff);
		}
	}
	const Bmp_t* dock = EditorSample(DOCK);
	if(dock->pixels)
		PaintDock(&gEditor, dock, frames[DOCK], gSteam, portrait, !gPreview);
	else
	{
		Fill(&gEditor, frames[DOCK], 0x00667c90);
		Outline(frames[DOCK], 0x00ccd2db);
		SettingsPanel_HudLabel(&gEditor, frames[DOCK],
			gSteam ? (MobileLabel_t){"SAVE   LOAD   AUTO   SKIP   OPTIONS   MENU", "操作バー"} :
			(MobileLabel_t){"SAVE   LOAD   AUTO   SKIP   CONFIG   MENU", "操作バー"}, 0x00ffffff);
	}
	if(!gPreview)
	{
		uint32_t line = gSteam ? 0x00b6d9e7 : 0x00dfc5cf;
		MobileViewport_t selected = gSelected == DIALOGUE ? EditorDialogueFrame(frames, safe, portrait) : frames[gSelected];
		Outline(selected, line);
		if(gResize)
			for(int i = 0; i < ResizeHandles(); ++i)
			{
				MobileViewport_t handle = Handle(selected, i, 12);
				Fill(&gEditor, handle, 0x0030404a);
				Outline(handle, line);
			}
		if(gGuideX >= 0)
			Fill(&gEditor, (MobileViewport_t){gGuideX, safe.y, 1, safe.height}, line);
		if(gGuideY >= 0)
			Fill(&gEditor, (MobileViewport_t){safe.x, gGuideY, safe.width, 1}, line);
		if(gSaveFailed || !OnScreen(selected, safe))
		{
			int top = gToolsBelow ? safe.y + 8 : safe.y + safe.height - 53;
			SettingsPanel_HudLabel(&gEditor, (MobileViewport_t){safe.x, top, safe.width, 45},
				gSaveFailed ? (MobileLabel_t){"Layout could not be saved", "レイアウトを保存できませんでした"} :
				(MobileLabel_t){"Off-screen  /  Restore", "画面外  /  元に戻す"}, 0x00ffffff);
		}
	}
	PaintTools(portrait);
}

static MobileViewport_t EditorSafe(int w, int h)
{
	return (MobileViewport_t){gSafe.x * w / gOutput.width, gSafe.y * h / gOutput.height,
		gSafe.width * w / gOutput.width, gSafe.height * h / gOutput.height};
}

const Bmp_t* HudLayout_Editor(const Bmp_t* settings, uint32_t settingsMenu, uint32_t* pixels, uint32_t* menu)
{
	if(!HudLayout_Active() || !gGfx || gOutput.width <= 0 || gOutput.height <= 0)
		return NULL;
	int portrait = gOutput.width < gOutput.height;
	MobileViewport_t canvas = HudLayout_Canvas(gOutput, portrait);
	int width = BGI_MIN(gOutput.width, portrait ? 1024 : 1280);
	if(width > canvas.width)
	{
		canvas.height = (int)((int64_t)width * gOutput.height / gOutput.width);
		canvas.width = width;
	}
	if(!Resize(&gEditor, canvas.width, canvas.height, PM_RGB32) ||
		!Resize(&gShade, canvas.width, canvas.height, PM_RGB32))
	{
		ReleaseEditor();
		return NULL;
	}
	uint32_t elapsed = GetTicks() - gStart;
	if(!Reading_MenuAnimationsEnabled())
		elapsed = FADE_MS;
	if(gPhase == CLOSING && elapsed >= FADE_MS)
	{
		int apply = gApplyExit;
		ReleaseEditor();
		if(apply)
			SettingsPanel_CloseAfterHud();
		return NULL;
	}
	if(gPhase == OPENING && elapsed >= FADE_MS)
	{
		gPhase = EDITING;
		gRepaint = 1;
	}
	MobileViewport_t safe = EditorSafe(canvas.width, canvas.height);
	static int paintedPress, paintedPadFamily, paintedWidth, paintedHeight;
	int press = MobilePad_ConfirmHeld() | (MobilePad_ActionHeld(PAD_BACK) << 1) |
		(MobilePad_ActionHeld(PAD_DOCK) << 2) | (MobilePad_ActionHeld(PAD_TITLE) << 3);
	int padFamily = MobilePad_IsActive() ? MobilePad_EffectiveFamily() : PAD_FAMILY_AUTO;
	if(gRepaint || gPhase != EDITING || paintedPress != press || paintedPadFamily != padFamily ||
		paintedWidth != canvas.width || paintedHeight != canvas.height)
	{
		PaintSample(safe, portrait);
		if(gPadPrompt)
			SettingsPanel_HudPrompt(&gEditor, safe, gPadPrompt, gPadPromptButtons,
				gPadPromptPress ? gPadPromptPress : MobilePad_ConfirmHeld() ? 1 : MobilePad_ActionHeld(PAD_BACK) ? 2 : 0);
		paintedWidth = canvas.width;
		paintedHeight = canvas.height;
		paintedPress = press;
		paintedPadFamily = padFamily;
		gRepaint = 0;
		++gPixels;
	}
	*pixels = HUD_EDITOR_SERIAL | (gPixels & 0x0fffffffu);
	*menu = gMenu;
	if(gPhase == EDITING || !Resize(&gEditorSettings, canvas.width, canvas.height, PM_RGB32))
		return &gEditor;
	Bmp_Clear(&gEditorSettings, NULL);
	if(settings && (portrait || PortraitPanel_IsLandscapeFullBleed(settingsMenu)))
		Stamp(&gEditorSettings, settings, canvas);
	else
	{
		MobileViewport_t fit = MobileViewport_Fit(1280, 960, safe);
		Stamp(&gEditorSettings, &gGfx->back, fit);
		if(settings && PortraitPanel_IsOrientation(settingsMenu))
			Stamp(&gEditorSettings, settings, fit);
	}
	int editorLevel = (int)elapsed * 256 / FADE_MS;
	if(gPhase == CLOSING)
		editorLevel = 256 - editorLevel;
	Blit_Copy(&gShade, &gEditorSettings);
	Blit_Blend(&gShade, &gEditor, 256 - editorLevel);
	return &gShade;
}

static void Command(int button, int portrait)
{
	switch(button)
	{
		case CHOOSE_SCENE: case CHOOSE_DOCK: case CHOOSE_CHOICES:
			gSelected = button; break;
		case CHOOSE_DIALOGUE: case CHOOSE_SCRIPTED:
			gSelected = DIALOGUE;
			gEditorMode = button == CHOOSE_SCRIPTED ? HUD_SCRIPTED : gEditorReaderPreference;
			break;
		case MOVE: gResize = 0; break;
		case RESIZE: gResize = 1; break;
		case SNAP: gSnap = !gSnap; break;
		case RESTORE: gDraft[EditorProfile(portrait)][gSelected] = 0; break;
		case PREVIEW: gPreview = !gPreview; break;
		case TOOLS: gToolsBelow = !gToolsBelow; break;
		case RESET: memset(gDraft[EditorProfile(portrait)], 0, sizeof gDraft[EditorProfile(portrait)]); break;
		case APPLY:
			if(!Save()) { gSaveFailed = 1; break; }
			gApplyExit = 1;
			/* fall through */
		case CANCEL:
			gPhase = CLOSING;
			gStart = gNext = GetTicks();
			break;
	}
}

static void EndGesture(void)
{
	gDragging = gPressed = gGuideX = gGuideY = gResizeGrip = -1;
	gPinchSpan = 0;
}

static void BeginGesture(int x, int y, int portrait, MobileViewport_t frame)
{
	gDragging = gSelected;
	gDragOrigin = Decode(gDraft[EditorProfile(portrait)][gSelected]);
	gDragFrame = frame;
	gDragX = x;
	gDragY = y;
}

static int Edge(int start, int width, int index)
{
	return start + index * width / 2;
}

static int SnapAxis(int start, int width, int origin, int span,
	const MobileViewport_t frames[ELEMENTS], int axis, int* guide)
{
	int delta = 0, distance = 11;
	*guide = -1;
	for(int target = -1; target < ELEMENTS; ++target)
	{
		if(target == gDragging || (target == CHOICES && gDragging != CHOICES))
			continue;
		int edge = target < 0 ? origin : axis ? frames[target].y : frames[target].x;
		int size = target < 0 ? span : axis ? frames[target].height : frames[target].width;
		for(int i = 0; i < 3; ++i)
			for(int j = 0; j < 3; ++j)
			{
				int at = Edge(edge, size, i);
				int shift = at - Edge(start, width, j);
				if(abs(shift) < distance)
				{
					distance = abs(shift);
					delta = shift;
					*guide = at;
				}
			}
	}
	return delta;
}

static void SaveGesture(Placement_t placement, MobileViewport_t safe, int portrait)
{
	if(gDragging == DIALOGUE && placement.size != gDragOrigin.size)
	{
		MobileViewport_t defaults[ELEMENTS];
		DefaultFrames(safe, gSteam, portrait, gEditorMode, defaults);
		MobileViewport_t body = Place(defaults[DIALOGUE], safe, Encode(gDragOrigin));
		int centerShift = 2 * (gDragFrame.y - body.y) + gDragFrame.height - body.height;
		placement.y -= (int)((int64_t)centerShift * (placement.size - gDragOrigin.size) * OFFSET_UNIT /
			(2 * gDragOrigin.size * safe.height));
	}
	placement.x = BGI_MAX(-OFFSET_LIMIT, BGI_MIN(OFFSET_LIMIT, placement.x));
	placement.y = BGI_MAX(-OFFSET_LIMIT, BGI_MIN(OFFSET_LIMIT, placement.y));
	gGuideX = gGuideY = -1;
	if(gSnap)
	{
		MobileViewport_t frames[ELEMENTS], defaults[ELEMENTS];
		EditorFrames(safe, portrait, frames);
		DefaultFrames(safe, gSteam, portrait, gEditorMode, defaults);
		MobileViewport_t proposed[ELEMENTS];
		memcpy(proposed, frames, sizeof proposed);
		MobileViewport_t box = Place(defaults[gDragging], safe, Encode(placement));
		if(gDragging == DIALOGUE)
		{
			proposed[DIALOGUE] = box;
			box = EditorDialogueFrame(proposed, safe, portrait);
		}
		int snapX = SnapAxis(box.x, box.width, safe.x, safe.width, frames, 0, &gGuideX);
		int snapY = SnapAxis(box.y, box.height, safe.y, safe.height, frames, 1, &gGuideY);
		if(!gResize)
		{
			placement.x = BGI_MAX(-OFFSET_LIMIT, BGI_MIN(OFFSET_LIMIT, placement.x + snapX * OFFSET_UNIT / safe.width));
			placement.y = BGI_MAX(-OFFSET_LIMIT, BGI_MIN(OFFSET_LIMIT, placement.y + snapY * OFFSET_UNIT / safe.height));
		}
		else
		{
			if(abs(snapX) > 3)
				gGuideX = -1;
			if(abs(snapY) > 3)
				gGuideY = -1;
		}
	}
	gDraft[EditorProfile(portrait)][gDragging] = Encode(placement);
}

static int ScaledSize(int size, double ratio)
{
	return (int)BGI_MAX(MIN_SIZE, BGI_MIN(MAX_SIZE, size * ratio + 0.5));
}

static void MoveOrResize(int x, int y, int portrait, MobileViewport_t safe)
{
	Placement_t place = gDragOrigin;
	if(gResizeGrip >= 0)
	{
		int horizontal = kGripX[gResizeGrip], vertical = kGripY[gResizeGrip];
		double dx = gDragFrame.width * horizontal, dy = gDragFrame.height * vertical;
		double growth = ((x - gDragX) * dx + (y - gDragY) * dy) / (dx * dx + dy * dy);
		place.size = ScaledSize(place.size, 1.0 + growth);
		double sizeDelta = (double)(place.size - gDragOrigin.size) / gDragOrigin.size;
		/* Resize proportionally around the opposite edge or corner. */
		place.x += (int)(dx * sizeDelta * OFFSET_UNIT / (2 * safe.width));
		place.y += (int)(dy * sizeDelta * OFFSET_UNIT / (2 * safe.height));
	}
	else if(gResize)
	{
		int cx = gDragFrame.x + gDragFrame.width / 2, cy = gDragFrame.y + gDragFrame.height / 2;
		double dx = gDragX - cx, dy = gDragY - cy;
		double distance = dx * dx + dy * dy;
		if(distance > 1.0)
			place.size = ScaledSize(place.size, ((x - cx) * dx + (y - cy) * dy) / distance);
	}
	else
	{
		place.x += (x - gDragX) * OFFSET_UNIT / safe.width;
		place.y += (y - gDragY) * OFFSET_UNIT / safe.height;
	}
	SaveGesture(place, safe, portrait);
}

static void RefreshEditor(void)
{
	gRepaint = 1;
	Present_RequestFull();
}

void HudLayout_ClearPadFocus(void)
{
	if(gPadAdjusting)
		gDraft[gPadProfile][gPadElement] = gPadOrigin;
	memset(gPadAxes, 0, sizeof gPadAxes);
	if(gPadFocus >= 0 || gPadAdjusting)
	{
		gPadFocus = -1;
		gPadAdjusting = 0;
		RefreshEditor();
	}
}

static void MoveByPad(double x, double y, double scale)
{
	int portrait = gOutput.width < gOutput.height;
	MobileViewport_t safe = EditorSafe(gEditor.w, gEditor.h);
	if(safe.width <= 0 || safe.height <= 0)
		return;
	gPadX = BGI_MAX(-OFFSET_LIMIT, BGI_MIN(OFFSET_LIMIT, gPadX + x * OFFSET_UNIT / safe.width));
	gPadY = BGI_MAX(-OFFSET_LIMIT, BGI_MIN(OFFSET_LIMIT, gPadY + y * OFFSET_UNIT / safe.height));
	gPadScale = BGI_MAX(MIN_SIZE, BGI_MIN(MAX_SIZE, gPadScale * (1.0 + scale)));
	int resize = gResize;
	gResize = !x && !y;
	gDragging = gPadElement;
	SaveGesture((Placement_t){(int)gPadX, (int)gPadY, (int)(gPadScale + 0.5)}, safe, portrait);
	gResize = resize;
	gDragging = -1;
	RefreshEditor();
}

int HudLayout_PadAxis(int axis, int value)
{
	if(!gPadAdjusting || (unsigned)axis >= BGI_COUNTOF(gPadAxes))
		return 0;
	gPadAxes[axis] = value;
	return 1;
}

int HudLayout_PadAdjusting(void)
{
	return gPadAdjusting;
}

static void ApplyControllerLayout(void)
{
	gSaveFailed = !Save();
}

static int LayoutDirty(void)
{
	for(int i = 0; i < PROFILES; ++i)
		for(int j = 0; j < ELEMENTS; ++j)
			if(gDraft[i][j] != atomic_load(&gSaved[i][j]))
				return 1;
	return 0;
}

static void CloseLayoutPrompt(int yes, int portrait)
{
	if(yes)
	{
		switch(gPadPrompt)
		{
			case EDITOR_RESTORE: Command(RESTORE, portrait); break;
			case EDITOR_RESET: memset(gDraft, 0, sizeof gDraft); break;
			case EDITOR_DISCARD: Command(CANCEL, portrait); break;
		}
	}
	gPadPrompt = gPadPromptPress = 0;
	RefreshEditor();
}

static void ControllerCommand(int button, int portrait)
{
	switch(button)
	{
		case APPLY:
			if(LayoutDirty())
				ApplyControllerLayout();
			break;
		case RESTORE:
			if(gDraft[EditorProfile(portrait)][gSelected])
				gPadPrompt = EDITOR_RESTORE;
			break;
		case RESET: gPadPrompt = EDITOR_RESET; break;
		case CANCEL:
			if(LayoutDirty())
				gPadPrompt = EDITOR_DISCARD;
			else
				Command(button, portrait);
			break;
		default: Command(button, portrait); break;
	}
}

void HudLayout_Pad(MobilePadAction_t action)
{
	if(gPhase != EDITING)
		return;
	int portrait = gOutput.width < gOutput.height;
	int profile = EditorProfile(portrait);
	if(gPadPrompt)
	{
		if(action == PAD_CONFIRM || action == PAD_BACK)
			CloseLayoutPrompt(action == PAD_CONFIRM, portrait);
		return;
	}
	if(gPadAdjusting)
	{
		if(action == PAD_BACK)
			gDraft[gPadProfile][gPadElement] = gPadOrigin;
		if(action == PAD_CONFIRM || action == PAD_BACK)
		{
			gPadAdjusting = 0;
			memset(gPadAxes, 0, sizeof gPadAxes);
			gGuideX = gGuideY = -1;
		}
		else if(action >= PAD_MOVE_UP && action <= PAD_MOVE_RIGHT)
		{
			int dx = (action == PAD_MOVE_RIGHT) - (action == PAD_MOVE_LEFT);
			int dy = (action == PAD_MOVE_DOWN) - (action == PAD_MOVE_UP);
			MoveByPad(gResize ? 0 : dx * 4, gResize ? 0 : dy * 4, gResize ? 0.036 * (dx - dy) : 0);
		}
	}
	else if(gPreview || action == PAD_BACK)
	{
		if(action == PAD_BACK || action == PAD_CONFIRM)
			ControllerCommand(gPreview ? PREVIEW : CANCEL, portrait);
	}
	else if(action == PAD_TITLE || action == PAD_DOCK)
	{
		gPadFocus = action == PAD_TITLE ? RESET : RESTORE;
		ControllerCommand(gPadFocus, portrait);
	}
	else if(action == PAD_PREVIOUS_PAGE || action == PAD_NEXT_PAGE)
	{
		static const int targets[] = {CHOOSE_SCENE, CHOOSE_DIALOGUE, CHOOSE_SCRIPTED, CHOOSE_DOCK, CHOOSE_CHOICES};
		int selected = gSelected == DIALOGUE && gEditorMode == HUD_SCRIPTED ? CHOOSE_SCRIPTED : gSelected;
		int index = 0, count = (int)BGI_COUNTOF(targets);
		while(index < count - 1 && targets[index] != selected)
			++index;
		gPadFocus = targets[(index + (action == PAD_NEXT_PAGE ? 1 : count - 1)) % count];
		Command(gPadFocus, portrait);
	}
	else if(action >= PAD_MOVE_UP && action <= PAD_MOVE_RIGHT)
	{
		MobileViewport_t buttons[BUTTONS];
		for(int i = 0; i < BUTTONS; ++i)
			buttons[i] = gButtons[i].rect;
		int next = MobilePad_NextRect(buttons, BUTTONS, gPadFocus, action);
		if(next >= 0)
			gPadFocus = next;
	}
	else if(action == PAD_CONFIRM && gPadFocus >= 0)
	{
		ControllerCommand(gPadFocus, portrait);
		if(gPadFocus == MOVE || gPadFocus == RESIZE)
		{
			gPadOrigin = gDraft[profile][gSelected];
			gPadProfile = profile;
			gPadElement = gSelected;
			Placement_t placement = Decode(gPadOrigin);
			MobileViewport_t frames[ELEMENTS];
			EditorFrames(EditorSafe(gEditor.w, gEditor.h), portrait, frames);
			gDragFrame = frames[gSelected];
			gDragOrigin = placement;
			gPadX = placement.x;
			gPadY = placement.y;
			gPadScale = placement.size;
			gPadMotionAt = GetTicks();
			memset(gPadAxes, 0, sizeof gPadAxes);
			gPadAdjusting = 1;
		}
	}
	else if(action == PAD_CONFIRM)
		gPadFocus = gSelected;
	RefreshEditor();
}

int HudLayout_Pointer(uint32_t serial, int phase, int x, int y)
{
	if(serial != gMenu || !HudLayout_Active())
		return 0;
	if(gPhase != EDITING || phase == CONFIG_POINTER_HOVER || gPinchSpan)
		return 1;
	int portrait = gOutput.width < gOutput.height;
	x = (int)((int64_t)x * gEditor.w / 65536);
	y = (int)((int64_t)y * gEditor.h / 65536);
	if(gPadPrompt)
	{
		int hit = Contains(gPadPromptButtons[0], x, y) ? 1 : Contains(gPadPromptButtons[1], x, y) ? 2 : 0;
		if(phase == CONFIG_POINTER_DOWN)
			gPadPromptPress = hit;
		else if(phase == CONFIG_POINTER_UP)
		{
			if(hit && hit == gPadPromptPress)
				CloseLayoutPrompt(hit == 1, portrait);
			gPadPromptPress = 0;
		}
		else if(phase == CONFIG_POINTER_CANCEL)
			gPadPromptPress = 0;
		RefreshEditor();
		return 1;
	}
	MobileViewport_t safe = EditorSafe(gEditor.w, gEditor.h);
	if(phase == CONFIG_POINTER_DOWN)
	{
		EndGesture();
		gPressAt = GetTicks();
		gHoldHaptic = 0;
		for(int i = 0; i < BUTTONS; ++i)
			if(Contains(gButtons[i].rect, x, y))
				gPressed = i;
		if(gPressed < 0 && !gPreview)
		{
			MobileViewport_t frames[ELEMENTS];
			EditorFrames(safe, portrait, frames);
			if(gResize && ResizeHandles() == 8)
			{
				MobileViewport_t frame = frames[gSelected];
				gResizeGrip = ReaderGrip(frame, x, y);
				if(gResizeGrip >= 0)
					BeginGesture(x, y, portrait, frame);
			}
			else if(gResize)
			{
				MobileViewport_t frame = frames[gSelected];
				int nearCenter = abs(x - frame.x - frame.width / 2) + abs(y - frame.y - frame.height / 2) < 8;
				if(Contains(frame, x, y) && !nearCenter)
					BeginGesture(x, y, portrait, frame);
				else
					for(int i = 0; i < ResizeHandles(); ++i)
						if(Contains(Handle(frame, i, 48), x, y))
						{
							BeginGesture(x, y, portrait, frame);
							break;
						}
			}
			else if(Contains(frames[gSelected], x, y) || !OnScreen(frames[gSelected], safe))
				BeginGesture(x, y, portrait, frames[gSelected]);
			else
				for(int i = DOCK; i >= SCENE; --i)
					if(Contains(frames[i], x, y))
					{
						gSelected = i;
						BeginGesture(x, y, portrait, frames[i]);
						break;
					}
		}
	}
	else if(gDragging >= 0 && (phase == CONFIG_POINTER_MOVE || phase == CONFIG_POINTER_UP))
		MoveOrResize(x, y, portrait, safe);
	gButtonInside = gPressed >= 0 && Contains(gButtons[gPressed].rect, x, y);
	if(phase == CONFIG_POINTER_UP && gButtonInside)
		Command(gPressed, portrait);
	if(phase == CONFIG_POINTER_UP || phase == CONFIG_POINTER_CANCEL)
		EndGesture();
	RefreshEditor();
	return 1;
}

int HudLayout_Pinch(uint32_t serial, int phase, int x, int y, int span)
{
	if(serial != gMenu || !HudLayout_Active())
		return 0;
	if(gPhase != EDITING || gPreview || gPadPrompt)
		return 1;
	int portrait = gOutput.width < gOutput.height;
	x = (int)((int64_t)x * gEditor.w / 65536);
	y = (int)((int64_t)y * gEditor.h / 65536);
	MobileViewport_t safe = EditorSafe(gEditor.w, gEditor.h);
	if(phase == CONFIG_POINTER_DOWN && span >= 256)
	{
		/* Once both fingers are down, the selected element owns the gesture. */
		MobileViewport_t frames[ELEMENTS];
		EditorFrames(safe, portrait, frames);
		gResize = 1;
		EndGesture();
		BeginGesture(x, y, portrait, frames[gSelected]);
		gPinchSpan = span;
	}
	else if(phase == CONFIG_POINTER_MOVE && gPinchSpan && span > 0)
	{
		Placement_t place = gDragOrigin;
		place.size = ScaledSize(place.size, (double)span / gPinchSpan);
		double change = 1.0 - (double)place.size / gDragOrigin.size;
		int cx = gDragFrame.x + gDragFrame.width / 2, cy = gDragFrame.y + gDragFrame.height / 2;
		place.x += (int)(x - gDragX + (gDragX - cx) * change) * OFFSET_UNIT / safe.width;
		place.y += (int)(y - gDragY + (gDragY - cy) * change) * OFFSET_UNIT / safe.height;
		SaveGesture(place, safe, portrait);
	}
	else if(phase == CONFIG_POINTER_UP || phase == CONFIG_POINTER_CANCEL)
		EndGesture();
	RefreshEditor();
	return 1;
}

int HudLayout_Back(void)
{
	if(!HudLayout_Active())
		return 0;
	if(gPhase == EDITING)
	{
		EndGesture();
		if(gPadPrompt)
			CloseLayoutPrompt(0, gOutput.width < gOutput.height);
		else
			Command(gPreview ? PREVIEW : CANCEL, gOutput.width < gOutput.height);
		RefreshEditor();
	}
	return 1;
}

void HudLayout_Update(uint32_t now)
{
	if(gPadAdjusting && now - gPadMotionAt >= 16)
	{
		double dt = BGI_MIN(50u, now - gPadMotionAt) / 1000.0;
		double l[4];
		for(int i = 0; i < 4; ++i)
		{
			int value = gPadAxes[i];
			l[i] = (value < 0 ? -1 : 1) * BGI_MAX(0, abs(value) - 9830) / 22938.0;
		}
		double scale = abs(gPadAxes[PAD_RX]) >= abs(gPadAxes[PAD_RY]) ? l[PAD_RX] : -l[PAD_RY];
		if(l[PAD_LX] || l[PAD_LY] || scale)
			MoveByPad(l[PAD_LX] * 240 * dt, l[PAD_LY] * 240 * dt, scale * 1.55 * dt);
		gPadMotionAt = now;
	}
	if(gPhase == EDITING && gPressed >= 0 && gButtonInside && !gHoldHaptic &&
		now - gPressAt >= PANEL_TOUCH_HOVER_MS)
	{
		gHoldHaptic = 1;
		TouchFeedback_Haptic(TOUCH_HAPTIC_HOLD);
	}
	if((gPhase == OPENING || gPhase == CLOSING) && (int32_t)(now - gNext) >= 0)
	{
		gNext = now + 16;
		Present_RequestFull();
	}
}
