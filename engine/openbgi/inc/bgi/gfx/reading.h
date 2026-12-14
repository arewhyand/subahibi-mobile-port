/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BGI_READING_H
#define BGI_READING_H

#include "bgi/gfx/dispobj.h"
#include "bgi/mobile_viewport.h"
#include "bgi/save_progress.h"
#include "bgi/mobile_pad.h"

struct Window;
struct ButtonPanel;

void Reading_Reset(void);
void Reading_ClearSpeakerCapture(void);
void Reading_StoryReplay(int active);
void Reading_RouteChoiceCommitted(void);
/* Values 1 and 2 belonged to the legacy artwork choices. */
enum { READING_BACKDROP_SOFT = 0, READING_BACKDROP_PLAIN = 3 };
enum { READING_ORIENTATION_AUTO, READING_ORIENTATION_LANDSCAPE, READING_ORIENTATION_PORTRAIT };
enum { READING_TEXT_SMALL, READING_TEXT_ORIGINAL, READING_TEXT_LARGE };
enum { READING_DOCK_CLASSIC, READING_DOCK_COMPACT, READING_DOCK_IMMERSIVE };
/* The first two stored values were the original Hold to Skip switch. */
enum { READING_HOLD_HIDE_WINDOW, READING_HOLD_SKIP, READING_HOLD_OPTIONS, READING_HOLD_SAVE };
enum { READING_VISUAL_STEPS = 9, READING_TINT_DEFAULT = 4 };

typedef struct ReadingPrefs
{
	unsigned char textSize, lineSpacing, backdrop, orientation, touchFeatherOff, tapAnywhereOff;
	unsigned char allowOtherAudio, confirmationsOff, dockStyle, holdAction, nextSwipe, backlogSwipe;
	unsigned char resumeOnLaunch, leftHandControls, readerMode, fullPageTint;
	unsigned char sceneDim, characterSpritesOff, saveProgress, storyHapticsOff, controllerVibrationOff, controlHapticsOff;
	unsigned char lowPower, menuAnimationsOff;
} ReadingPrefs_t;

ReadingPrefs_t Reading_DefaultPrefs(void);
ReadingPrefs_t Reading_GetPrefs(void);
int Reading_SavePrefs(ReadingPrefs_t prefs);
void Reading_LoadPrefs(void);
int Reading_Orientation(void);
int Reading_TouchFeatherEnabled(void);
int Reading_TapAnywhereEnabled(void);
int Reading_AllowsOtherAudio(void);
int Reading_AudioPreferenceReady(void);
int Reading_ConfirmationsEnabled(void);
int Reading_DockStyle(void);
int Reading_LowPowerEnabled(void);
int Reading_MenuAnimationsEnabled(void);
int Reading_LeftHandControls(void);
int Reading_BeginHold(void);
enum { READING_NEXT = 1, READING_BACKLOG, READING_HOLD_START, READING_HOLD_END, READING_GALLERY_ADVANCE };
int Reading_SwipeAction(int direction);
int Reading_WindowHidden(void);
int Reading_GestureAllowed(int x, int y);
int Reading_OptionsDialogueReady(DispObj_t* body);
void Reading_DrawCustomDialogue(const struct Window* window, Bmp_t* out, MobileViewport_t box,
	MobileViewport_t dock, int steam, int portrait, int preview);
void Reading_PaintHudSampleDialogue(Bmp_t* out, MobileViewport_t box, MobileViewport_t dock,
	int steam, int portrait, ReadingPrefs_t prefs);
int Reading_IsDialogue(const struct Window* window);
int Reading_SpeakerName(const struct Window* window, Rect_t* ink);
typedef struct ReadingSpeaker
{
	char name[160];
	int font, bold;
} ReadingSpeaker_t;
int Reading_PortraitSpeakerInk(const struct Window* window, Bmp_t* ink, int* top, ReadingSpeaker_t* speaker);
void Reading_CaptureSpeaker(const char* name, int font, int bold, uint32_t colour, const int32_t style[5]);
const char* Reading_ReaderSpeaker(const struct Window* window);
void Reading_CaptureHudSample(void);
void Reading_CaptureDockOptions(const struct ButtonPanel* panel, int button);
int Reading_HudInGame(void);
int Reading_PadDock(MobilePadAction_t action);
int Reading_PadDockFocus(void);
int Reading_DockFocus(const struct ButtonPanel* panel, int pointerFocus);
void Reading_PadDockScope(uint32_t scope);
void Reading_ClearPadDock(void);
int Reading_LoadHudSampleArt(Bmp_t* out, const char* archive, const char* name, int alpha);
int Reading_BuildHudSample(int steam, Bmp_t* scene, Bmp_t* dialogue, Bmp_t* dock);
int Reading_DialogueToolbar(int panelWidth, MobileViewport_t* authored, MobileViewport_t* displayed);
int Reading_ChoiceDockHit(MobileViewport_t source, int x, int y, int activate);
int Reading_LandscapeDockTap(int x, int y);
void Reading_LandscapeDockPoint(int* x, int* y);
void Reading_DialoguePoint(MobileViewport_t source, int* x, int* y);
void Reading_SteamToolbarPosition(const DispObj_t* object, int* x, int* y);
int Reading_DockMenuHit(int x, int y);
int Reading_DockMenuVisible(MobileViewport_t source);
void Reading_DockMenuPressed(int pressed);
int Reading_DockSlotAt(MobileViewport_t source, int x, int y);
void Reading_DockTouch(int phase, int slot);
int Reading_DockTapFeedback(int slot); // 1 if the tap provided feedback without a native action
int Reading_DockFeedback(int slot);
void Reading_DockMenuActivate(void);
/* A non-null source enables the authored portrait dialogue layer and receives its original input rectangle. */
const Bmp_t* Reading_Panel(uint32_t* serial, DispObj_t** window, uint32_t* menuSerial, MobileViewport_t* source);
MobileViewport_t Reading_StoryPicture(MobileViewport_t safe, int width, int height, int gap);
const Bmp_t* Reading_PresentationFrame(const Bmp_t* native);
void Reading_SceneSnapshot(const Bmp_t* target, int priority);
void Reading_FilterMenuSnapshot(int bitmap);
const Bmp_t* Reading_Artwork(DispObj_t* window);
const Bmp_t* Reading_SceneArtwork(const Bmp_t* artwork);

#define READING_BACKDROP_GRID 4
#define READING_LANDSCAPE_BACKDROP_SIDE 320
/* The scene's color field, stretched behind the artwork and dialogue by the host. */
const Bmp_t* Reading_SoftBackdrop(const Bmp_t* artwork);
const Bmp_t* Reading_SceneBackdrop(const Bmp_t* artwork, MobileViewport_t output, MobileViewport_t picture);
const Bmp_t* Reading_FeatherLandscapeEdges(const Bmp_t* artwork, const Bmp_t* backdrop,
	MobileViewport_t output, MobileViewport_t picture);
const Bmp_t* Reading_NativeBackdrop(MobileViewport_t output, MobileViewport_t picture);
/* Sample a movie frame independently of the cached scene palette. */
int Reading_MovieBackdrop(const Bmp_t* artwork, uint32_t colors[READING_BACKDROP_GRID * READING_BACKDROP_GRID]);

#endif
