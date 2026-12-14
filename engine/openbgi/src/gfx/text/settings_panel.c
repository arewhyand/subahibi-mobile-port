/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/display.h"
#include "bgi/engine.h"
#include "bgi/file.h"
#include "bgi/gfx/bmpmgr.h"
#include "bgi/gfx/bmpops.h"
#include "bgi/gfx/gfxmgr.h"
#include "bgi/gfx/hud_layout.h"
#include "bgi/gfx/portrait_panel.h"
#include "bgi/gfx/reading.h"
#include "bgi/gfx/touch_feedback.h"
#include "bgi/gfx/save_transfer_page.h"
#include "bgi/save_transfer.h"
#include "bgi/gfx/sprite.h"
#include "bgi/gfx/window.h"
#include "bgi/mobile_pad.h"
#include "bgi/mobile_scroll.h"
#include "bgi/panel.h"
#include "bgi/strutil.h"
#include "bgi/sys.h"
#include "bgi/sysobj/database.h"
#include "bgi/vm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	WIDTH = 720, TYPE = 27, PORTRAIT_CHOICE_TYPE = 24, HEADING_TYPE = 35, HEADER = 134, FOOT_HEIGHT = 96,
	LEFT = 37, RIGHT = WIDTH - LEFT, CONTROL_X = 306, ROW = 72, SECTION = 42,
	VOICES = 13, FOOTER = 14, MAX_VOICES = 11,
	TEXT_SIZE = 15, LINE_SPACING, BACKDROP, ORIENTATION, TOUCH_FEATHER, TAP_ANYWHERE, ALLOW_OTHER_AUDIO, CONFIRMATIONS, DOCK_STYLE, HOLD_ACTION, NEXT_SWIPE, BACKLOG_SWIPE,
	RESUME_ON_LAUNCH, LEFT_HAND_CONTROLS, READER_MODE, FULL_PAGE_TINT, SCENE_DIM, CHARACTER_SPRITES,
	SAVE_PROGRESS, STORY_HAPTICS, CONTROLLER_VIBRATION, CONTROL_HAPTICS, LOW_POWER, MENU_ANIMATIONS,
	CUSTOMIZE_LAYOUT, CONTROLLER_CONFIG, SAVE_TRANSFERS, RETURN_TO_SETUP, SETTINGS_ENTRY_COUNT,
	LAND_LIST_LEFT = 52, LAND_LIST_RIGHT = 1219, LAND_LIST_TOP = 154, LAND_PLATE_TOP = 284, LAND_HEADER_BOTTOM = 344, LAND_FOOTER_TOP = 818,
	LAND_CLIP_TOP = LAND_PLATE_TOP + 3, LAND_ROW = 56, LAND_WRAPPED_CHOICE_PADDING = 14, LAND_SUBPAGE_ROW = 58,
	LAND_TYPE = 31, LAND_HEADING_TYPE = 44, LAND_LOGO_CLEARANCE = LAND_HEADER_BOTTOM - 12 - LAND_LIST_TOP,
	LAND_PLATE_MARGIN = 16,
	VOICE_COLUMNS = 4, VOICE_WIDTH = 120, VOICE_HEIGHT = 159, VOICE_GAP = 15
};

static const uint32_t WHITE_INK = 0x00ffffff, MUTED_INK = 0x00b3b2ba;
static const uint32_t UNSELECTED_INK = 0x00757575;
enum { TEXT_LEFT, TEXT_CENTER, TEXT_RIGHT };
enum { STAMP_PLAIN, STAMP_OUTLINE };

typedef MobileLabel_t Label_t;

static const Label_t kLabels[] = {
	[1] = {"Window Transparency", "ウィンドウの透明度"},
	[2] = {"Message Display Speed", "文字表示速度"},
	[3] = {"Auto Mode Speed", "オートモード速度"},
	[4] = {"Text Skip Options", "スキップ設定"},
	[5] = {"Continue Skipping After Choices", "選択肢の後もスキップ"},
	[6] = {"Retain Auto Mode After Choices", "選択肢の後もオートモード"},
	[7] = {"Effects", "演出効果"},
	[8] = {"Voices Continue After Advancing", "クリック後も音声を再生"},
	[9] = {"Master Volume", "マスター音量"},
	[10] = {"Music", "音楽"},
	[11] = {"Sound Effects", "効果音"},
	[12] = {"Voices", "音声"},
	[VOICES] = {"Individual Character Voices", "キャラクター別音声"},
	[TEXT_SIZE] = {"Text Size", "文字サイズ"},
	[LINE_SPACING] = {"Line Spacing", "行間"},
	[BACKDROP] = {"Scene Backdrop", "シーンの余白"},
	[ORIENTATION] = {"Orientation", "画面の向き"},
	[TOUCH_FEATHER] = {"Touch Feedback", "タッチの反応"},
	[TAP_ANYWHERE] = {"Tap Anywhere to Advance", "どこでもタップで進む"},
	[ALLOW_OTHER_AUDIO] = {"Allow Other Audio", "他のアプリの音声を許可"},
	[CONFIRMATIONS] = {"Confirmations", "確認ダイアログ"},
	[DOCK_STYLE] = {"Dock Layout", "操作バー"},
	[LEFT_HAND_CONTROLS] = {"Left-Hand Controls", "左手用操作"},
	[HOLD_ACTION] = {"Hold Action", "長押し操作"},
	[NEXT_SWIPE] = {"Next Passage", "次の文章"},
	[BACKLOG_SWIPE] = {"Backlog", "バックログ"},
	[RESUME_ON_LAUNCH] = {"Resume at Launch", "起動時の動作"},
	[READER_MODE] = {"Reading Mode", "表示モード"},
	[FULL_PAGE_TINT] = {"Full Page Reader Tint", "全画面リーダーの色合い"},
	[SAVE_PROGRESS] = {"Progress Indicator", "進行状況の表示"},
	[STORY_HAPTICS] = {"Story Haptics", "物語の振動"},
	[LOW_POWER] = {"Low Power Mode", "低電力モード"},
	[MENU_ANIMATIONS] = {"Menu Animations", "メニューのアニメーション"},
	[CONTROL_HAPTICS] = {"Control Haptics", "操作の振動"},
	[CONTROLLER_VIBRATION] = {"Controller Vibration", "コントローラーの振動"},
	[SCENE_DIM] = {"Scene Dimming", "シーンの明るさ"},
	[CHARACTER_SPRITES] = {"Character Sprites", "立ち絵"},
	[CUSTOMIZE_LAYOUT] = {"Customize Layout", "レイアウト調整"},
	[CONTROLLER_CONFIG] = {"Controller Configuration", "コントローラー設定"},
	[SAVE_TRANSFERS] = {"Save Transfers", "セーブデータ管理"},
	[RETURN_TO_SETUP] = {"Return to Game Setup", "ゲームセットアップに戻る"}
};

static const Label_t kSkip[] = {{"Skip all", "すべて"}, {"Skip read text only", "既読のみ"}};
static const Label_t kYesNo[] = {{"Yes", "はい"}, {"No", "いいえ"}};
static const Label_t kOnOff[] = {{"On", "オン"}, {"Off", "オフ"}};
static const Label_t kHoldActions[] = {{"Hide Window", "ウィンドウ非表示"}, {"Show Options", "設定を開く"},
	{"Show Save\nMenu", "セーブ画面を開く"}, {"Skip", "スキップ"}};
static const uint8_t kHoldActionValues[] = {READING_HOLD_HIDE_WINDOW, READING_HOLD_OPTIONS, READING_HOLD_SAVE, READING_HOLD_SKIP};
static const Label_t kOffOn[] = {{"Off", "オフ"}, {"On", "オン"}};
static const Label_t kDockStyles[] = {{"Classic", "標準"}, {"Compact", "コンパクト"}, {"Immersive", "最小表示"}};
static const Label_t kSwipe[] = {{"Off", "オフ"}, {"Swipe Left", "左スワイプ"}, {"Swipe Right", "右スワイプ"}};
static const Label_t kLaunch[] = {{"Title", "タイトル"}, {"Resume", "再開"}};
static const Label_t kReaderMode[] = {{"Dialogue", "会話欄"}, {"Full Page", "全画面"}};
static const Label_t kSaveProgress[] = {
	[SAVE_PROGRESS_OFF] = {"Off", "オフ"},
	[SAVE_PROGRESS_CURRENT_PLAYTHROUGH] = {"Current\nplaythrough", "現在の進行度"},
	[SAVE_PROGRESS_CHAPTER_COMPLETION] = {"Chapter\ncompletion", "章の達成度"}
};
static const Label_t kTextSizes[] = {{"Small", "小"}, {"Default", "標準"}, {"Large", "大"}};
static const Label_t kSpacing[] = {{"Compact", "狭い"}, {"Default", "標準"}, {"Relaxed", "広い"}};
static const Label_t kBackdrop[] = {{"Plain", "黒"}, {"Soft Colors", "シーンの色"}};
static const Label_t kOrientation[] = {
	[READING_ORIENTATION_AUTO] = {"Auto", "自動"},
	[READING_ORIENTATION_LANDSCAPE] = {"Landscape", "横画面"},
	[READING_ORIENTATION_PORTRAIT] = {"Portrait", "縦画面"}
};
static const Label_t kFooter[] = {{"OK", "決定"}, {"CANCEL", "キャンセル"}, {"RESET", "初期化"}};
static const int kPlaybackRows[] = {1, 2, 3, 4, 5, 6, 7, 8};
static const int kAudioRows[] = {9, 10, 11, 12, ALLOW_OTHER_AUDIO};
static const int kReadingRows[] = {READER_MODE, TEXT_SIZE, LINE_SPACING, FULL_PAGE_TINT, SAVE_PROGRESS, CUSTOMIZE_LAYOUT};
static const int kScreenRows[] = {SCENE_DIM, CHARACTER_SPRITES, BACKDROP, ORIENTATION};
static const int kControlsRows[] = {TOUCH_FEATHER, CONTROL_HAPTICS, TAP_ANYWHERE, HOLD_ACTION, DOCK_STYLE, LEFT_HAND_CONTROLS, NEXT_SWIPE,
	BACKLOG_SWIPE, CONTROLLER_VIBRATION, CONTROLLER_CONFIG};
static const int kGeneralRows[] = {CONFIRMATIONS, RESUME_ON_LAUNCH, LOW_POWER, MENU_ANIMATIONS, STORY_HAPTICS};
static const int kToolsRows[] = {
	SAVE_TRANSFERS,
#if defined(__ANDROID__) || defined(BGI_APPLE)
	RETURN_TO_SETUP,
#endif
};

static const struct ConfigSection
{
	Label_t label;
	const int* rows;
	int count;
} kSections[] = {
	{{"Playback", "再生"}, kPlaybackRows, BGI_COUNTOF(kPlaybackRows)},
	{{"Audio", "オーディオ"}, kAudioRows, BGI_COUNTOF(kAudioRows)},
	{{"Reading", "閲覧"}, kReadingRows, BGI_COUNTOF(kReadingRows)},
	{{"Screen", "画面"}, kScreenRows, BGI_COUNTOF(kScreenRows)},
	{{"Controls", "操作"}, kControlsRows, BGI_COUNTOF(kControlsRows)},
	{{"General", "一般"}, kGeneralRows, BGI_COUNTOF(kGeneralRows)},
	{{"Tools", "ツール"}, kToolsRows, BGI_COUNTOF(kToolsRows)}
};

enum {
	PLAYBACK_SECTION, AUDIO_SECTION, READING_SECTION,
	CONFIG_SECTION_COUNT = BGI_COUNTOF(kSections),
	PORTRAIT_HEADING = 56, LAND_HEADING = 60
};

typedef struct ConfigListLayout
{
	int heading[BGI_COUNTOF(kSections)], row[SETTINGS_ENTRY_COUNT], height[SETTINGS_ENTRY_COUNT], end;
} ConfigListLayout_t;

static ConfigListLayout_t gPortraitList, gLandscapeList;
static int LandscapeChoiceRowHeight(int group);

static void MeasureConfigList(ConfigListLayout_t* list, int firstSection, int headingHeight, int rowHeight, int voiceHeight)
{
	int y = 0;
	for(int i = firstSection; i < BGI_COUNTOF(kSections); ++i)
	{
		list->heading[i] = y;
		y += headingHeight;
		for(int j = 0; j < kSections[i].count; ++j)
		{
			int group = kSections[i].rows[j];
			list->row[group] = y;
			list->height[group] = rowHeight == LAND_ROW ? LandscapeChoiceRowHeight(group) : rowHeight;
			y += list->height[group];
		}
		if(i == AUDIO_SECTION)
			y += voiceHeight;
	}
	list->end = y;
}

static int ConfigEntryAt(const ConfigListLayout_t* list, int firstSection, int y)
{
	if(y < 0 || y >= list->end)
		return 0;
	for(int i = firstSection; i < BGI_COUNTOF(kSections); ++i)
	{
		const struct ConfigSection* section = &kSections[i];
		int relative = y - list->row[section->rows[0]];
		if(relative < 0)
			return 0;
		for(int j = 0; j < section->count; ++j)
		{
			int group = section->rows[j];
			if(y < list->row[group] + list->height[group])
				return group;
		}
	}
	return 0;
}

typedef struct SettingState
{
	int32_t art[FOOTER + 1][MAX_VOICES];
	int32_t selected[FOOTER + 1];
	int32_t square[2];
	ReadingPrefs_t mobile;
} SettingState_t;

enum { TRANSPARENCY_GUIDE, SPEED_GUIDE, VOLUME_GUIDE, GUIDE_COUNT };

static ButtonPanel_t* gPanel;
static Window_t* gConfigWindow;
static Bmp_t gSheet, gChrome, gContent, gMutedContent, gRooftop, gGlyph, gLandscapeSheet;
static Bmp_t gConfigWatermark, gConfigLogo, gScaledConfigLogo;
static MobileViewport_t gConfigLogoArea;
static Bmp_t gLandscapeOriginal, gLandscapeRows;
static Bmp_t gLandscapeBackdropArt;
static Bmp_t gWideConfigChrome;
static int gPortraitChromeLeftHand, gLandscapeChromeLeftHand, gWideChromeLeftHand;
static MobileViewport_t gWideConfigSafe;
static int gWideConfigLeft, gWideConfigGap, gWideConfigVoiceOffset;
static Bmp_t gTransferLandscapeChrome, gTransferLandscapeScreen, gTransferButton[3];
static Bmp_t gSubpageBackArt;
static int gSubpageBackLoaded, gSubpageClicked;
static uint32_t gSubpageClickTime;
static struct
{
	Bmp_t source, blended;
	uint32_t tick, elapsed, next;
} gSubpageFade;
static struct { MobileViewport_t box; int action; } gTransferHits[BGI_MAX(TRANSFER_BUTTONS + 3, PAD_BUTTONS + 4)];
static int gTransferHitCount, gTransferPressed, gTransferHover, gTransferHighlight, gTransferDirty;
static uint32_t gTransferDownAt;
enum { CONTROLLER_CLOSED, CONTROLLER_HOME, CONTROLLER_FAMILY, CONTROLLER_BINDING, CONTROLLER_MANUAL };
enum { CONTROLLER_BACK = 1, CONTROLLER_SHOW_FAMILY, CONTROLLER_VIBRATION_ON, CONTROLLER_VIBRATION_OFF, CONTROLLER_RESTORE,
	CONTROLLER_CAPTURE, CONTROLLER_CANCEL_CAPTURE, CONTROLLER_SHOW_MANUAL, CONTROLLER_UNASSIGN,
	CONTROLLER_RESTORE_YES, CONTROLLER_RESTORE_NO, CONTROLLER_BIND_FIRST,
	CONTROLLER_FAMILY_FIRST = CONTROLLER_BIND_FIRST + PAD_SKIP - PAD_CONFIRM + 1,
	CONTROLLER_BUTTON_FIRST = CONTROLLER_FAMILY_FIRST + PAD_FAMILY_GENERIC + 1 };
static struct
{
	int page, restore, restoreFocus;
	MobilePadAction_t binding;
	MobilePadFamily_t renderedDetectedFamily;
	Label_t message;
} gController;
static Bmp_t gCaptions[VOICES + 1], gGuides[GUIDE_COUNT][2], gHeadingGlyph;
static FontRaster_t* gFont;
static FontRaster_t* gHeadingFont;
static FontRaster_t* gChoiceFont;
static Bmp_t gChoiceGlyph;
static int gSteam;
static ReadingPrefs_t gDraft;
static SettingState_t gPainted, gResting, gOpened;
enum { SETTINGS_PROMPT_NONE, SETTINGS_PROMPT_DISCARD, SETTINGS_PROMPT_RESET, SETTINGS_PROMPT_SETUP };
static int gSettingsPrompt, gSettingsPromptPressed, gSettingsPromptConfirmed, gSaveNativeConfig, gConfigClosing;
static int gSettingsPromptDecision;
static uint32_t gSettingsPromptDecisionAt;
static MobileViewport_t gSettingsPromptButtons[2];
static uint32_t gSettingsPromptDownAt;
static int gSettingsPromptHold;
static MobileViewport_t gOutput, gSafe;
static int gCompositionGap;
static int gOffsets[FOOTER + 1], gCounts[FOOTER + 1];
static int gTop, gListTop, gFoot, gBodyHeight, gScroll, gDrawnScroll, gSafeTop, gSafeBottom;
static int gPaintedContent, gVoiceY;
static int gMutedBuilt, gPortraitArt, gConfigArtKey = -1, gLandscapeScroll;
static int gLandscapeRowsReady, gLandscapeOriginalReady, gLandscapeFocus;
static SettingState_t gLandscapePainted, gLandscapeOriginalState;
static uint32_t gOrientationSerial, gOrientationPixels, gWheelMuteUntil;
enum { PORTRAIT_SCROLLBAR_X = WIDTH - 27, SCROLLBAR_REST = 100, SCROLLBAR_BRIGHT = 240, SCROLLBAR_RISE_MS = 95,
	SCROLLBAR_DIM_MS = 180, SCROLLBAR_IDLE_MS = 1000, SCROLLBAR_HIDE_MS = 170 };
static struct
{
	uint32_t changedAt, nextFrame;
	int active, opacity, from;
} gScrollBar;
static int gReadyLogged;
static uint32_t gIdentity = PORTRAIT_SETTINGS_SERIAL, gPixels = PORTRAIT_SETTINGS_SERIAL;
static uint32_t gResetProc;
static Bmp_t gFadeUnderlay, gFadeSheet;
static enum { CONFIG_NO_FADE, CONFIG_WAIT_FADE, CONFIG_FADE_IN, CONFIG_FADE_OUT } gConfigFade;
static uint32_t gFadeHandle;
enum { OPTIONS_FADE_MS = 150, OPTIONS_RETURN_WAIT_MS = 1600 };
static int gOptionsOpening, gOptionsUnderlayIsDialogue;
static uint32_t gOptionsFadeTick, gOptionsFadeElapsed, gOptionsFadeNext;
static struct
{
	Bmp_t sheet, dialogue, frame;
	uint32_t requestedAt, tick, elapsed, next, serial;
	int opacity, live;
} gOptionsReturn;
static int gLastOpacity = 256;
static int gFadeReported;
enum { CONFIG_IDLE, CONFIG_PRESSED, CONFIG_SLIDING, CONFIG_SCROLLING, CONFIG_SCROLLBAR, CONFIG_IGNORED };
enum { SLIDER_TRAIL_STEPS = 3, SLIDER_TRAIL_MS = 150 };
typedef struct SliderTrail
{
	uint32_t at;
	int option;
} SliderTrail_t;
static struct
{
	int mode, x, y, lastY, group, option;
	int footer, footerInside;
	uint32_t downAt;
	MobileViewport_t track;
	int sliderHaptic;
} gConfigPointer;
static MobileScroll_t gConfigMomentum;
static uint32_t gConfigMomentumScope;
static struct
{
	int group, count;
	uint32_t next;
	SliderTrail_t trail[SLIDER_TRAIL_STEPS];
} gSliderTrail;
static int gFooterActivation;  /* Index plus one, or zero when idle. */
static int gFooterHover;
static uint32_t gFooterActivationTime;
static int gPendingSliderGroup, gPendingSliderOption;
static int gPointerRepaint, gPaintedControllerPress;
static struct
{
	int group, editing, option;
	int footer, transfer;
	uint32_t scrollUntil;
} gPadSettings;
static int Decide(int group, int option);
static void SetOption(int group, unsigned char option);
static int InitializeConfigTypeface(FontRaster_t** font, Bmp_t* glyph, int type);
static void PaintPadFocus(Bmp_t* sheet);
static void RedrawPadSettings(void);
static MobileViewport_t PadNativeSettingCell(int group, int option);
static MobileViewport_t PadSettingRow(int group);
static int LandscapeControlsX(void);
static MobileViewport_t LandscapeStepTrack(int y);
static MobileViewport_t SliderScreenTrack(int group, int count);
static void RecordSliderTrail(int group, int previous, int option);
static void ResetSubpageFade(void);
static void BeginSubpageFade(void);
static const Bmp_t* BlendSubpage(const Bmp_t* page);
void SettingsPanel_ClearPadFocus(void);

void SettingsPanel_CompositionGap(int gap)
{
	gCompositionGap = gap;
}

void SettingsPanel_Viewport(MobileViewport_t output, MobileViewport_t safe)
{
	if(memcmp(&gOutput, &output, sizeof output) || memcmp(&gSafe, &safe, sizeof safe))
	{
		SettingsPanel_ResetReturn();
		ResetSubpageFade();
		Bmp_Free(&gWideConfigChrome);
		Bmp_Free(&gLandscapeSheet);
		gOrientationSerial = (gOrientationSerial + 1) & 0x001fffffu;
		gTransferDirty = 1;
		gTransferPressed = gTransferHover = gTransferHighlight = 0;
		gSubpageClicked = 0;
		gSettingsPromptPressed = 0;
		gSliderTrail.count = 0;
		if(gConfigPointer.mode != CONFIG_IDLE)
		{
			memset(&gConfigPointer, 0, sizeof gConfigPointer);
			gPendingSliderGroup = 0;
			gPointerRepaint = 1;
		}
	}
	gOutput = output;
	gSafe = safe;
}

int SettingsPanel_InPortrait(void)
{
	return gOutput.width > 0 && gOutput.width < gOutput.height;
}

static void Fill(Bmp_t* bitmap, int x, int y, int w, int h, uint32_t color)
{
	const Rect_t rect = {x, y, x + w - 1, y + h - 1};
	Bmp_Fill(bitmap, &rect, color);
}

static int TextWidthWithTracking(const char* text, const FontRaster_t* font, int tracking)
{
	int line = 0, widest = 0, letters = 0;
	for(const char* ch = text; *ch; )
	{
		if(*ch == '\n')
		{
			widest = BGI_MAX(widest, line);
			line = letters = 0;
			++ch;
			continue;
		}
		int length = SjisIsLead((uint8_t)*ch) && ch[1] ? 2 : 1;
		int advance = OS_FontCharAdvance(font->os, ch, length);
		if(letters++)
			line += tracking * gAaScale;
		line += advance > 0 ? advance : gAaScale * font->size / 3;
		ch += length;
	}
	return (BGI_MAX(widest, line) + gAaScale - 1) / gAaScale;
}

static int TextWidth(const char* text, const FontRaster_t* font)
{
	return TextWidthWithTracking(text, font, 0);
}

static int StampEdgeSafe(Bmp_t* dst, const Bmp_t* src, MobileViewport_t fit, int treatment);

/* The native caption strips are painted white with a dark rim and a soft
 * shadow. Build the same layers from one font mask and stamp the result
 * through the same alpha-aware resampler used by those strips. */
static void PaintCaptionInk(Bmp_t* ink, uint32_t color)
{
	static const uint8_t stroke[3][3] = {{0, 0, 0}, {0, 194, 110}, {0, 110, 0}};
	static const uint8_t blur[] = {1, 2, 3, 2, 1};
	uint8_t* coverage = BGI_Alloc((size_t)ink->w * ink->h);
	for(int y = 0; y < ink->h; ++y)
		for(int x = 0; x < ink->w; ++x)
			coverage[y * ink->w + x] = ink->pixels[y * ink->pitch + x * 4 + 3];
	for(int y = 0; y < ink->h; ++y)
	{
		uint32_t* to = (uint32_t*)(ink->pixels + y * ink->pitch);
		for(int x = 0; x < ink->w; ++x)
		{
			int fill = coverage[y * ink->w + x], edge = 0, shadow = 0;
			for(int dy = BGI_MAX(-3, -y); dy <= BGI_MIN(2, ink->h - y - 1); ++dy)
				for(int dx = BGI_MAX(-3, -x); dx <= BGI_MIN(2, ink->w - x - 1); ++dx)
				{
					int sample = coverage[(y + dy) * ink->w + x + dx];
					int ax = abs(dx), ay = abs(dy);
					if(ax + ay == 1)
						edge = BGI_MAX(edge, sample);
					else if(ax <= 2 && ay <= 2)
					{
						int weight = !ax || !ay ? 100 : stroke[ay][ax];
						edge = BGI_MAX(edge, sample * weight / 255);
					}
					if(dx < 2 && dy < 2)
						shadow += sample * blur[dx + 3] * blur[dy + 3];
				}
			int shade = edge + (255 - edge) * shadow / ((gSteam ? 81 : 64) * 255);
			int alpha = fill + (255 - fill) * shade / 255;
			to[x] = (uint32_t)alpha << 24;
			if(alpha)
				for(int shift = 0; shift < 24; shift += 8)
					to[x] |= ((color >> shift & 255u) * fill / alpha) << shift;
		}
	}
	BGI_Free(coverage);
}

static const char* ConfigLabelText(Label_t label, char sjis[96])
{
	return MobileLabel_Text(label, sjis, 96);
}

static int DrawConfigInk(Bmp_t* bitmap, int x, int y, int w, int h, const char* text, uint32_t color,
	int align, int outline, FontRaster_t* font, Bmp_t* glyph, int tracking)
{
	int height = (strchr(text, '\n') ? 2 : 1) * font->size + 6;
	Bmp_t ink;
	if(!*text || w <= 0 || h <= 0 || !Bmp_Alloc(&ink, TextWidthWithTracking(text, font, tracking) + 9, height, PM_ARGB32))
		return x;
	Bmp_Clear(&ink, NULL);
	const Rect_t line = {3, 3, ink.w - 3, ink.h - 4};
	PortraitPanel_LabelTracked(&ink, font, glyph, text, &line, 0, outline ? WHITE_INK : color, tracking);
	if(outline)
		PaintCaptionInk(&ink, color);
	MobileViewport_t fit = {x, y + (h - ink.h) / 2, ink.w, ink.h};
	if(ink.w > w || ink.h > h)
		fit = MobileViewport_Fit(ink.w, ink.h, (MobileViewport_t){x, y, w, h});
	fit.x = x + (align == TEXT_RIGHT ? w - fit.width : align == TEXT_CENTER ? (w - fit.width) / 2 : 0);
	if(fit.width == ink.w && fit.height == ink.h)
		Bmp_Blit(bitmap, fit.x, fit.y, &ink, 1, 0);
	else
		StampEdgeSafe(bitmap, &ink, fit, STAMP_PLAIN);
	int end = fit.x + fit.width - 4 * fit.width / ink.w;
	Bmp_Free(&ink);
	return end;
}

static int DrawConfigText(Bmp_t* bitmap, int x, int y, int w, int h, Label_t label, uint32_t color,
	int align, int outline, FontRaster_t* font, Bmp_t* glyph)
{
	char sjis[96];
	return DrawConfigInk(bitmap, x, y, w, h, ConfigLabelText(label, sjis), color, align, outline, font, glyph, 0);
}

static int Text(Bmp_t* bitmap, int x, int y, int w, int h, Label_t label, uint32_t color, int align)
{
	return DrawConfigText(bitmap, x, y, w, h, label, color, align, 1, gFont, &gGlyph);
}

static void StampArt(Bmp_t* dst, const Bmp_t* source, MobileViewport_t cell)
{
	MobileViewport_t fit = MobileViewport_Fit(source->w, source->h, cell);
	if(fit.width && fit.height)
		PortraitPanel_Stamp(dst, source, fit.x, fit.y, fit.width, fit.height);
}

/* The engine's desktop resampler deliberately samples a transparent pixel
 * past the last row and column. Clamping the sliced art keeps the original
 * strokes intact. Filter the colours with alpha to keep matte pixels out
 * of the ink and dark rims. */
static int StampEdgeSafe(Bmp_t* dst, const Bmp_t* src, MobileViewport_t fit, int treatment)
{
	if(fit.width <= 0 || fit.height <= 0)
		return 0;
	if(src->bpp != 4)
		return PortraitPanel_Stamp(dst, src, fit.x, fit.y, fit.width, fit.height);
	Bmp_t scaled;
	if(!Bmp_Alloc(&scaled, fit.width, fit.height, PM_ARGB32))
		return 0;
	for(int y = 0; y < fit.height; ++y)
	{
		int fy = BGI_MAX(0, ((2 * y + 1) * src->h * 128 / fit.height) - 128);
		int sy = fy >> 8;
		uint32_t* to = (uint32_t*)(scaled.pixels + y * scaled.pitch);
		for(int x = 0; x < fit.width; ++x)
		{
			int fx = BGI_MAX(0, ((2 * x + 1) * src->w * 128 / fit.width) - 128);
			int sx = fx >> 8;
			unsigned a = 0, rgb[3] = {0};
			for(int j = 0; j < 2; ++j)
				for(int i = 0; i < 2; ++i)
				{
					const uint8_t* from = src->pixels + BGI_MIN(sy + j, src->h - 1) * src->pitch +
						BGI_MIN(sx + i, src->w - 1) * 4;
					unsigned weight = (i ? fx & 255 : 256 - (fx & 255)) *
						(j ? fy & 255 : 256 - (fy & 255));
					weight *= src->mode == PM_ARGB32 ? from[3] : 255;
					a += weight;
					for(int c = 0; c < 3; ++c)
						rgb[c] += from[c] * weight;
				}
			to[x] = a ? ((a + 32768) >> 16) << 24 | ((rgb[2] + a / 2) / a) << 16 |
				((rgb[1] + a / 2) / a) << 8 | (rgb[0] + a / 2) / a : 0;
		}
	}
	if(treatment == STAMP_OUTLINE)
	{
		Bmp_t rim;
		if(Bmp_Alloc(&rim, scaled.w + 2, scaled.h + 2, PM_ARGB32))
		{
			Bmp_Clear(&rim, NULL);
			for(int y = 0; y < scaled.h; ++y)
				for(int x = 0; x < scaled.w; ++x)
					if(scaled.pixels[y * scaled.pitch + x * 4 + 3] >= 150)
						Fill(&rim, x, y, 3, 3, 0xff151419u);
			Bmp_Blit(dst, fit.x - 1, fit.y - 1, &rim, 1, 0);
			Bmp_Free(&rim);
		}
	}
	int ok = Bmp_Blit(dst, fit.x, fit.y, &scaled, 1, 0) == 0;
	Bmp_Free(&scaled);
	return ok;
}

int PortraitPanel_StampEdges(Bmp_t* dst, const Bmp_t* src, MobileViewport_t fit)
{
	return StampEdgeSafe(dst, src, fit, STAMP_PLAIN);
}

static int StampButtonWidth(Bmp_t* dst, int id, MobileViewport_t cell, int leftAligned)
{
	Bmp_t source;
	if(id < 0 || !BmpMgr_GetInfo(gPanelBmpMgr, &source, id))
		return 0;
	MobileViewport_t fit = MobileViewport_Fit(source.w, source.h, cell);
	if(leftAligned)
		fit.x = cell.x;
	if(!fit.width || !fit.height)
		return 0;
	if(fit.width == source.w && fit.height == source.h)
		return Bmp_Blit(dst, fit.x, fit.y, &source, source.mode == PM_ARGB32 ? 1 : 0, 0) == 0 ? fit.width : 0;
	return StampEdgeSafe(dst, &source, fit, STAMP_PLAIN) ? fit.width : 0;
}

static int ColorRange(const uint8_t* pixel)
{
	return BGI_MAX(pixel[0], BGI_MAX(pixel[1], pixel[2])) -
		BGI_MIN(pixel[0], BGI_MIN(pixel[1], pixel[2]));
}

static int Nearby(const uint8_t* mask, int w, int h, int x, int y)
{
	for(int dy = BGI_MAX(0, y - 3); dy <= BGI_MIN(h - 1, y + 3); ++dy)
		for(int dx = BGI_MAX(0, x - 3); dx <= BGI_MIN(w - 1, x + 3); ++dx)
			if(mask[dy * w + dx])
				return 1;
	return 0;
}

/* The original static captions and range guides are baked into the Config
 * background. Isolate their light ink and dark outline in the known text
 * bands of the active edition's frame. Never store the cropped art on disk. */
static void CutCaption(Bmp_t* caption, const Rect_t* crop)
{
	Bmp_t part = gConfigWindow->frame;
	Bmp_Crop(&part, crop);
	if(!Bmp_Alloc(caption, part.w, part.h, PM_ARGB32))
		return;
	int count = part.w * part.h;
	uint8_t* ink = BGI_Alloc((size_t)count * 2);
	uint8_t* outline = ink + count;
	for(int y = 0; y < part.h; ++y)
		for(int x = 0; x < part.w; ++x)
		{
			const uint8_t* pixel = part.pixels + y * part.pitch + x * 4;
			int high = BGI_MAX(pixel[0], BGI_MAX(pixel[1], pixel[2]));
			int spread = ColorRange(pixel);
			int index = y * part.w + x;
			ink[index] = high - spread >= (gSteam ? 178 : 161) && spread <= 56;
			outline[index] = high <= (gSteam ? 150 : 68) && spread <= (gSteam ? 82 : 25);
		}
	int pixels = 0, left = part.w, right = -1;
	for(int y = 0; y < part.h; ++y)
	{
		uint32_t* to = (uint32_t*)(caption->pixels + y * caption->pitch);
		for(int x = 0; x < part.w; ++x)
		{
			const uint8_t* from = part.pixels + y * part.pitch + x * 4;
			int spread = ColorRange(from);
			int alpha = BGI_MAX(0, 255 - spread * 5);
			if(!Nearby(ink, part.w, part.h, x, y) ||
				(!gSteam && !Nearby(outline, part.w, part.h, x, y)))
				alpha = 0;
			to[x] = (uint32_t)alpha << 24 | (uint32_t)from[2] << 16 | (uint32_t)from[1] << 8 | from[0];
			pixels += alpha != 0;
			if(alpha > 56)
			{
				left = BGI_MIN(left, x);
				right = BGI_MAX(right, x);
			}
		}
	}
	BGI_Free(ink);
	if(pixels < 32 || right < left)
	{
		Bmp_Free(caption);
		return;
	}
	left = BGI_MAX(0, left - 1);
	right = BGI_MIN(part.w - 1, right + 1);
	Bmp_t tight;
	if((left || right < part.w - 1) && Bmp_Alloc(&tight, right - left + 1, part.h, PM_ARGB32))
	{
		Bmp_t view = *caption;
		const Rect_t bounds = {left, 0, right, part.h - 1};
		Bmp_Crop(&view, &bounds);
		Blit_Copy(&tight, &view);
		Bmp_Free(caption);
		*caption = tight;
	}
}

static void LoadConfigArt(void)
{
	static const int steamTop[] = {198, 235, 272, 309, 346, 383, 420, 457, 494, 531, 568, 605, 642};
	static const Rect_t steamGuides[GUIDE_COUNT][2] = {
		{{510, 206, 633, 230}, {988, 206, 1104, 230}},
		{{510, 243, 585, 264}, {792, 243, 867, 264}},
		{{510, 501, 581, 524}, {952, 501, 1045, 524}}
	};
	if(gSteam && gMobileJapanese)
	{
		for(int group = 1; group <= VOICES; ++group)
		{
			int y = steamTop[group - 1];
			const Rect_t crop = {101, y - 1, 502, y + 29};
			CutCaption(&gCaptions[group], &crop);
		}
		for(int guide = 0; guide < GUIDE_COUNT; ++guide)
			for(int side = 0; side < 2; ++side)
				CutCaption(&gGuides[guide][side], &steamGuides[guide][side]);
	}
}

static int StampCaption(Bmp_t* dst, const Bmp_t* caption, MobileViewport_t cell, int right)
{
	if(!caption->pixels)
		return 0;
	MobileViewport_t fit = MobileViewport_Fit(caption->w, caption->h, cell);
	int x = right ? cell.x + cell.width - fit.width : cell.x;
	fit.x = x;
	return StampEdgeSafe(dst, caption, fit, STAMP_PLAIN);
}

/* Choose the matching unlettered rooftop from the mounted game archives.
 * The frame's top left sky distinguishes the pink and blue Config art. */
static int ConfigHasPinkSky(const Bmp_t* frame)
{
	const uint8_t* corner = frame->pixels + frame->pitch * 12 + 6 * 4;
	return corner[2] > corner[0] + 20;
}

static int LoadRooftopArt(const char* image, Bmp_t* art)
{
	const char* archive = "data02910.arc";
	const uint32_t bytes = 16 + 1280 * 960 * 3;
	uint8_t* raw = BGI_Alloc(bytes);
	int ok = LoadFileRangeDecoded(raw, archive, image, 0, bytes) == 0 &&
		raw[0] == 0 && raw[1] == 5 && raw[2] == 192 && raw[3] == 3 && raw[4] == 24 && !raw[5];
	if(ok)
	{
		uint8_t* unpacked = BGI_Alloc(bytes);
		ok = RawImage_Unpack(unpacked, raw) && Bmp_Alloc(art, 1280, 960, PM_RGB32);
		if(ok)
		{
			const uint8_t* from = unpacked + 16;
			for(int y = 0; y < art->h; ++y)
			{
				uint32_t* to = (uint32_t*)(art->pixels + y * art->pitch);
				for(int x = 0; x < art->w; ++x, from += 3)
					to[x] = from[0] | (uint32_t)from[1] << 8 | (uint32_t)from[2] << 16;
			}
		}
		BGI_Free(unpacked);
	}
	BGI_Free(raw);
	return ok;
}

static int LoadRooftop(const Bmp_t* frame)
{
	return LoadRooftopArt(ConfigHasPinkSky(frame) ? "bg1015d" : "bg1015a", &gRooftop);
}

static void StampFeather(Bmp_t* dst, MobileViewport_t cell)
{
	enum { LAST_ROW = 116, FRAME_WIDTH = 1280 };
	const Rect_t header = {0, 40, gSteam ? 370 : 337, LAST_ROW};
	Bmp_t original = gConfigWindow->frame;
	Bmp_t frame = original;
	Bmp_Crop(&frame, &header);
	Bmp_t art;
	if(!Bmp_Alloc(&art, frame.w, frame.h, PM_ARGB32))
		return;
	/* The authored Save header repeats the feather over a darker matte.
	 * Steam moves it 32 pixels to the right in Options. */
	const uint32_t bytes = 16 + FRAME_WIDTH * (LAST_ROW + 1) * 4;
	uint8_t* save = BGI_Alloc(bytes);
	int shift = gSteam ? 32 : 0;
	int sameFeather = LoadFileRangeDecoded(save, "sysgrp.arc", "SGUsDtWnd990000", 0, bytes) == 0 &&
		save[0] == 0 && save[1] == 5 && save[2] == 192 && save[3] == 3 && save[4] == 32 && !save[5] &&
		!save[6] && !save[7];
	if(sameFeather && gSteam)
	{
		int match = 0, total = 0;
		for(int row = 57; row <= 95; row += 4)
			for(int x = 240; x < 306; x += 4)
			{
				const uint8_t* a = original.pixels + row * original.pitch + x * 4;
				const uint8_t* b = save + 16 + (row * FRAME_WIDTH + x - shift) * 4;
				match += abs(a[0] - b[0]) + abs(a[1] - b[1]) + abs(a[2] - b[2]) < 28;
				total++;
			}
		sameFeather = match * 4 >= total * 3;
	}
	else
	{
		for(int check = 61; sameFeather && check <= 92; check += 10)
			sameFeather = memcmp(save + 16 + (check * FRAME_WIDTH + 219) * 4,
				original.pixels + check * original.pitch + 219 * 4, 72 * 4) == 0;
	}
	for(int row = 0; row < art.h; ++row)
	{
		int nativeY = row + header.t;
		uint32_t* to = (uint32_t*)(art.pixels + row * art.pitch);
		for(int x = 0; x < art.w; ++x)
		{
			const uint8_t* from = frame.pixels + row * frame.pitch + x * 4;
			int corner = BGI_MIN(nativeY - 54, 105 - nativeY);
			int inset = BGI_MAX(0, 4 - 2 * corner);
			if(corner >= 0 && x <= 314 - inset)
			{
				to[x] = 0xff000000u | (uint32_t)from[2] << 16 | (uint32_t)from[1] << 8 | from[0];
				continue;
			}
			to[x] = 0;
			int head = gSteam ? 234 : 213;
			int top = nativeY < 54 && nativeY >= (gSteam ? 47 : 44) && x >= head - 4 && x < head + 29;
			int tailTop = gSteam ? 94 + BGI_MAX(0, x - 315) / 4 : 100 + BGI_MAX(0, x - 311) / 5;
			int tail = x >= (gSteam ? 283 : 276) && nativeY >= tailTop &&
				nativeY <= (gSteam ? 112 + BGI_MAX(0, x - 330) / 7 : 111);
			if(!top && !tail)
				continue;
			/* The two originals agree where the Steam feather ends.
			 * Mask the adjoining Save plate edge and cloud behind the stem. */
			int stemAlpha = 255;
			if(gSteam && tail)
			{
				if(x > 349 || nativeY > (x <= 306 ? 108 : 112))
					continue;
				if(x >= 326)
				{
					int distance = abs(nativeY * 4 - (414 + x - 326));
					stemAlpha = BGI_MAX(0, BGI_MIN(255, (12 - distance) * 64));
				}
			}
			const uint8_t* saveRow = save + 16 + nativeY * FRAME_WIDTH * 4;
			if(sameFeather)
				from = saveRow + (x - shift) * 4;
			int shade = BGI_MIN(from[0], BGI_MIN(from[1], from[2]));
			int threshold = sameFeather ? 111 : gSteam ? 149 : 185;
			int alpha = BGI_MIN(255, BGI_MAX(0, (shade - threshold) * 4 - ColorRange(from) * 2));
			if(gSteam && sameFeather && x - shift <= 313 && nativeY >= 54 && nativeY <= 105)
			{
				const uint8_t* plate = saveRow + 184 * 4;
				int base = BGI_MIN(plate[0], BGI_MIN(plate[1], plate[2]));
				alpha = BGI_MIN(255, BGI_MAX(0, (shade - base - 7) * 510 / BGI_MAX(30, 255 - base)));
			}
			if(!sameFeather && !gSteam && !top)
				alpha = alpha * BGI_MAX(0, 4 - abs(nativeY - (107 + (x - 311) / 5))) / 4;
			alpha = alpha * stemAlpha / 255;
			int gray = BGI_MIN(255, shade + (255 - alpha) / 2 + 7);
			to[x] = (uint32_t)alpha << 24 | (uint32_t)gray * 0x00010101u;
		}
	}
	BGI_Free(save);
	Bmp_t localized = {0};
	Bmp_t title = art;
	if(gMobileJapanese)
	{
		/* The Latin label includes a pale outline. Continue the ribbon's
		 * scanline through both the outline and the ink, short of the feather. */
		for(int y = 19; y <= 58; ++y)
		{
			uint32_t* row = (uint32_t*)(art.pixels + y * art.pitch);
			for(int x = 20; x <= 222; ++x)
				row[x] = row[7];
		}
		Bmp_Crop(&title, &(Rect_t){0, 0, 201, art.h - 1});
		if(PortraitPanel_LocalizedButtonArt(&localized, &title,
			(Rect_t){22, 26, 170, 52}, "設定", PAD_UNBOUND, 0, FVHD_BUTTON_INK))
			Bmp_Blit(&art, 0, 0, &localized, 0x80, 0);
	}
	Bmp_Free(&localized);
	StampEdgeSafe(dst, &art, MobileViewport_Fit(art.w, art.h, cell), 0);
	Bmp_Free(&art);
}

/* The original Config frame has already flattened the logo, including its
 * halftone edge, onto the desktop sky. Use that edge to locate the logo,
 * then remove the original sky colour before compositing over portrait art. */
static int CutLogo(Bmp_t* logo, Bmp_t native, int steam)
{
	const Rect_t region = steam ? (Rect_t){829, 21, 1257, 156} : (Rect_t){865, 11, 1272, 189};
	Bmp_t frame = native;
	Bmp_Crop(&frame, &region);
	Bmp_t art;
	if(!Bmp_Alloc(&art, frame.w, frame.h, PM_ARGB32))
		return 0;
	int count = frame.w * frame.h;
	uint8_t* seed = BGI_Alloc((size_t)count * 2);
	uint8_t* grown = seed + count;
	for(int row = 0; row < frame.h; ++row)
		for(int x = 0; x < frame.w; ++x)
		{
			const uint8_t* from = frame.pixels + row * frame.pitch + x * 4;
			int light = BGI_MIN(from[0], BGI_MIN(from[1], from[2]));
			seed[row * frame.w + x] = light > 110 && ColorRange(from) < 100 &&
				(x >= 14 || row + region.t < 129 || row + region.t > 137);
		}
	for(int row = 0; row < frame.h; ++row)
		for(int x = 0; x < frame.w; ++x)
		{
			int hit = 0;
			for(int dy = BGI_MAX(0, row - 5); !hit && dy <= BGI_MIN(frame.h - 1, row + 5); ++dy)
				for(int dx = BGI_MAX(0, x - 5); !hit && dx <= BGI_MIN(frame.w - 1, x + 5); ++dx)
					hit = seed[dy * frame.w + dx];
			grown[row * frame.w + x] = (uint8_t)hit;
		}
	for(int row = 0; row < frame.h; ++row)
	{
		int nativeY = row + region.t;
		const uint8_t* scan = native.pixels + nativeY * native.pitch;
		const uint8_t* left = scan + (steam ? 817 : 848) * 4;
		const uint8_t* right = scan + 1279 * 4;
		uint32_t* to = (uint32_t*)(art.pixels + row * art.pitch);
		for(int x = 0; x < frame.w; ++x)
		{
			int nativeX = x + region.l;
			const uint8_t* from = scan + nativeX * 4;
			/* The bar includes tiny light lettering on nearly black ink.
			 * Its opaque interior can be copied directly from the frame. */
			if((steam && nativeX >= 851 && nativeX <= 1202 && nativeY >= 129 && nativeY <= 138) ||
				(!steam && nativeX >= 880 && nativeX <= 1214 && nativeY >= 161 && nativeY <= 171))
			{
				to[x] = 0xff000000u | (uint32_t)from[2] << 16 | (uint32_t)from[1] << 8 | from[0];
				continue;
			}
			int supported = 1;
			for(int dy = BGI_MAX(0, row - 3); supported && dy <= BGI_MIN(frame.h - 1, row + 3); ++dy)
				for(int dx = BGI_MAX(0, x - 3); supported && dx <= BGI_MIN(frame.w - 1, x + 3); ++dx)
					if(!grown[dy * frame.w + dx])
						supported = 0;
			to[x] = 0;
			if(!supported)
				continue;
			int base[3], alpha = 0;
			/* Inside the old glass panel, compare with the same row of glass.
			 * The rightmost part of the mark extends outside the panel. */
			int blend = nativeY < 130 ? x * 256 / (frame.w - 1) :
				BGI_MAX(0, BGI_MIN(256, (nativeX - 1216) * 12));
			for(int c = 0; c < 3; ++c)
			{
				base[c] = (left[c] * (256 - blend) + right[c] * blend) >> 8;
				int delta = from[c] - base[c];
				int span = delta >= 0 ? 255 - base[c] : base[c];
				alpha = BGI_MAX(alpha, (abs(delta) - 9) * 344 / BGI_MAX(28, span));
			}
			/* The line of glass between the FVHD lettering and subtitle
			 * shares the red channel of the bare panel on the same row. */
			if(!steam && nativeX >= 960 && nativeX <= 1205 && nativeY >= 144 && nativeY <= 159 &&
				abs(from[2] - left[2]) <= 8)
				alpha = 0;
			alpha = BGI_MIN(255, alpha);
			if(alpha)
			{
				uint32_t ink = (uint32_t)alpha << 24;
				for(int c = 0; c < 3; ++c)
				{
					int straight = base[c] + (from[c] - base[c]) * 255 / alpha;
					ink |= (uint32_t)BGI_MAX(0, BGI_MIN(255, straight)) << (8 * c);
				}
				to[x] = ink;
			}
		}
	}
	BGI_Free(seed);
	*logo = art;
	return 1;
}

/* The clover title has a larger copy of the same mark, printed over blue
 * sky. Its white outline encloses the colored ink, while the halftone dots
 * outside the outline are white ink mixed with that sky. */
enum { FVHD_TITLE_WIDTH = 1280, FVHD_LOGO_TOP = 40, FVHD_LOGO_LEFT = 339, FVHD_LOGO_HEIGHT = 271 };

int SettingsPanel_ExtractFvhdTitleLogo(Bmp_t* logo, const Bmp_t* frame)
{
	enum { TOP = FVHD_LOGO_TOP, LEFT = FVHD_LOGO_LEFT, WIDTH = 608, HEIGHT = FVHD_LOGO_HEIGHT,
		PITCH = FVHD_TITLE_WIDTH * 3 };
	if(frame->pitch != PITCH || frame->bpp != 3 || frame->h < TOP + HEIGHT ||
		!Bmp_Alloc(logo, WIDTH, HEIGHT, PM_ARGB32))
		return 0;
	const uint8_t* region = frame->pixels + TOP * PITCH + LEFT * 3;
	enum { OPEN, INK, VISITED };
	uint8_t* mask = BGI_Alloc(WIDTH * HEIGHT);
	int* queue = BGI_Alloc(WIDTH * HEIGHT * sizeof *queue);
	for(int y = 0; y < HEIGHT; ++y)
		for(int x = 0; x < WIDTH; ++x)
		{
			const uint8_t* px = region + y * PITCH + x * 3;
			mask[y * WIDTH + x] = px[2] >= 208 || px[0] <= 222 ? INK : OPEN;
		}
	for(int i = 0; i < WIDTH * HEIGHT; ++i)
	{
		if(mask[i] != OPEN)
			continue;
		int count = 1, colored = 0, edge = 0;
		queue[0] = i;
		mask[i] = VISITED;
		for(int head = 0; head < count; ++head)
		{
			int at = queue[head], x = at % WIDTH, y = at / WIDTH;
			const uint8_t* px = region + y * PITCH + x * 3;
			colored += px[0] < 238 || (px[1] > 155 && px[0] < 249);
			edge |= x == 0 || x + 1 == WIDTH || y == 0 || y + 1 == HEIGHT;
			int adjacent[] = {x ? at - 1 : at, x + 1 < WIDTH ? at + 1 : at,
				y ? at - WIDTH : at, y + 1 < HEIGHT ? at + WIDTH : at};
			for(int d = 0; d < 4; ++d)
			{
				int next = adjacent[d];
				if(mask[next] == OPEN)
				{
					mask[next] = VISITED;
					queue[count++] = next;
				}
			}
		}
		if(!edge && colored * 4 >= count)
			for(int j = 0; j < count; ++j)
				mask[queue[j]] = INK;
	}
	for(int y = 0; y < HEIGHT; ++y)
		for(int x = 0; x < WIDTH; ++x)
		{
			const uint8_t* px = region + y * PITCH + x * 3;
			uint8_t* dst = logo->pixels + y * logo->pitch + x * 4;
			int skyRed = 255, skyGreen = 95;
			for(int dy = BGI_MAX(0, y - 20); dy <= BGI_MIN(HEIGHT - 1, y + 20); dy += 2)
			{
				const uint8_t* sample = region + dy * PITCH + x * 3;
				if(sample[0] >= 242 && sample[0] - sample[1] >= 98 &&
					sample[2] < 52 && sample[2] < skyRed)
				{
					skyRed = sample[2];
					skyGreen = sample[1];
				}
			}
			if(skyRed == 255)
				skyRed = 0;
			/* The gaps in the white dot pattern can be enclosed by ink as
			 * well. Reject colors that still follow the local sky matte. */
			int matteGreen = skyGreen + (255 - skyGreen) * (px[2] - skyRed) / (255 - skyRed);
			int matte = px[0] >= 239 && px[0] - px[2] > 14 &&
				(px[0] - px[1] >= 109 || abs(px[1] - matteGreen) <= 31);
			int sx = LEFT + x, sy = TOP + y;
			/* Counters in the large square character and the gap beneath it
			 * contain only halftone. Their blue is the source sky. */
			int dotField = (sx >= 805 && sx <= 831 &&
				((sy >= 111 && sy <= 140) || (sy >= 160 && sy <= 189))) ||
				(sx >= 775 && sx <= 828 && sy >= 223 && sy <= 251);
			if(dotField && px[0] - px[2] > 14)
				matte = 1;
			if(mask[y * WIDTH + x] == INK && !matte && (px[2] < 208 || px[0] - px[2] <= 14))
			{
				memcpy(dst, px, 3);
				dst[3] = 255;
				continue;
			}
			int nearWhite = 0;
			for(int dy = BGI_MAX(0, y - 3); !nearWhite && dy <= BGI_MIN(HEIGHT - 1, y + 3); ++dy)
				for(int dx = BGI_MAX(0, x - 3); !nearWhite && dx <= BGI_MIN(WIDTH - 1, x + 3); ++dx)
					nearWhite = region[dy * PITCH + dx * 3 + 2] >= 235;
			memset(dst, 0, 4);
			if(!nearWhite)
				continue;
			memset(dst, 255, 3);
			dst[3] = BGI_MAX(0, (px[2] - skyRed - 8) * 255 / (255 - skyRed - 8));
		}
	BGI_Free(queue);
	BGI_Free(mask);
	return 1;
}

static int CutFvhdTitleLogo(Bmp_t* logo)
{
	enum { H = FVHD_LOGO_TOP + FVHD_LOGO_HEIGHT, PITCH = FVHD_TITLE_WIDTH * 3 };
	uint8_t* image = BGI_Alloc(16 + H * PITCH);
	int ready = LoadFileRangeDecoded(image, "sysgrp.arc", "SGTitle990100", 0, 16 + H * PITCH) == 0 &&
		!image[0] && image[1] == 5 && image[2] == 192 && image[3] == 3 &&
		image[4] == 24 && !image[5] && !image[6] && !image[7];
	if(ready)
		ready = SettingsPanel_ExtractFvhdTitleLogo(logo,
			&(Bmp_t){image + 16, PITCH, FVHD_TITLE_WIDTH, H, PM_RGB32, 3});
	BGI_Free(image);
	return ready;
}

int SettingsPanel_FvhdLogo(Bmp_t* logo)
{
	if(CutFvhdTitleLogo(logo))
		return 1;
	enum { FRAME_W = 1280, TOP_ROWS = 190 };
	const uint32_t bytes = 16 + FRAME_W * TOP_ROWS * 4;
	uint8_t* raw = BGI_Alloc(bytes);
	int ready = LoadFileRangeDecoded(raw, "sysgrp.arc", "SGCnfgWnd990000", 0, bytes) == 0 &&
		raw[0] == 0 && raw[1] == 5 && raw[2] == 192 && raw[3] == 3 && raw[4] == 32 &&
		!raw[5] && !raw[6] && !raw[7];
	if(ready)
		ready = CutLogo(logo, (Bmp_t){raw + 16, FRAME_W * 4, FRAME_W, TOP_ROWS, PM_RGB32, 4}, 0);
	BGI_Free(raw);
	if(ready)
	{
		/* Warm rooftop spill is outside the logo's blue, purple and
		 * neutral palette. Remove it from the derived antialiased edge. */
		for(int y = 0; y < logo->h; ++y)
		{
			uint8_t* pixel = logo->pixels + y * logo->pitch;
			for(int x = 0; x < logo->w; ++x, pixel += 4)
			{
				int warm = BGI_MIN(pixel[1], pixel[2]) - pixel[0];
				if(!pixel[3] || warm <= 4)
					continue;
				int neutral = (pixel[2] * 3 + pixel[1] * 5 + pixel[0] * 2) / 10;
				pixel[0] = pixel[1] = pixel[2] = neutral;
				pixel[3] = pixel[3] * (256 - BGI_MIN(192, (warm - 4) * 5)) / 256;
			}
		}
	}
	return ready;
}

static void PaintConfigLogo(Bmp_t* dst, MobileViewport_t area, int portrait)
{
	if(!gConfigLogo.pixels &&
		!(gSteam ? CutLogo(&gConfigLogo, gConfigWindow->frame, 1) : SettingsPanel_FvhdLogo(&gConfigLogo)))
		return;
	MobileViewport_t fit = MobileViewport_Fit(gConfigLogo.w, gConfigLogo.h, area);
	if(fit.width <= 0 || fit.height <= 0)
		return;
	if(portrait)
	{
		if(gSteam)
			fit.y = gTop + 3 - (134 - 21) * fit.height / gConfigLogo.h;
	}
	else
		fit.x = gDraft.leftHandControls ? area.x + area.width - fit.width : area.x;
	if(gScaledConfigLogo.w != fit.width || gScaledConfigLogo.h != fit.height)
		Bmp_Free(&gScaledConfigLogo);
	if(!gScaledConfigLogo.pixels)
	{
		if(!Bmp_Alloc(&gScaledConfigLogo, fit.width, fit.height, PM_ARGB32))
			return;
		Bmp_Clear(&gScaledConfigLogo, NULL);
		if(!StampEdgeSafe(&gScaledConfigLogo, &gConfigLogo,
			(MobileViewport_t){0, 0, fit.width, fit.height}, 0))
		{
			Bmp_Free(&gScaledConfigLogo);
			return;
		}
	}
	gConfigLogoArea = fit;
	Bmp_Blit(dst, fit.x, fit.y, &gScaledConfigLogo, 1, 0);
}

static void PaintPortraitLogo(void)
{
	PaintConfigLogo(&gSheet, (MobileViewport_t){gDraft.leftHandControls ? WIDTH - 355 : 11,
		gSafeTop + 12, 344, 149}, 1);
}

static int ConfigLogoHit(int x, int y)
{
	x -= gConfigLogoArea.x;
	y -= gConfigLogoArea.y;
	return gScaledConfigLogo.pixels && (unsigned)x < (unsigned)gScaledConfigLogo.w &&
		(unsigned)y < (unsigned)gScaledConfigLogo.h &&
		gScaledConfigLogo.pixels[y * gScaledConfigLogo.pitch + x * 4 + 3] >= 128;
}

static void FadeConfigFooter(Bmp_t* dst, int foot, int height)
{
	int start = foot - height * 2;
	int length = dst->h - start;
	for(int y = start; y < dst->h; ++y)
	{
		Bmp_t row = *dst;
		const Rect_t strip = {0, y, dst->w - 1, y};
		Bmp_Crop(&row, &strip);
		int progress = (y - start) * 256 / (length - 1);
		Blit_Tint(&row, &row, 0x00ffffff, progress * progress / 256);
	}
}

/* Reflow the glass plate's fine rim and brighter edges around the single
 * list. The rooftop stays visible through the interior and the footer. */
static void PaintConfigPlate(Bmp_t* dst, int left, int right, int top, int bottom)
{
	enum { RADIUS = 12 };
	int tint = gSteam ? 0x0065a6cd : 0x00aeb6d3;
	for(int y = top; y <= bottom; ++y)
	{
		uint32_t* row = (uint32_t*)(dst->pixels + y * dst->pitch);
		int vertical = BGI_MIN(y - top, bottom - y);
		int dy = BGI_MAX(0, RADIUS - vertical);
		for(int x = left; x < right; ++x)
		{
			int horizontal = BGI_MIN(x - left, right - 1 - x);
			int dx = BGI_MAX(0, RADIUS - horizontal);
			int squared = dx * dx + dy * dy;
			if(squared > RADIUS * RADIUS)
				continue;
			int edge = dx && dy ? squared >= (RADIUS - 2) * (RADIUS - 2) :
				BGI_MIN(horizontal, vertical) < 2;
			int distance = BGI_MIN(horizontal, vertical);
			int falloff = BGI_MAX(0, 72 - distance);
			int glow = falloff * falloff / 47;
			uint32_t color = edge ? 0x0032384a : tint;
			int alpha = edge ? 200 : 70;
			uint32_t native = row[x];
			uint32_t blended = 0;
			for(int shift = 0; shift < 24; shift += 8)
			{
				unsigned base = native >> shift & 255u, target = color >> shift & 255u;
				unsigned tone = (base * (256 - alpha) + target * alpha) >> 8;
				blended |= ((tone * (256 - glow) + 255 * glow) >> 8) << shift;
			}
			row[x] = blended;
		}
	}
}

static int Luma(const uint8_t* pixel)
{
	return (pixel[2] * 3 + pixel[1] * 5 + pixel[0] * 2) / 10;
}

/* Config's crown is baked into the native glass and rooftop. The opposite
 * side of the same plate supplies the clean glass tint at the same distance
 * from the edge. Account for the rooftop at each location before comparing
 * the two halves so dark fence shadows cannot cut into the crown. */
static int DecodeConfigWatermark(void)
{
	const Rect_t bounds = {926, 608, 1225, 851};
	const uint32_t bytes = 16 + 1280 * 960 * 4;
	uint8_t* raw = BGI_Alloc(bytes);
	Bmp_t backdrop = {0};
	/* The translated Config overlay changes the glass and fence composite.
	 * Match the crown extraction to the factory artwork and its rooftop. */
	int valid = LoadArchiveRangeDecoded(raw, "sysgrp.arc", "SGCnfgWnd990000", 0, bytes) == 0 &&
		raw[0] == 0 && raw[1] == 5 && raw[2] == 192 && raw[3] == 3 && raw[4] == 32 &&
		!raw[5] && !raw[6] && !raw[7];
	const Bmp_t original = {raw + 16, 1280 * 4, 1280, 960, PM_RGB32, 4};
	if(!valid || !LoadRooftopArt(ConfigHasPinkSky(&original) ? "bg1015d" : "bg1015a", &backdrop) ||
		!Bmp_Alloc(&gConfigWatermark, bounds.r - bounds.l + 1, bounds.b - bounds.t + 1, PM_ARGB32))
	{
		BGI_Free(raw);
		Bmp_Free(&backdrop);
		return 0;
	}

	for(int y = bounds.t; y <= bounds.b; ++y)
	{
		uint32_t* out = (uint32_t*)(gConfigWatermark.pixels + (y - bounds.t) * gConfigWatermark.pitch);
		const uint8_t* frame = original.pixels + y * original.pitch;
		const uint8_t* scene = backdrop.pixels + y * backdrop.pitch;
		/* Sample beyond the last baked setting caption on the left. */
		int glassY = BGI_MAX(661, y);
		for(int x = bounds.l; x <= bounds.r; ++x)
		{
			int mirror = 1274 - x;  /* authored glass edges at 46 and 1228 */
			int tint[9];
			for(int i = 0; i < 9; ++i)
			{
				int row = glassY + i - 4;
				int residual = 100 * Luma(original.pixels + row * original.pitch + mirror * 4) -
					57 * Luma(backdrop.pixels + row * backdrop.pitch + mirror * 4);
				int j = i;
				while(j > 0 && tint[j - 1] > residual)
				{
					tint[j] = tint[j - 1];
					--j;
				}
				tint[j] = residual;
			}
			int roof = Luma(scene + x * 4);
			int glass = (tint[4] + 57 * roof) / 100;
			int difference = Luma(frame + x * 4) - glass;
			int alpha = BGI_MIN(106, BGI_MAX(0, difference - 6) * 5);
			if(y < 641 && roof > 205)
				alpha = alpha * BGI_MAX(0, 225 - roof) / 20;
			out[x - bounds.l] = (uint32_t)alpha << 24 | 0x00ffffffu;
		}
	}
	BGI_Free(raw);
	Bmp_Free(&backdrop);
	return 1;
}

static void StampWatermark(Bmp_t* dst, MobileViewport_t region)
{
	if(!gConfigWatermark.pixels && !DecodeConfigWatermark())
		return;
	const Bmp_t* mark = &gConfigWatermark;
	StampEdgeSafe(dst, mark, MobileViewport_Fit(mark->w, mark->h, region), 0);
}

static int PrepareChrome(void)
{
	int height = BGI_MIN(2340, (int)((int64_t)WIDTH * gOutput.height / gOutput.width));
	int safeTop = gSafe.y * height / gOutput.height;
	int safeBottom = (gSafe.y + gSafe.height) * height / gOutput.height;
	if(gSheet.pixels && gChrome.pixels && gChrome.h == height && gSafeTop == safeTop &&
		gSafeBottom == safeBottom && gPortraitChromeLeftHand == gDraft.leftHandControls)
		return 1;
	Bmp_Free(&gChrome);
	Bmp_Free(&gSheet);
	if(safeBottom - safeTop < HEADER + FOOT_HEIGHT + ROW ||
		!Bmp_Alloc(&gChrome, WIDTH, height, PM_RGB32) || !Bmp_Alloc(&gSheet, WIDTH, height, PM_RGB32))
		return 0;
	gSafeTop = safeTop;
	gSafeBottom = safeBottom;
	gTop = safeTop + HEADER;
	gListTop = gTop + 27;
	gFoot = safeBottom - FOOT_HEIGHT;
	gBodyHeight = gFoot - gListTop - 7;
	gDrawnScroll = -1;
	if(gRooftop.pixels)
	{
		Bmp_t scene = gRooftop;
		int top = 0;
		int width = WIDTH * scene.h / height;
		int left = (scene.w - width) / 2;
		/* The source rooftop has a few black padding rows above the sky. */
		while(top < 24)
		{
			const uint8_t* row = scene.pixels + top * scene.pitch + left * 4;
			int x = 0;
			while(x < width && row[x * 4] < 8 && row[x * 4 + 1] < 8 && row[x * 4 + 2] < 8)
				++x;
			if(x != width)
				break;
			++top;
		}
		width = WIDTH * (scene.h - top) / height;
		left = (scene.w - width) / 2;
		const Rect_t crop = {left, top, left + width - 1, scene.h - 1};
		Bmp_Crop(&scene, &crop);
		Blit_Scale(&gChrome, &scene, (WIDTH << 16) / scene.w, (height << 16) / scene.h);
	}
	else
		Bmp_Fill(&gChrome, NULL, 0x0057607d);
	FadeConfigFooter(&gChrome, gFoot, FOOT_HEIGHT);
	PaintConfigPlate(&gChrome, 19, gChrome.w - 19, gTop, gFoot - 6);
	if(!gSteam)
		StampWatermark(&gChrome, (MobileViewport_t){WIDTH - 251, gFoot - 198, 224, 190});
	int logoOnRight = gDraft.leftHandControls;
	StampFeather(&gChrome, (MobileViewport_t){logoOnRight ? 0 : WIDTH - 278, safeTop + 47, 278, 78});
	gPortraitChromeLeftHand = logoOnRight;
	return 1;
}

static int VoiceRows(void)
{
	return (gCounts[VOICES] + VOICE_COLUMNS - 1) / VOICE_COLUMNS;
}

static int VoiceHeight(void)
{
	return gSteam ? 112 : VOICE_HEIGHT;
}

static MobileViewport_t VoiceCell(int index)
{
	int row = index / VOICE_COLUMNS;
	int count = BGI_MIN(VOICE_COLUMNS, gCounts[VOICES] - row * VOICE_COLUMNS);
	int left = (WIDTH - count * (VOICE_WIDTH + VOICE_GAP) + VOICE_GAP) / 2;
	return (MobileViewport_t){left + (index % VOICE_COLUMNS) * (VOICE_WIDTH + VOICE_GAP),
		gVoiceY + row * (VoiceHeight() + VOICE_GAP), VOICE_WIDTH, VoiceHeight()};
}

static int Contains(MobileViewport_t cell, int x, int y)
{
	return x >= cell.x && x < cell.x + cell.width && y >= cell.y && y < cell.y + cell.height;
}

static int MobileSlider(int group)
{
	return group == FULL_PAGE_TINT || group == SCENE_DIM;
}

static int SliderCount(int group)
{
	if(MobileSlider(group))
		return READING_VISUAL_STEPS;
	if((group >= 1 && group <= 3) || (group >= 9 && group < VOICES))
		return gCounts[group];
	return 0;
}

static unsigned char* SliderValue(ReadingPrefs_t* prefs, int group)
{
	return group == FULL_PAGE_TINT ? &prefs->fullPageTint : &prefs->sceneDim;
}

static int SliderSelection(const ReadingPrefs_t* prefs, int group)
{
	return group == FULL_PAGE_TINT ? prefs->fullPageTint : prefs->sceneDim;
}

static int SameNonSliderOptions(const ReadingPrefs_t* a, const ReadingPrefs_t* b)
{
	ReadingPrefs_t prefs = *a;
	prefs.fullPageTint = b->fullPageTint;
	prefs.sceneDim = b->sceneDim;
	return !memcmp(&prefs, b, sizeof prefs);
}

static int32_t SquareArt(ButtonPanel_t* p, int selected)
{
	int index = BGI_MAX(0, p->groups[9].selected);
	const PanelButton_t* button = p->buttons[gOffsets[9] + index].button;
	if(selected && button->bmpSelected >= 0)
		return button->bmpSelected;
	int32_t art = -1;
	PANEL_VT(p)->getBitmap(p, &art, 9, index, 0, selected);
	return art;
}

static void ReadState(SettingState_t* state)
{
	ButtonPanel_t* p = gPanel;
	if(!p)
	{
		*state = gResting;
		return;
	}
	memset(state, 0, sizeof *state);
	state->mobile = gDraft;
	state->square[0] = SquareArt(p, 0);
	state->square[1] = SquareArt(p, 1);
	for(int group = 1; group <= FOOTER; ++group)
	{
		state->selected[group] = p->groups[group].selected;
		for(int i = 0; i < gCounts[group]; ++i)
		{
			state->art[group][i] = -1;
			PANEL_VT(p)->getBitmap(p, &state->art[group][i], group, i, 0, 1);
		}
	}
	int group = gConfigPointer.group;
	int touching = gConfigPointer.mode == CONFIG_SLIDING;
	int chosen = gConfigPointer.option;
	if(!touching && MobilePad_IsActive() && gPadSettings.editing && SliderCount(gPadSettings.group))
	{
		group = gPadSettings.group;
		chosen = gPadSettings.option;
	}
	else if(!touching)
		return;
	if(group)
	{
		if(MobileSlider(group))
		{
			*SliderValue(&state->mobile, group) = (unsigned char)chosen;
			return;
		}
		state->selected[group] = chosen;
		for(int i = 0; i < gCounts[group]; ++i)
		{
			const PanelButton_t* button = p->buttons[gOffsets[group] + i].button;
			state->art[group][i] = i == chosen && button->bmpSelected >= 0 ?
				button->bmpSelected : button->bmpNormal;
		}
	}
}

static const Label_t* Choices(int group, int* count)
{
	*count = 2;
	switch(group)
	{
		case 4: return kSkip;
		case 5: case 6: case 8: return kYesNo;
		case 7: case TOUCH_FEATHER: case TAP_ANYWHERE: case CONFIRMATIONS: case CHARACTER_SPRITES:
		case STORY_HAPTICS: case CONTROL_HAPTICS: case CONTROLLER_VIBRATION: case MENU_ANIMATIONS: return kOnOff;
		case ALLOW_OTHER_AUDIO: case LEFT_HAND_CONTROLS: case LOW_POWER: return kOffOn;
		case HOLD_ACTION: *count = BGI_COUNTOF(kHoldActions); return kHoldActions;
		case DOCK_STYLE: *count = BGI_COUNTOF(kDockStyles); return kDockStyles;
		case READER_MODE: *count = BGI_COUNTOF(kReaderMode); return kReaderMode;
		case SAVE_PROGRESS: *count = BGI_COUNTOF(kSaveProgress); return kSaveProgress;
		case FULL_PAGE_TINT: case SCENE_DIM: *count = READING_VISUAL_STEPS; return NULL;
		case NEXT_SWIPE: case BACKLOG_SWIPE: *count = BGI_COUNTOF(kSwipe); return kSwipe;
		case RESUME_ON_LAUNCH: *count = BGI_COUNTOF(kLaunch); return kLaunch;
		case TEXT_SIZE: *count = 3; return kTextSizes;
		case LINE_SPACING: *count = 3; return kSpacing;
		case BACKDROP: *count = BGI_COUNTOF(kBackdrop); return kBackdrop;
		case ORIENTATION: *count = BGI_COUNTOF(kOrientation); return kOrientation;
		default: *count = group <= FOOTER ? gCounts[group] : 0; return NULL;
	}
}

static int OriginalOption(int group, int displayed, int count)
{
	/* The skip and effects switches store their right-hand labels first.
	 * The square steps and their guide text follow the script's ordering. */
	return group == 4 || group == 7 ? count - 1 - displayed : displayed;
}

static int StepGuideWidth(int group)
{
	return group == 1 && gSteam ? 84 : 58;
}

static MobileViewport_t StepTrack(int group, int count, int y)
{
	int guideWidth = StepGuideWidth(group);
	int start = CONTROL_X + guideWidth;
	int width = (RIGHT - start - guideWidth) * (MobileSlider(group) ? 10 : count) / 10;
	return (MobileViewport_t){start, y, width, ROW};
}

static int StepAt(MobileViewport_t track, int count, int x)
{
	return BGI_MAX(0, BGI_MIN(count - 1, (x - track.x) * count / track.width));
}

static MobileViewport_t StepCell(MobileViewport_t track, int count, int option, int size)
{
	int center = track.x + (2 * option + 1) * track.width / (2 * count);
	return (MobileViewport_t){center - size / 2, track.y + (track.height - size) / 2, size, size};
}

static void StampStep(Bmp_t* out, int art, MobileViewport_t track, int count, int option, int size)
{
	StampButtonWidth(out, art, StepCell(track, count, option, size), 0);
}

static void MobileGuides(Bmp_t* out, int group, MobileViewport_t track, int width)
{
	Label_t a = group == FULL_PAGE_TINT ? (Label_t){"Light\x81\xa9", "明るい←"} : (Label_t){"Off\x81\xa9", "オフ←"};
	Label_t b = group == FULL_PAGE_TINT ? (Label_t){"\x81\xa8" "Dark", "→暗い"} : (Label_t){"\x81\xa8" "High", "→最大"};
	int height = BGI_MIN(24, track.height);
	int y = track.y + (track.height - height) / 2;
	Text(out, track.x - width, y, width - 3, height, a, WHITE_INK, TEXT_LEFT);
	Text(out, track.x + track.width + 3, y, width - 3, height, b, WHITE_INK, TEXT_LEFT);
}

typedef struct ChoiceLayout
{
	int left[4], width[4], gap, separator, boundary[5];
	FontRaster_t* font;
	Bmp_t* glyph;
} ChoiceLayout_t;

static ChoiceLayout_t LayoutChoices(const Label_t* choices, int count, int left, int width)
{
	ChoiceLayout_t layout = {0};
	int portrait = gFont->size == TYPE;
	layout.gap = gFont->size / 3 + (portrait ? 0 : 3);
	layout.separator = TextWidth("/", gFont) + 9;
	layout.font = gFont;
	layout.glyph = &gGlyph;
	/* The value block starts at the row's ordinary control column.
	 * Keep landscape groups compact even when the safe area is wide. */
	int maxWidth = portrait ? gFont->size * 35 / 2 : gFont->size * 75 / 4;
	width = BGI_MIN(width, maxWidth);
	if(count >= 3 && portrait && InitializeConfigTypeface(&gChoiceFont, &gChoiceGlyph, PORTRAIT_CHOICE_TYPE))
	{
		layout.font = gChoiceFont;
		layout.glyph = &gChoiceGlyph;
	}

	int available = width - (count - 1) * (2 * layout.gap + layout.separator);
	int measured = 0, minimum = 0;
	int wrappingFloor[4] = {0};
	for(int i = 0; i < count; ++i)
	{
		char sjis[96], text[96];
		snprintf(text, sizeof text, "%s", ConfigLabelText(choices[i], sjis));
		for(char* p = text; *p; ++p)
			if(*p == '\n')
				*p = ' ';
		layout.width[i] = TextWidth(text, layout.font) + 9;
		measured += layout.width[i];
		if(count >= 3)
		{
			/* Reserve short labels in full and let long labels use their existing wrapping. */
			int widest = 0;
			for(char* word = text; *word; )
			{
				char* next = strchr(word, ' ');
				if(next)
					*next = 0;
				widest = BGI_MAX(widest, TextWidth(word, layout.font));
				if(!next)
					break;
				word = next + 1;
			}
			wrappingFloor[i] = BGI_MIN(widest + 9, layout.font->size * 5 + 9);
			minimum += wrappingFloor[i];
		}
	}
	if(count >= 3 && available < minimum)
	{
		layout.gap = BGI_MAX(2, (width - minimum - (count - 1) * layout.separator) / (2 * (count - 1)));
		available = width - (count - 1) * (2 * layout.gap + layout.separator);
	}
	available = BGI_MAX(count, available);
	layout.boundary[0] = left;
	for(int i = 0; i < count; ++i)
	{
		if(available < measured)
		{
			if(minimum && available >= minimum && measured > minimum)
				layout.width[i] = wrappingFloor[i] + (layout.width[i] - wrappingFloor[i]) *
					(available - minimum) / (measured - minimum);
			else
				layout.width[i] = BGI_MAX(1, layout.width[i] * available / measured);
		}
		layout.left[i] = left;
		left += layout.width[i];
		layout.boundary[i + 1] = left;
		if(i + 1 < count)
		{
			layout.boundary[i + 1] += layout.gap + layout.separator / 2;
			left += 2 * layout.gap + layout.separator;
		}
	}

	return layout;
}

static int ChoiceAt(const Label_t* choices, int count, int left, int right, int x)
{
	ChoiceLayout_t layout = LayoutChoices(choices, count, left, right - left);
	if(count >= 3)
		{
		for(int option = 0; option < count; ++option)
			if(x >= layout.boundary[option] && x < layout.boundary[option + 1])
				return option;
		return -1;
	}
	if(x < layout.left[0] - layout.gap / 2)
		return -1;
	int edge = layout.gap + layout.separator / 2;
	for(int option = 0; option < count; ++option)
		if(x < layout.left[option] + layout.width[option] + edge)
			return option;
	return -1;
}

/* Only break at spaces in English. A small amount of tracking can
 * keep a long word intact while preserving the shape and size of its glyphs. */
static int WrapChoice(Label_t label, const FontRaster_t* font, int width, char text[96], int* tracking)
{
	char sjis[96];
	snprintf(text, 96, "%s", ConfigLabelText(label, sjis));
	char* preferred = strchr(text, '\n');
	if(preferred)
		*preferred = ' ';
	for(*tracking = 0; *tracking >= -2; --*tracking)
	{
		if(TextWidthWithTracking(text, font, *tracking) + 9 <= width)
			return 0;
		char* split = NULL;
		int best = width;
		for(char* p = text; *p; )
		{
			int length = TextCharLen(p);
			char* next = *p == ' ' ? p + 1 : p;
			if(p > text && *next && (*p == ' ' || gMobileJapanese))
			{
				char saved = *p;
				*p = 0;
				int first = TextWidthWithTracking(text, font, *tracking);
				*p = saved;
				int second = TextWidthWithTracking(next, font, *tracking);
				int span = BGI_MAX(first, second) + 9;
				int score = span - (p == preferred ? width / 4 : 0);
				if(span <= width && (!split || score < best))
				{
					split = p;
					best = score;
				}
			}
			p += length;
		}
		if(split)
		{
			int at = (int)(split - text);
			if(*split != ' ')
			{
				if(strlen(text) >= 95)
					break;
				memmove(split + 1, split, strlen(split) + 1);
			}
			*split = 0;
			return at + 1;
		}
	}
	*tracking = 0;
	if(preferred)
	{
		*preferred = 0;
		return (int)(preferred - text) + 1;
	}
	return 0;
}

static int LandscapeChoiceRowHeight(int group)
{
	int count, left = LandscapeControlsX();
	const Label_t* choices = Choices(group, &count);
	if(!choices || count < 3)
		return LAND_ROW;
	ChoiceLayout_t layout = LayoutChoices(choices, count, left, LAND_LIST_RIGHT - left);
	int tracking;
	for(int i = 0; i < count; ++i)
		if(WrapChoice(choices[i], layout.font, layout.width[i], (char[96]){0}, &tracking))
			return BGI_MAX(LAND_ROW, 2 * gFont->size + LAND_WRAPPED_CHOICE_PADDING);
	return LAND_ROW;
}

static void PaintGuide(Bmp_t* dst, int group, MobileViewport_t track, int guideWidth)
{
	if(MobileSlider(group))
	{
		MobileGuides(dst, group, track, guideWidth);
		return;
	}
	int guide = group == 1 ? TRANSPARENCY_GUIDE : group < 9 ? SPEED_GUIDE : VOLUME_GUIDE;
	int span = guideWidth - 3;
	MobileViewport_t a = {track.x - guideWidth, track.y, span, track.height};
	MobileViewport_t b = {track.x + track.width + 3, track.y, span, track.height};
	Label_t low = {"Low", "最小"}, high = {"High", "最大"};
	if(guide == SPEED_GUIDE)
	{
		low = (Label_t){gSteam ? "Slow" : "Low", "遅い"};
		high = (Label_t){gSteam ? "Fast" : "High", "速い"};
	}
	else if(guide == TRANSPARENCY_GUIDE)
	{
		low = (Label_t){gSteam ? "Transparent" : "High", "薄い"};
		high = (Label_t){gSteam ? "Opaque" : "Low", "濃い"};
	}
	if(!gMobileJapanese)
	{
		const char* const left[] = {gSteam ? "Transparent\x81\xa9" : "High\x81\xa9",
			gSteam ? "Slow\x81\xa9" : "Low\x81\xa9", "Low\x81\xa9"};
		const char* const right[] = {gSteam ? "\x81\xa8" "Opaque" : "\x81\xa8" "Low",
			gSteam ? "\x81\xa8" "Fast" : "\x81\xa8" "High", "\x81\xa8" "High"};
		Text(dst, a.x, a.y + (a.height - 24) / 2, a.width, 24,
			(Label_t){left[guide], ""}, WHITE_INK, TEXT_LEFT);
		Text(dst, b.x, b.y + (b.height - 24) / 2, b.width, 24,
			(Label_t){right[guide], ""}, WHITE_INK, TEXT_LEFT);
		return;
	}
	MobileViewport_t inkA = {a.x, a.y + (a.height - 23) / 2, a.width, 23};
	MobileViewport_t inkB = {b.x, b.y + (b.height - 23) / 2, b.width, 23};
	if(!StampCaption(dst, &gGuides[guide][0], inkA, 0))
		Text(dst, a.x, a.y, a.width, a.height, low, WHITE_INK, TEXT_LEFT);
	if(!StampCaption(dst, &gGuides[guide][1], inkB, 0))
		Text(dst, b.x, b.y, b.width, b.height, high, WHITE_INK, TEXT_LEFT);
}

static int ClearCaptionColumn(const Bmp_t* caption, int x)
{
	for(int y = 0; y < caption->h; ++y)
		if(caption->pixels[y * caption->pitch + 4 * x + 3] > 56)
			return 0;
	return 1;
}

static void PaintBullet(int y)
{
	if(gSteam)
	{
		Fill(&gContent, LEFT, y - 1, 6, 6, 0xff17171cu);
		Fill(&gContent, LEFT + 1, y, 4, 4, 0xfffffefau);
		return;
	}
	Fill(&gContent, LEFT + 1, y - 2, 6, 6, 0xff000000u);
	Fill(&gContent, LEFT, y - 1, 8, 4, 0xff000000u);
	Fill(&gContent, LEFT + 2, y - 1, 4, 4, 0xffffffffu);
}

static void PaintCaption(int group, int y)
{
	int available = CONTROL_X - LEFT - 10;
	MobileViewport_t line = {LEFT, y + (ROW - 30) / 2, available, 30};
	if(!gSteam || !gMobileJapanese || group >= TEXT_SIZE)
	{
		Label_t label = kLabels[group];
		if(group == 5)
			label.en = "Continue Skipping\nAfter Choices";
		else if(group == 6)
			label.en = gSteam ? "Retain Auto Mode\nafter choices" : "Retain Auto Mode\nAfter Choices";
		else if(group == 8)
			label.en = gSteam ? "Voices continue\nafter advancing" : "Voices Continue\nAfter Advancing";
		const char* rendered = gMobileJapanese ? label.ja : label.en;
		int dotY = y + ROW / 2 - (strchr(rendered, '\n') ? gFont->size / 2 : 0);
		PaintBullet(dotY);
		int indent = gSteam ? 8 : 11;
		Text(&gContent, LEFT + indent, y, available - indent, ROW, label, WHITE_INK, TEXT_LEFT);
		return;
	}
	if(group >= VOICES || !gCaptions[group].pixels)
	{
		Text(&gContent, LEFT, y, available, ROW, kLabels[group], WHITE_INK, 0);
		return;
	}
	const Bmp_t* art = &gCaptions[group];
	if(art->w > available)
	{
		int middle = art->w / 2;
		int first = BGI_MAX(art->w / 3, art->w - available + 12);
		int last = BGI_MIN(available - 2, art->w * 2 / 3);
		int split = -1;
		for(int x = first; x <= last; ++x)
			if(ClearCaptionColumn(art, x - 1) && ClearCaptionColumn(art, x) &&
				(split < 0 || abs(x - middle) < abs(split - middle)))
				split = x;
		if(split >= 0)
		{
			const Rect_t firstLine = {0, 0, split - 1, art->h - 1};
			const Rect_t secondLine = {split, 0, art->w - 1, art->h - 1};
			Bmp_t upper = *art, lower = *art;
			Bmp_Crop(&upper, &firstLine);
			Bmp_Crop(&lower, &secondLine);
			int top = y + (ROW - 60) / 2;
			StampCaption(&gContent, &upper, (MobileViewport_t){LEFT, top, available, 30}, 0);
			StampCaption(&gContent, &lower, (MobileViewport_t){LEFT + 12, top + 29, available - 12, 30}, 0);
			return;
		}
		if(group == 8)
		{
			Text(&gContent, LEFT, y, available, ROW,
				(Label_t){gSteam ? "Voices continue\nafter advancing" : "Voices Continue\nAfter Advancing",
					"クリック後も\n音声を再生"}, WHITE_INK, 0);
			return;
		}
	}
	StampCaption(&gContent, art, line, 0);
}

static void PaintStepTiles(Bmp_t* dst, const SettingState_t* state, int group, MobileViewport_t track, int count, int maxSize)
{
	int mobile = MobileSlider(group);
	int selected = SliderSelection(&state->mobile, group);
	int size = BGI_MIN(maxSize, track.width / count - 3);
	for(int i = 0; i < count; ++i)
		StampStep(dst, mobile ? state->square[i == selected] : state->art[group][i],
			track, count, i, size);
}

static void RepaintStepTiles(Bmp_t* dst, const SettingState_t* state, int group, MobileViewport_t track, int count, int maxSize)
{
	const Rect_t strip = {track.x, track.y, track.x + track.width - 1, track.y + track.height - 1};
	Bmp_Clear(dst, &strip);
	PaintStepTiles(dst, state, group, track, count, maxSize);
}

static void RepaintMobileSliderChanges(Bmp_t* dst, const SettingState_t* previous, const SettingState_t* state, int landscape)
{
	static const int groups[] = {FULL_PAGE_TINT, SCENE_DIM};
	const ConfigListLayout_t* list = landscape ? &gLandscapeList : &gPortraitList;
	for(int i = 0; i < (int)BGI_COUNTOF(groups); ++i)
	{
		int group = groups[i];
		if(SliderSelection(&previous->mobile, group) == SliderSelection(&state->mobile, group))
			continue;
		int y = list->row[group], count = SliderCount(group);
		MobileViewport_t track = landscape ? LandscapeStepTrack(y) : StepTrack(group, count, y);
		RepaintStepTiles(dst, state, group, track, count, landscape ? 25 : 23);
		if(!landscape)
			gMutedBuilt = 0;
	}
}

static int MobileChoice(const ReadingPrefs_t* prefs, int group)
{
	if(group == TEXT_SIZE)
		return prefs->textSize;
	else if(group == LINE_SPACING)
		return prefs->lineSpacing;
	else if(group == BACKDROP)
		return prefs->backdrop == READING_BACKDROP_SOFT;
	else if(group == ORIENTATION)
		return prefs->orientation;
	else if(group == TOUCH_FEATHER)
		return prefs->touchFeatherOff;
	else if(group == TAP_ANYWHERE)
		return prefs->tapAnywhereOff;
	else if(group == ALLOW_OTHER_AUDIO)
		return prefs->allowOtherAudio;
	else if(group == CONFIRMATIONS)
		return prefs->confirmationsOff;
	else if(group == DOCK_STYLE)
		return prefs->dockStyle;
	else if(group == LEFT_HAND_CONTROLS)
		return prefs->leftHandControls;
	else if(group == HOLD_ACTION)
		{
		for(int i = 0; i < (int)BGI_COUNTOF(kHoldActionValues); ++i)
			if(prefs->holdAction == kHoldActionValues[i])
				return i;
		return 0;
	}
	else if(group == NEXT_SWIPE)
		return prefs->nextSwipe;
	else if(group == BACKLOG_SWIPE)
		return prefs->backlogSwipe;
	else if(group == RESUME_ON_LAUNCH)
		return prefs->resumeOnLaunch;
	else if(group == READER_MODE)
		return prefs->readerMode;
	else if(group == SAVE_PROGRESS)
		return prefs->saveProgress;
	else if(group == STORY_HAPTICS)
		return prefs->storyHapticsOff;
	else if(group == LOW_POWER)
		return prefs->lowPower;
	else if(group == MENU_ANIMATIONS)
		return prefs->menuAnimationsOff || prefs->lowPower;
	else if(group == CONTROL_HAPTICS)
		return prefs->controlHapticsOff;
	else if(group == CONTROLLER_VIBRATION)
		return prefs->controllerVibrationOff;
	else if(group == CHARACTER_SPRITES)
		return prefs->characterSpritesOff;
	return -1;
}

static void PaintChoices(Bmp_t* dst, const SettingState_t* state, int group,
	const Label_t* choices, int count, MobileViewport_t row)
{
	int selected = MobileChoice(&state->mobile, group);
	if(selected < 0)
		selected = state->selected[group];
	ChoiceLayout_t layout = LayoutChoices(choices, count, row.x, row.width);
	for(int i = 0; i < count; ++i)
	{
		int option = OriginalOption(group, i, count);
		int focus = group < VOICES && gPanel && gPanel->focus == gOffsets[group] + option;
		int left = layout.left[i], width = layout.width[i];
		uint32_t ink = option == selected || focus ? WHITE_INK : UNSELECTED_INK;
		if(count >= 3)
		{
			char label[96];
			int tracking;
			int second = WrapChoice(choices[i], layout.font, width, label, &tracking);
			int align = i ? TEXT_CENTER : TEXT_LEFT;
			int size = layout.font->size;
			int line = size + 6;
			int y = row.y + (row.height - line - (second ? size : 0)) / 2;
			DrawConfigInk(dst, left, y, width, line, label, ink, align, 1, layout.font, layout.glyph, tracking);
			if(second)
				DrawConfigInk(dst, left, y + size, width, line, label + second, ink, align, 1, layout.font, layout.glyph, tracking);
		}
		else
			Text(dst, left, row.y, width, row.height, choices[i], ink, TEXT_LEFT);
		if(i + 1 < count)
		{
			int slash = left + width + layout.gap;
			Text(dst, slash, row.y, layout.separator, row.height, (Label_t){"/", "/"}, MUTED_INK, TEXT_CENTER);
		}
	}
}

static void PaintRow(const SettingState_t* state, int group, int y)
{
	int count;
	const Label_t* choices = Choices(group, &count);
	PaintCaption(group, y);
	if(choices)
		PaintChoices(&gContent, state, group, choices, count, (MobileViewport_t){CONTROL_X, y, RIGHT - CONTROL_X, ROW});
	else
	{
		MobileViewport_t track = StepTrack(group, count, y);
		PaintStepTiles(&gContent, state, group, track, count, 23);
		PaintGuide(&gContent, group, track, StepGuideWidth(group));
	}
}

static void Section(Label_t label, int y, const Bmp_t* caption)
{
	if(!gSteam || !gMobileJapanese)
	{
		int indent = gSteam ? 8 : 11;
		PaintBullet(y + (SECTION - 5) / 2);
		Text(&gContent, LEFT + indent, y, RIGHT - LEFT - indent, SECTION - 5, label, WHITE_INK, TEXT_LEFT);
	}
	else if(!caption || !StampCaption(&gContent, caption, (MobileViewport_t){LEFT, y + 4, RIGHT - LEFT, 32}, 0))
		Text(&gContent, LEFT, y, RIGHT - LEFT, SECTION - 5, label, WHITE_INK, TEXT_LEFT);
}

static void PaintConfigHeading(Bmp_t* sheet, int left, int right, int y, int height, Label_t label)
{
	int type = SettingsPanel_InPortrait() ? HEADING_TYPE : LAND_HEADING_TYPE;
	int headingReady = InitializeConfigTypeface(&gHeadingFont, &gHeadingGlyph, type);
	FontRaster_t* font = headingReady ? gHeadingFont : gFont;
	Bmp_t* glyph = headingReady ? &gHeadingGlyph : &gGlyph;
	int end = DrawConfigText(sheet, left, y, right - left, height,
		label, WHITE_INK, TEXT_LEFT, 1, font, glyph);
	int rule = end + 14;
	if(rule < right)
	{
		int center = y + height / 2;
		Fill(sheet, rule, center - 1, right - rule, 2, 0xe0e5edf2);
		Fill(sheet, rule, center + 1, right - rule, 1, 0xb02b3946);
	}
}

static void PaintOptionLink(Bmp_t* sheet, Label_t label, int left, int arrow, int y, int height, uint32_t accent)
{
	Text(sheet, left, y, arrow - left - 8, height, label, WHITE_INK, TEXT_LEFT);
	Text(sheet, arrow, y, 42, height, (Label_t){">", ">"}, accent, TEXT_LEFT);
}

static void PaintConfigLink(Bmp_t* sheet, int group, int left, int arrow, int y, int height)
{
	PaintOptionLink(sheet, kLabels[group], left, arrow, y, height, WHITE_INK);
}

static void PaintVoiceHint(Bmp_t* sheet, int left, int y, int width)
{
	if(gSteam)
		Text(sheet, left, y, width, 36,
			(Label_t){"Glowing icons are turned on", "点灯時のみ音声オン"}, WHITE_INK, TEXT_CENTER);
	else if(gMobileJapanese)
		Text(sheet, left, y, width, 34, (Label_t){"", "点灯時のみ音声オン"}, MUTED_INK, TEXT_LEFT);
	else
	{
		const char* first = "(Active icons are ";
		int split = TextWidth(first, gFont);
		/* Both runs need the same unscaled font height for the shared pen advance. */
		int height = gFont->size + 6;
		y += (34 - height) / 2;
		Text(sheet, left, y, width, height, (Label_t){first, ""}, UNSELECTED_INK, TEXT_LEFT);
		Text(sheet, left + split, y, width - split, height, (Label_t){"glowing)", ""}, WHITE_INK, TEXT_LEFT);
	}
}

static int PaintContent(const SettingState_t* state)
{
	gMutedBuilt = 0;
	int voiceGap = gSteam ? 8 : 0;
	int voiceHeight = 12 + SECTION + 39 + voiceGap + VoiceRows() * (VoiceHeight() + VOICE_GAP);
	MeasureConfigList(&gPortraitList, PLAYBACK_SECTION, PORTRAIT_HEADING, ROW, voiceHeight);
	int voicesY = gPortraitList.row[ALLOW_OTHER_AUDIO] + ROW + 12;
	gVoiceY = voicesY + SECTION + 39 + voiceGap;
	int height = gPortraitList.end + 8;
	if(!gContent.pixels && !Bmp_Alloc(&gContent, WIDTH, height, PM_ARGB32))
		return 0;
	Bmp_Clear(&gContent, NULL);
	for(int i = PLAYBACK_SECTION; i < BGI_COUNTOF(kSections); ++i)
	{
		PaintConfigHeading(&gContent, LEFT + 10, RIGHT, gPortraitList.heading[i], PORTRAIT_HEADING, kSections[i].label);
		for(int j = 0; j < kSections[i].count; ++j)
		{
			int group = kSections[i].rows[j], y = gPortraitList.row[group];
			if(group >= CUSTOMIZE_LAYOUT)
				PaintConfigLink(&gContent, group, LEFT + 10, CONTROL_X, y, ROW);
			else
				PaintRow(state, group, y);
		}
	}
	Section(kLabels[VOICES], voicesY, &gCaptions[VOICES]);
	int hintY = voicesY + SECTION - 7 + voiceGap;
	int hintX = gSteam ? LEFT : LEFT + 10;
	PaintVoiceHint(&gContent, hintX, hintY, RIGHT - hintX);
	for(int i = 0; i < gCounts[VOICES]; ++i)
	{
		Bmp_t art;
		int id = state->art[VOICES][i];
		if(id < 0 || !BmpMgr_GetInfo(gPanelBmpMgr, &art, id))
			continue;
		MobileViewport_t cell = VoiceCell(i);
		cell.x += 2;
		cell.y += 2;
		cell.width -= 4;
		cell.height -= 4;
		StampEdgeSafe(&gContent, &art, MobileViewport_Fit(art.w, art.h, cell), STAMP_OUTLINE);
	}
	return 1;
}

static int UpdateContent(const SettingState_t* state)
{
	if(!gPaintedContent || !SameNonSliderOptions(&state->mobile, &gPainted.mobile) ||
		memcmp(state->square, gPainted.square, sizeof state->square))
		return PaintContent(state);
	unsigned changedSteps = 0;
	for(int group = 1; group <= VOICES; ++group)
	{
		if(!memcmp(state->art[group], gPainted.art[group], sizeof state->art[group]) &&
			state->selected[group] == gPainted.selected[group])
			continue;
		int count;
		if(group == VOICES || Choices(group, &count))
			return PaintContent(state);
		changedSteps |= 1u << group;
	}
	for(int group = 1; group < VOICES; ++group)
		if(changedSteps & (1u << group))
		{
			MobileViewport_t track = StepTrack(group, gCounts[group], gPortraitList.row[group]);
			RepaintStepTiles(&gContent, state, group, track, gCounts[group], 23);
			gMutedBuilt = 0;
		}
	RepaintMobileSliderChanges(&gContent, &gPainted, state, 0);
	return 1;
}

static MobileViewport_t FooterCell(int index)
{
	enum { GAP = 14, BUTTON_W = (RIGHT - LEFT - 2 * GAP) / 3 };
	return (MobileViewport_t){RIGHT - BUTTON_W - index * (BUTTON_W + GAP), gFoot + 4, BUTTON_W, FOOT_HEIGHT - 8};
}

static const Bmp_t* ListArtwork(void)
{
	if(gConfigPointer.mode != CONFIG_SCROLLING && !gWheelMuteUntil)
		return &gContent;
	if(!gMutedContent.pixels && !Bmp_Alloc(&gMutedContent, gContent.w, gContent.h, PM_ARGB32))
		return &gContent;
	if(!gMutedBuilt)
	{
		Blit_Copy(&gMutedContent, &gContent);
		for(int y = 0; y < gMutedContent.h; ++y)
		{
			int group = ConfigEntryAt(&gPortraitList, PLAYBACK_SECTION, y);
			int inVoiceGrid = y >= gVoiceY && y < gPortraitList.heading[READING_SECTION];
			int left = inVoiceGrid ? LEFT : group ? CONTROL_X : WIDTH;
			uint32_t* row = (uint32_t*)(gMutedContent.pixels + y * gMutedContent.pitch);
			for(int x = left; x < WIDTH; ++x)
			{
				uint32_t ink = row[x];
				unsigned gray = (((ink >> 16) & 255) * 54 + ((ink >> 8) & 255) * 183 + (ink & 255) * 19) >> 8;
				gray = gray * 148 / 255;
				row[x] = (ink & 0xff000000u) | gray * 0x00010101u;
			}
		}
		gMutedBuilt = 1;
	}
	return &gMutedContent;
}

static int TransferButtonArt(int visual)
{
	Bmp_t* art = &gTransferButton[visual];
	if(art->pixels)
		return 1;
	if(!gPanel)
		return 0;
	const PanelButton_t* button = gPanel->buttons[gOffsets[FOOTER]].button;
	Bmp_t source;
	int id = visual == 2 ? button->bmpSelected : visual == 1 ? button->bmpFocus : button->bmpNormal;
	if(id < 0)
		id = button->bmpNormal;
	if(id < 0 || !BmpMgr_GetInfo(gPanelBmpMgr, &source, id) || source.w < 32 ||
		!Bmp_Alloc(art, source.w, source.h, source.mode))
		return 0;
	Bmp_CopyRect(art, &source);
	/* The original button sprite bakes in its caption. Extend the
	 * unlettered edge of each scanline across the center of the plate. */
	int cap = BGI_MIN(source.w / 8, source.h / 2);
	int rim = BGI_MAX(2, source.h / 10);
	for(int y = rim; y < source.h - rim; ++y)
	{
		uint8_t* line = art->pixels + y * art->pitch;
		for(int x = cap + 1; x < art->w - cap - 1; ++x)
			memcpy(line + x * art->bpp, line + cap * art->bpp, art->bpp);
	}
	return 1;
}

const Bmp_t* SettingsPanel_HudPlate(int visual)
{
	return gPanel && TransferButtonArt(visual) ? &gTransferButton[visual] : NULL;
}

static void PaintOptionPlate(Bmp_t* dst, MobileViewport_t cell, int visual)
{
	if(TransferButtonArt(visual))
	{
		const Bmp_t* art = &gTransferButton[visual];
		int sourceCap = BGI_MIN(art->w / 8, art->h / 2);
		int destCap = BGI_MIN(cell.width / 3, BGI_MAX(1, cell.height * sourceCap / art->h));
		const Rect_t crops[] = {
			{0, 0, sourceCap - 1, art->h - 1},
			{sourceCap, 0, art->w - sourceCap - 1, art->h - 1},
			{art->w - sourceCap, 0, art->w - 1, art->h - 1}
		};
		const int widths[] = {destCap, cell.width - 2 * destCap, destCap};
		int left = cell.x;
		for(int i = 0; i < 3; ++i)
		{
			Bmp_t part = *art;
			Bmp_Crop(&part, &crops[i]);
			StampEdgeSafe(dst, &part, (MobileViewport_t){left, cell.y, widths[i], cell.height}, STAMP_PLAIN);
			left += widths[i];
		}
	}
}

static void PaintOptionButton(Bmp_t* dst, MobileViewport_t cell, Label_t label, int visual, int button)
{
	PaintOptionPlate(dst, cell, visual);
	char sjis[96];
	const char* text = ConfigLabelText(label, sjis);
	int size = MobilePad_IsActive() && button != PAD_UNBOUND ? BGI_MIN(28, cell.height * 3 / 5) : 0;
	MobileViewport_t caption, glyph;
	uint32_t ink = gSteam ? 0x00142729u : FVHD_BUTTON_INK;
	PortraitPanel_ButtonContent(cell, TextWidth(text, gFont) + 9, size, 0, &caption, &glyph);
	DrawConfigInk(dst, caption.x, caption.y, caption.width, caption.height, text, ink, TEXT_CENTER, 0, gFont, &gGlyph, 0);
	if(glyph.width)
		PortraitPanel_PadGlyph(dst, glyph, button, ink);
}

static void AddTransferHit(MobileViewport_t cell, int action)
{
	gTransferHits[gTransferHitCount].box = cell;
	gTransferHits[gTransferHitCount++].action = action;
}

static void SubpageButton(Bmp_t* dst, MobileViewport_t cell, Label_t caption, int action, int selected)
{
	int focus = MobilePad_IsActive() && gPadSettings.transfer == action;
	int pressed = gSubpageClicked == action || (focus && MobilePad_ConfirmHeld());
	int hover = selected || gTransferHighlight == action || focus;
	PaintOptionButton(dst, cell, caption, pressed ? 2 : hover, PAD_UNBOUND);
	AddTransferHit(cell, action);
}

static void SubpageLink(Bmp_t* dst, MobileViewport_t cell, int arrow, Label_t label, int action, int selected, int reserve)
{
	uint32_t accent = selected || action == gTransferHighlight ? 0x00ccedf5u : WHITE_INK;
	if(action == gSubpageClicked)
		accent = 0x009db5c3u;
	Text(dst, cell.x, cell.y, arrow - cell.x - 8 - reserve, cell.height, label, WHITE_INK, TEXT_LEFT);
	Text(dst, arrow, cell.y, 42, cell.height, (Label_t){">", ">"}, accent, TEXT_LEFT);
	AddTransferHit(cell, action);
}

static int SubpageArrowX(int landscape)
{
	if(!landscape)
		return CONTROL_X;
	return LandscapeControlsX() + (gWideConfigChrome.pixels ? gWideConfigLeft + gWideConfigGap : 0);
}

static int LoadSubpageBackArt(void)
{
	if(gSubpageBackLoaded)
		return gSubpageBackArt.pixels != NULL;
	gSubpageBackLoaded = 1;
	static const char entry[] = "SGLogWnd100200";
	uint8_t header[16];
	if(LoadFileRangeDecoded(header, "sysgrp.arc", entry, 0, sizeof header) != 0 || header[4] != 32 || header[5])
		return 0;
	int width = header[0] | header[1] << 8, height = header[2] | header[3] << 8;
	if((width != 480 && width != 486) || (height != 35 && height != 36) ||
		!Bmp_Alloc(&gSubpageBackArt, width, height, PM_ARGB32))
		return 0;
	if(LoadFileRangeDecoded(gSubpageBackArt.pixels, "sysgrp.arc", entry, sizeof header, width * height * 4) != 0)
		Bmp_Free(&gSubpageBackArt);
	return gSubpageBackArt.pixels != NULL;
}

enum { FOOTER_PAD_OK, FOOTER_PAD_CANCEL, FOOTER_PAD_BACK, FOOTER_PAD_RESET };

static MobilePadAction_t FooterPadAction(int kind)
{
	return kind == FOOTER_PAD_OK ? PAD_DOCK : kind == FOOTER_PAD_RESET ? PAD_TITLE : PAD_BACK;
}

static int SettingsFooterPressed(int slot)
{
	static const int kinds[] = {FOOTER_PAD_OK, FOOTER_PAD_CANCEL, FOOTER_PAD_RESET};
	return gFooterActivation == slot + 1 ||
		(MobilePad_ActionHeld(FooterPadAction(kinds[slot])) && !gPadSettings.editing) ||
		(MobilePad_ConfirmHeld() && gPadSettings.footer == slot + 1);
}

static int StampBoundFooter(Bmp_t* dst, const Bmp_t* source, MobileViewport_t cell, int kind)
{
	MobileViewport_t fit = MobileViewport_Fit(source->w, source->h, cell);
	int button = MobilePad_GetBinding(FooterPadAction(kind));
	static const char* const captions[] = {"決定", "キャンセル", "戻る", "初期化"};
	Bmp_t localized = {0};
	if(PortraitPanel_LocalizedButtonArt(&localized, source,
		(Rect_t){19, 6, source->w - 19, source->h - 7}, captions[kind], button, 1, FVHD_BUTTON_INK))
	{
		int stamped = StampEdgeSafe(dst, &localized, fit, STAMP_PLAIN);
		Bmp_Free(&localized);
		return stamped;
	}
	if(!MobilePad_IsActive())
		return StampEdgeSafe(dst, source, fit, STAMP_PLAIN);
	if(button == PAD_UNBOUND)
		return StampEdgeSafe(dst, source, fit, STAMP_PLAIN);
	if(gSteam)
	{
		/* Bounds include the original ink and antialiasing in all three states. */
		static const Rect_t captions[] = {{59, 10, 109, 34}, {20, 10, 147, 34},
			{40, 7, 121, 28}, {33, 10, 134, 34}};
		int height = kind == FOOTER_PAD_BACK ? 35 : 43;
		int width = kind == FOOTER_PAD_BACK ? 160 : 168;
		Bmp_t arranged = {0};
		if(source->w == width && source->h == height && PortraitPanel_BoundButtonArt(
			&arranged, source, captions[kind], button, 0x00142729u))
			source = &arranged;
		int stamped = StampEdgeSafe(dst, source, fit, STAMP_PLAIN);
		Bmp_Free(&arranged);
		return stamped;
	}
	/* Preserve the FVHD label and rim. Only the small authored symbol is
	 * replaced, sampling the surrounding plate on each scanline. */
	static const Rect_t icons[] = {{34, 6, 64, 37}, {20, 6, 47, 37}, {34, 5, 59, 30}, {29, 8, 55, 35}};
	const Rect_t icon = icons[kind];
	Bmp_t clean;
	if(source->bpp != 4 || source->w < 150 || source->h <= icon.b ||
		!Bmp_Alloc(&clean, source->w, source->h, source->mode))
		return StampEdgeSafe(dst, source, fit, STAMP_PLAIN);
	Bmp_CopyRect(&clean, source);
	for(int y = icon.t; y <= icon.b; ++y)
	{
		uint32_t* row = (uint32_t*)(clean.pixels + y * clean.pitch);
		for(int x = icon.l; x <= icon.r; ++x)
			row[x] = row[icon.l - 1];
	}
	int stamped = StampEdgeSafe(dst, &clean, fit, STAMP_PLAIN);
	Bmp_Free(&clean);
	int size = fit.height * 3 / 5;
	int centerX = fit.x + (icon.l + icon.r + 1) * fit.width / (source->w * 2);
	int centerY = fit.y + fit.height / 2;
	MobileViewport_t glyph = {centerX - size / 2, centerY - size / 2, size, size};
	PortraitPanel_PadGlyph(dst, glyph, button, FVHD_BUTTON_INK);
	return stamped;
}

static int StampSettingsFooter(Bmp_t* dst, int32_t id, MobileViewport_t cell, int slot)
{
	Bmp_t art;
	static const int kinds[] = {FOOTER_PAD_OK, FOOTER_PAD_CANCEL, FOOTER_PAD_RESET};
	if((gMobileJapanese || MobilePad_IsActive()) && id >= 0 && BmpMgr_GetInfo(gPanelBmpMgr, &art, id))
		return StampBoundFooter(dst, &art, cell, kinds[slot]);
	return StampButtonWidth(dst, id, cell, 0);
}

static MobileViewport_t SubpageFooterCell(int slot, int count, int landscape)
{
	int rightAligned = !gDraft.leftHandControls;
	if(!landscape)
		return FooterCell(rightAligned ? count - 1 - slot : 2 - slot);
	MobileViewport_t left = PadNativeSettingCell(FOOTER, 2);
	MobileViewport_t next = PadNativeSettingCell(FOOTER, 1);
	MobileViewport_t right = PadNativeSettingCell(FOOTER, 0);
	int step = next.x - left.x;
	int width = BGI_MIN(left.width, BGI_MIN(next.width, right.width));
	int end = right.x + right.width;
	return (MobileViewport_t){rightAligned ? end - width - (count - 1 - slot) * step : left.x + slot * step,
		left.y, width, left.height};
}

enum { SUBPAGE_FOOTER_GENERIC, SUBPAGE_FOOTER_BACK, SUBPAGE_FOOTER_IMPORT };

static int StampImportFooter(Bmp_t* dst, const Bmp_t* source, MobileViewport_t cell)
{
	Bmp_t art = {0}, label = {0};
	char encoded[96];
	const char* text = ConfigLabelText((Label_t){"IMPORT", "読み込む"}, encoded);
	uint32_t ink = gSteam ? 0x00142729u : FVHD_BUTTON_INK;
	if(!PortraitPanel_RenderCaption(&label, gMobileJapanese ? "sans" : "Times New Roman",
		gSteam && !gMobileJapanese, text, source->h * 4 / 5, ink, ink))
		return 0;
	if(!Bmp_Alloc(&art, source->w, source->h, source->mode))
	{
		Bmp_Free(&label);
		return 0;
	}
	Bmp_CopyRect(&art, source);
	PortraitPanel_ClearCaption(&art, (Rect_t){22, 6, source->w - 22, source->h - 7});
	int button = MobilePad_IsActive() ? MobilePad_GetBinding(PAD_CONFIRM) : PAD_UNBOUND;
	MobileViewport_t caption, glyph;
	PortraitPanel_ButtonContent((MobileViewport_t){0, 0, art.w, art.h}, label.w - 8,
		button == PAD_UNBOUND ? 0 : source->h * 3 / 5, 1, &caption, &glyph);
	Bmp_t writing = label;
	Bmp_Crop(&writing, &(Rect_t){4, 1, label.w - 5, label.h - 2});
	MobileViewport_t fit = MobileViewport_Fit(writing.w, writing.h, caption);
	if(fit.width && fit.height)
		PortraitPanel_Stamp(&art, &writing, fit.x, fit.y, fit.width, fit.height);
	if(glyph.width)
		PortraitPanel_PadGlyph(&art, glyph, button, ink);
	int stamped = StampEdgeSafe(dst, &art, MobileViewport_Fit(art.w, art.h, cell), STAMP_PLAIN);
	Bmp_Free(&label);
	Bmp_Free(&art);
	return stamped;
}

static void SubpageFooterButton(Bmp_t* dst, int slot, int count, int landscape, Label_t label, int action, int style)
{
	MobileViewport_t cell = SubpageFooterCell(slot, count, landscape);
	if(!landscape)
	{
		cell.x += 3;
		cell.width -= 6;
	}
	int back = style == SUBPAGE_FOOTER_BACK;
	int state = gSubpageClicked == action || (back && MobilePad_ActionHeld(PAD_BACK)) ||
		(action == CONTROLLER_RESTORE && MobilePad_ActionHeld(PAD_TITLE)) ||
		(MobilePad_ConfirmHeld() && gPadSettings.transfer == action) ? 2 : gTransferHighlight == action ||
		(MobilePad_IsActive() && gPadSettings.transfer == action) ? 1 : 0;
	if(style != SUBPAGE_FOOTER_GENERIC && LoadSubpageBackArt())
	{
		Bmp_t art = gSubpageBackArt;
		int width = art.w / 3;
		Bmp_Crop(&art, &(Rect_t){state * width, 0, (state + 1) * width - 1, art.h - 1});
		if(back ? StampBoundFooter(dst, &art, cell, FOOTER_PAD_BACK) : StampImportFooter(dst, &art, cell))
		{
			AddTransferHit(cell, action);
			return;
		}
	}
	if(gController.page == CONTROLLER_HOME && action == CONTROLLER_RESTORE)
	{
		const PanelButton_t* original = gPanel->buttons[gOffsets[FOOTER] + 2].button;
		int id = state == 2 ? original->bmpSelected : state == 1 ? original->bmpFocus : original->bmpNormal;
		Bmp_t art;
		if(BmpMgr_GetInfo(gPanelBmpMgr, &art, id < 0 ? original->bmpNormal : id))
		{
			StampBoundFooter(dst, &art, cell, FOOTER_PAD_RESET);
			AddTransferHit(cell, action);
			return;
		}
	}
	if(!landscape)
	{
		cell.y += (cell.height - 58) / 2;
		cell.height = 58;
	}
	int binding = back || action == CONTROLLER_RESTORE ?
		MobilePad_GetBinding(FooterPadAction(back ? FOOTER_PAD_BACK : FOOTER_PAD_RESET)) :
		style == SUBPAGE_FOOTER_IMPORT ? MobilePad_GetBinding(PAD_CONFIRM) : PAD_UNBOUND;
	PaintOptionButton(dst, cell, label, state, binding);
	AddTransferHit(cell, action);
}

static void PaintTransferPage(Bmp_t* dst, MobileViewport_t body, int landscape)
{
	TransferPage_t page;
	SaveTransferPage_Describe(&page);
	if(!gPadSettings.transfer && MobilePad_IsActive())
		gPadSettings.transfer = page.importAction;
	gTransferHitCount = 0;
	int inset = landscape ? 32 : 16;
	body.x += inset;
	body.width -= 2 * inset;
	int headingHeight = landscape ? LAND_HEADING : PORTRAIT_HEADING;
	int contextHeight = page.context.en ? BGI_MIN(52, body.height / 10) : 0;
	int gap = landscape ? 16 : 12;
	PaintConfigHeading(dst, body.x, body.x + body.width, body.y, headingHeight,
		(Label_t){page.heading.en, page.heading.ja});
	if(page.context.en)
		Text(dst, body.x, body.y + headingHeight, body.width, contextHeight,
			(Label_t){page.context.en, page.context.ja}, WHITE_INK, TEXT_LEFT);
	int y = body.y + headingHeight + contextHeight + gap;
	int row = BGI_MIN(landscape ? LAND_SUBPAGE_ROW : ROW,
		(body.y + body.height - y - 78) / BGI_MAX(1, page.count));
	int arrow = SubpageArrowX(landscape);
	for(int i = 0; i < page.count && row > 0; ++i)
	{
		const TransferButton_t* button = &page.buttons[i];
		SubpageLink(dst, (MobileViewport_t){body.x, y + i * row, arrow + 60 - body.x, row}, arrow,
			(Label_t){button->text.en, button->text.ja}, button->action, 0, 0);
	}
	if(page.message.en && *page.message.en)
	{
		int note = y + (page.count ? row * page.count : 0);
		Text(dst, body.x, note, body.width, BGI_MIN(100, body.y + body.height - note),
			(Label_t){page.message.en, page.message.ja}, WHITE_INK, TEXT_LEFT);
	}
	for(int i = 0; i < page.footerCount; ++i)
	{
		int slot = (i + page.footerCount - 1) % page.footerCount;
		SubpageFooterButton(dst, slot, page.footerCount, landscape, (Label_t){page.footer[i].text.en, page.footer[i].text.ja},
			page.footer[i].action, i == 0 ? SUBPAGE_FOOTER_BACK :
			page.footer[i].action == page.importAction ? SUBPAGE_FOOTER_IMPORT : SUBPAGE_FOOTER_GENERIC);
	}
	PaintPadFocus(dst);
}

static int TransferHit(int x, int y)
{
	int action = 0, distance = 25;
	for(int i = 0; i < gTransferHitCount; ++i)
	{
		int hit = MobileScroll_HitDistance(gTransferHits[i].box, x, y, 12, 12);
		if(hit >= 0 && hit < distance)
			action = gTransferHits[i].action, distance = hit;
	}
	return action;
}

static void TransferRepaint(void)
{
	gTransferDirty = 1;
	gPointerRepaint = 1;
	Present_RequestFull();
}

static void QueueSubpageClick(int action)
{
	if(!action)
		return;
	gSubpageClicked = action;
	gSubpageClickTime = GetTicks();
	TransferRepaint();
}

static void OpenTransferPage(int returning)
{
	if(!returning)
		BeginSubpageFade();
	SaveTransferPage_Open();
	gPadSettings.transfer = returning && MobilePad_IsActive() ? SAVE_TRANSFER_PICK_SLOT : 0;
	gTransferHitCount = gTransferPressed = gTransferHover = gTransferHighlight = 0;
	TransferRepaint();
	if(getenv("BGI_PREVIEW_PRESENTATION"))
		fprintf(stderr, "mobile: in-game save transfers opened\n");
}

static void PaintSettingsPrompt(Bmp_t* dst, MobileViewport_t safe, Label_t prompt,
	MobileViewport_t buttons[2], int pressed)
{
	int width = BGI_MIN(540, safe.width * 4 / 5);
	int height = width * 250 / 480;
	int left = safe.x + (safe.width - width) / 2;
	int top = safe.y + (safe.height - height) / 2;
	Blit_Dim(dst, dst, 112);
	/* The original confirmation uses a pale translucent plate and a
	 * bright inner rim. Put the edition's original button plates over it. */
	for(int y = 0; y < height; ++y)
	{
		uint32_t* line = (uint32_t*)(dst->pixels + (top + y) * dst->pitch) + left;
		int v = BGI_MIN(y, height - 1 - y);
		for(int x = 0; x < width; ++x)
		{
			int u = BGI_MIN(x, width - 1 - x);
			int dx = BGI_MAX(0, 14 - u), dy = BGI_MAX(0, 14 - v);
			int corner = dx * dx + dy * dy;
			if(corner > 196)
				continue;
			int edge = corner >= 144 || BGI_MIN(u, v) < 2;
			int blend = edge ? 235 : 168 + BGI_MAX(0, 22 - BGI_MIN(u, v)) * 2;
			uint32_t tint = edge ? 0x00edf3f5 : 0x00c9d9e4;
			uint32_t pixel = line[x], result = 0;
			for(int shift = 0; shift < 24; shift += 8)
				result |= ((((pixel >> shift & 255u) * (256 - blend) +
					(tint >> shift & 255u) * blend) >> 8) << shift);
			line[x] = result;
		}
	}
	Text(dst, left + 18, top + height / 8, width - 36, height / 3, prompt, WHITE_INK, TEXT_CENTER);
	for(int i = 0; i < 2; ++i)
	{
		int w = width * 34 / 100, h = height / 5;
		buttons[i] = (MobileViewport_t){left + (i ? width * 54 / 100 : width * 12 / 100),
			top + height * 61 / 100, w, h};
		PaintOptionButton(dst, buttons[i],
			i ? (Label_t){"NO", "いいえ"} : (Label_t){"YES", "はい"}, pressed == i + 1 ? 2 : pressed == -(i + 1) ? 1 : 0,
			gController.restore ? (i ? PAD_EAST : PAD_SOUTH) : MobilePad_GetBinding(i ? PAD_BACK : PAD_CONFIRM));
	}
}

static void PaintConfigPrompt(Bmp_t* dst, MobileViewport_t safe)
{
	Label_t label = gSettingsPrompt == SETTINGS_PROMPT_RESET ?
		(Label_t){"Reset settings to defaults?", "設定を初期化しますか？"} :
		gSettingsPrompt == SETTINGS_PROMPT_SETUP ?
			(Label_t){"Return to Game Setup?", "ゲームセットアップに戻りますか？"} :
			(Label_t){"Discard unsaved changes?", "変更を破棄しますか？"};
	PaintSettingsPrompt(dst, safe, label, gSettingsPromptButtons,
		gSettingsPromptDecision ? gSettingsPromptDecision : MobilePad_ConfirmHeld() ? 1 :
			MobilePad_ActionHeld(PAD_BACK) ? 2 : gSettingsPromptHold ? -gSettingsPromptPressed : 0);
}

void SettingsPanel_HudPrompt(Bmp_t* dst, MobileViewport_t safe, int prompt, MobileViewport_t buttons[2], int pressed)
{
	static const Label_t labels[] = {
		{"Restore this element?", "この項目を初期化しますか？"},
		{"Reset all layouts?", "レイアウトを初期化しますか？"},
		{"Discard unsaved changes?", "変更を破棄しますか？"}
	};
	if(prompt >= 1 && prompt <= (int)BGI_COUNTOF(labels))
		PaintSettingsPrompt(dst, safe, labels[prompt - 1], buttons, pressed);
}

static const Label_t kControllerFamilies[] = {
	[PAD_FAMILY_AUTO] = {"Automatic", "自動"},
	[PAD_FAMILY_PLAYSTATION] = {"Icons 1", "アイコン 1"},
	[PAD_FAMILY_XBOX] = {"Icons 2", "アイコン 2"},
	[PAD_FAMILY_NINTENDO] = {"Icons 3", "アイコン 3"},
	[PAD_FAMILY_GENERIC] = {"Icons 4", "アイコン 4"}
};

static const Label_t kControllerActions[] = {
	{"Confirm", "決定"}, {"Back", "戻る"}, {"Return to Title", "タイトルに戻る"},
	{"Focus Dock", "操作バーに移動"}, {"Pause Menu", "ポーズメニュー"}, {"Skip", "スキップ"}
};

static int ControllerCanUnassign(void)
{
	return gController.binding != PAD_CONFIRM && gController.binding != PAD_BACK &&
		gController.binding != PAD_PAUSE;
}

static int SubpageActive(void)
{
	return gController.page || SaveTransferPage_Active();
}

static void ChangeControllerPage(int page, int focus)
{
	if(page != gController.page)
		BeginSubpageFade();
	MobilePad_CancelPending();
	gController.page = page;
	gPadSettings.transfer = focus;
	gController.message = (Label_t){0};
	gTransferHitCount = gTransferPressed = gTransferHover = gTransferHighlight = 0;
	TransferRepaint();
}

static void OpenControllerPage(void)
{
	MobilePad_SetRecoveryMode(PAD_RECOVERY_BINDINGS);
	ChangeControllerPage(CONTROLLER_HOME, 0);
}

static void CloseControllerPage(void)
{
	if(gController.page)
		BeginSubpageFade();
	MobilePad_SetRecoveryMode(PAD_RECOVERY_NONE);
	MobilePad_TakeCaptureResult();
	memset(&gController, 0, sizeof gController);
	ChangeControllerPage(CONTROLLER_CLOSED, 0);
}

static void ControllerRestorePrompt(int open)
{
	MobilePad_SetRecoveryMode(open ? PAD_RECOVERY_RESTORE : PAD_RECOVERY_BINDINGS);
	MobilePad_TakeCaptureResult();
	if(open)
		gController.restoreFocus = gPadSettings.transfer;
	gController.restore = open;
	gPadSettings.transfer = open ? 0 : gController.restoreFocus;
	gTransferHitCount = gTransferPressed = gTransferHover = gTransferHighlight = 0;
	TransferRepaint();
}

static int ControllerBack(void)
{
	if(!gController.page)
		return 0;
	if(gController.restore)
		ControllerRestorePrompt(0);
	else if(MobilePad_CaptureState() == PAD_CAPTURE_ACTIVE)
	{
		MobilePad_CancelCapture();
		TransferRepaint();
	}
	else if(gController.page == CONTROLLER_MANUAL)
		ChangeControllerPage(CONTROLLER_BINDING, CONTROLLER_SHOW_MANUAL);
	else if(gController.page != CONTROLLER_HOME)
		ChangeControllerPage(CONTROLLER_HOME, gController.page == CONTROLLER_FAMILY ? CONTROLLER_SHOW_FAMILY :
			CONTROLLER_BIND_FIRST + gController.binding - PAD_CONFIRM);
	else
		CloseControllerPage();
	return 1;
}

int SettingsPanel_TransferBack(void)
{
	if(gSubpageFade.source.pixels || gSubpageClicked)
		return 1;
	if(ControllerBack())
		return 1;
	if(!SaveTransferPage_Active())
		return 0;
	BeginSubpageFade();
	SaveTransferPage_Back();
	gTransferHitCount = gTransferPressed = gTransferHover = gTransferHighlight = 0;
	TransferRepaint();
	return 1;
}

static Label_t ControllerButtonLabel(int button)
{
	const char* label = MobilePad_ButtonLabel(button);
	return (Label_t){label, button == PAD_UNBOUND ? "割り当てなし" : label};
}

static Label_t ControllerValueLabel(Label_t setting, Label_t value, char en[96], char ja[128])
{
	snprintf(en, 96, "%s  /  %s", setting.en, value.en);
	snprintf(ja, 128, "%s  /  %s", setting.ja, value.ja);
	return (Label_t){en, ja};
}

static void PaintControllerButton(Bmp_t* dst, MobileViewport_t cell, Label_t label, int action, int selected,
	MobilePadFamily_t family, int button)
{
	if(button == PAD_UNBOUND)
	{
		SubpageButton(dst, cell, label, action, selected);
		return;
	}
	int focus = MobilePad_IsActive() && gPadSettings.transfer == action;
	int pressed = gSubpageClicked == action || (focus && MobilePad_ConfirmHeld());
	PaintOptionPlate(dst, cell, pressed ? 2 : selected || focus || gTransferHighlight == action);
	char sjis[96];
	const char* text = ConfigLabelText(label, sjis);
	MobileViewport_t caption, glyph;
	PortraitPanel_ButtonContent(cell, TextWidth(text, gFont) + 9,
		BGI_MIN(cell.height - 8, gFont->size + 8), 1, &caption, &glyph);
	uint32_t ink = gSteam ? 0x00142729u : FVHD_BUTTON_INK;
	if(glyph.width)
		PortraitPanel_PadGlyphForFamily(dst, glyph, family, button, ink);
	DrawConfigInk(dst, caption.x, caption.y, caption.width, caption.height, text, ink, TEXT_CENTER, 0, gFont, &gGlyph, 0);
	AddTransferHit(cell, action);
}

static void PaintControllerPage(Bmp_t* dst, MobileViewport_t body, int landscape)
{
	gTransferHitCount = 0;
	int bindingIndex = BGI_MAX(0, (int)gController.binding - PAD_CONFIRM);
	const Label_t binding = kControllerActions[bindingIndex];
	const MobilePadFamily_t family = MobilePad_GetFamily();
	const MobilePadFamily_t detectedFamily = MobilePad_DetectedFamily();
	const MobilePadFamily_t effectiveFamily = family == PAD_FAMILY_AUTO ? detectedFamily : family;
	gController.renderedDetectedFamily = detectedFamily;
	const int capture = MobilePad_CaptureState() == PAD_CAPTURE_ACTIVE;
	const int button = MobilePad_GetBinding(gController.binding);
	char en[96], ja[128];
	const Label_t status = ControllerValueLabel(binding, ControllerButtonLabel(button), en, ja);
	Label_t heading = kLabels[CONTROLLER_CONFIG], detail = {0}, hint = {0};
	if(gController.page == CONTROLLER_FAMILY)
		heading = (Label_t){"Controller Icons", "コントローラーの表示"};
	else if(gController.page == CONTROLLER_BINDING || gController.page == CONTROLLER_MANUAL)
	{
		heading = gController.page == CONTROLLER_MANUAL ? (Label_t){"Choose a Button", "ボタンを選ぶ"} : binding;
		detail = gController.page == CONTROLLER_MANUAL ? status : ControllerButtonLabel(button);
	}
	if(capture)
	{
		detail = (Label_t){"Press and release a button", "ボタンを押して離してください"};
		hint = (Label_t){"Hold the right face button to cancel", "右のフェイスボタンを長押しでキャンセル"};
		if(ControllerCanUnassign())
			hint = (Label_t){"Hold right face to cancel, lower face to clear", "右の長押しでキャンセル、下の長押しで解除"};
	}
	else if(gController.page == CONTROLLER_HOME)
		hint = (Label_t){"Hold D-pad Right to restore defaults", "方向キー右を長押しで初期化"};
	int gap = landscape ? 16 : 12;
	int left = body.x + gap, width = body.width - 2 * gap;
	int top = body.y + gap;
	PaintConfigHeading(dst, left, left + width, top, landscape ? LAND_HEADING : PORTRAIT_HEADING, heading);
	top += landscape ? LAND_HEADING : PORTRAIT_HEADING;
	if(detail.en)
	{
		int badge = !capture && button != PAD_UNBOUND ? 36 : 0;
		int end = Text(dst, left, top, width - badge, 42, detail, WHITE_INK, TEXT_LEFT);
		if(badge)
			PortraitPanel_PadGlyphForFamily(dst, (MobileViewport_t){end + 4, top, badge - 4, 42}, effectiveFamily, button, WHITE_INK);
		top += 42;
	}
	top += gap;
	int manual = gController.page == CONTROLLER_MANUAL;
	int columns = manual ? 3 : 1;
	int count = gController.page == CONTROLLER_HOME ? BGI_COUNTOF(kControllerActions) + 2 :
		gController.page == CONTROLLER_FAMILY ? BGI_COUNTOF(kControllerFamilies) :
		gController.page == CONTROLLER_MANUAL ? PAD_BUTTONS - 4 + ControllerCanUnassign() :
		capture ? 1 : 2 + ControllerCanUnassign();
	int rows = (count + columns - 1) / columns;
	int row = BGI_MIN(landscape ? LAND_SUBPAGE_ROW : ROW, (body.y + body.height - top - 92) / rows);
	int cellW = (width + gap) / columns - gap, cellH = BGI_MIN(70, row - gap);
	int valueX = SubpageArrowX(landscape);
	int option = 0;
	for(int i = 0; i < count; ++i)
	{
		MobileViewport_t cell = {left + i % columns * (cellW + gap), top + i / columns * row,
			cellW, cellH};
		int action, selected = 0, iconButton = PAD_UNBOUND, icons = 0;
		MobilePadFamily_t iconFamily = effectiveFamily;
		Label_t label;
		char labelEn[96], labelJa[128];
		if(gController.page == CONTROLLER_HOME)
		{
			if(i == 0)
			{
				action = CONTROLLER_SHOW_FAMILY;
				label = ControllerValueLabel((Label_t){"Icon Style", "表示"},
					kControllerFamilies[family], labelEn, labelJa);
				iconButton = PAD_SOUTH;
				icons = 4;
			}
			else if(i == 1)
			{
				MobileViewport_t values = {valueX, cell.y, body.x + body.width - valueX, row};
				ChoiceLayout_t layout = LayoutChoices(kOnOff, 2, values.x, values.width);
				SettingState_t state = {.mobile = gDraft};
				Text(dst, left, cell.y, valueX - left, row, (Label_t){"Vibration", "振動"}, WHITE_INK, TEXT_LEFT);
				PaintChoices(dst, &state, CONTROLLER_VIBRATION, kOnOff, 2, values);
				int pad = layout.gap / 2;
				for(int j = 0; j < 2; ++j)
					AddTransferHit((MobileViewport_t){layout.left[j] - pad, cell.y, layout.width[j] + 2 * pad, row},
						CONTROLLER_VIBRATION_ON + j);
				continue;
			}
			else
			{
				action = CONTROLLER_BIND_FIRST + i - 2;
				iconButton = MobilePad_GetBinding((MobilePadAction_t)(PAD_CONFIRM + i - 2));
				label = kControllerActions[i - 2];
				if(iconButton == PAD_UNBOUND)
					label = ControllerValueLabel(label, ControllerButtonLabel(PAD_UNBOUND), labelEn, labelJa);
				else
					icons = 1;
			}
		}
		else if(gController.page == CONTROLLER_FAMILY)
		{
			action = CONTROLLER_FAMILY_FIRST + i;
			label = kControllerFamilies[i];
			selected = i == (int)family;
			iconFamily = i == PAD_FAMILY_AUTO ? detectedFamily : (MobilePadFamily_t)i;
			iconButton = PAD_SOUTH;
			icons = 4;
		}
		else if(gController.page == CONTROLLER_MANUAL && i < PAD_BUTTONS - 4)
		{
			while(!MobilePad_IsBindable(option))
				++option;
			action = CONTROLLER_BUTTON_FIRST + option;
			label = ControllerButtonLabel(option);
			iconButton = option;
			selected = option++ == button;
		}
		else if(gController.page == CONTROLLER_BINDING && i == 0)
		{
			action = capture ? CONTROLLER_CANCEL_CAPTURE : CONTROLLER_CAPTURE;
			label = capture ? (Label_t){"Cancel Capture", "入力を中止"} : (Label_t){"Capture Button", "ボタンを入力"};
		}
		else if(gController.page == CONTROLLER_BINDING && i == 1)
		{
			action = CONTROLLER_SHOW_MANUAL;
			label = (Label_t){"Choose Manually", "手動で選ぶ"};
		}
		else
		{
			action = CONTROLLER_UNASSIGN;
			label = ControllerButtonLabel(PAD_UNBOUND);
			selected = button == PAD_UNBOUND;
		}
		if(manual)
			PaintControllerButton(dst, cell, label, action, selected, effectiveFamily, iconButton);
		else
		{
			int size = BGI_MIN(gFont->size + 8, row - 8), stride = size + 6;
			int arrow = valueX + icons * stride;
			SubpageLink(dst, (MobileViewport_t){left, cell.y, arrow + 60 - left, row},
				arrow, label, action, selected, icons * stride);
			for(int j = 0; j < icons; ++j)
				PortraitPanel_PadGlyphForFamily(dst,
					(MobileViewport_t){valueX + j * stride, cell.y, size, row},
					iconFamily, iconButton + j, WHITE_INK);
		}
	}
	int note = top + rows * row;
	if(gController.message.en)
	{
		Text(dst, left, note, width, 44, gController.message, WHITE_INK, TEXT_LEFT);
		note += 44;
	}
	if(hint.en)
		Text(dst, left, note, width, 44, hint, MUTED_INK, TEXT_LEFT);
	int footerCount = gController.page == CONTROLLER_HOME ? 2 : 1;
	SubpageFooterButton(dst, footerCount - 1, footerCount, landscape, (Label_t){"BACK", "戻る"},
		CONTROLLER_BACK, SUBPAGE_FOOTER_BACK);
	if(gController.page == CONTROLLER_HOME)
		SubpageFooterButton(dst, 0, footerCount, landscape, kFooter[2], CONTROLLER_RESTORE, SUBPAGE_FOOTER_GENERIC);
	if(gController.restore)
	{
		MobileViewport_t buttons[2];
		MobileViewport_t safe = {body.x, 0, body.width, dst->h};
		PaintSettingsPrompt(dst, safe, (Label_t){"Restore controller defaults?", "初期設定に戻しますか？"},
			buttons, MobilePad_ConfirmHeld() || gSubpageClicked == CONTROLLER_RESTORE_YES ||
				gTransferHighlight == CONTROLLER_RESTORE_YES ? 1 :
				MobilePad_ActionHeld(PAD_BACK) || gSubpageClicked == CONTROLLER_RESTORE_NO || gTransferHighlight == CONTROLLER_RESTORE_NO ? 2 : 0);
		gTransferHitCount = 0;
		AddTransferHit(buttons[0], CONTROLLER_RESTORE_YES);
		AddTransferHit(buttons[1], CONTROLLER_RESTORE_NO);
	}
	PaintPadFocus(dst);
}

static Label_t ControllerError(MobilePadBindResult_t result)
{
	return result == PAD_BIND_IO_ERROR ? (Label_t){"Could not save controller settings", "設定を保存できませんでした"} :
		(Label_t){"That assignment would remove a required control", "必須ボタンの割り当てを外せません"};
}

static void ControllerActivate(int action)
{
	if(action == CONTROLLER_BACK)
		ControllerBack();
	else if(action == CONTROLLER_RESTORE)
		ControllerRestorePrompt(1);
	else if(action == CONTROLLER_RESTORE_NO || action == CONTROLLER_RESTORE_YES)
	{
		ControllerRestorePrompt(0);
		if(action == CONTROLLER_RESTORE_YES)
		{
			MobilePadBindResult_t result = MobilePad_RestoreDefaults();
			ChangeControllerPage(CONTROLLER_HOME, CONTROLLER_RESTORE);
			if(result == PAD_BIND_OK)
			{
				ReadingPrefs_t prefs = Reading_GetPrefs();
				int resetVibration = 1;
				if(prefs.controllerVibrationOff)
				{
					prefs.controllerVibrationOff = 0;
					resetVibration = Reading_SavePrefs(prefs);
				}
				if(resetVibration)
				{
					gOpened.mobile.controllerVibrationOff = gDraft.controllerVibrationOff = 0;
					gController.message = (Label_t){"Controller defaults restored", "初期設定に戻しました"};
				}
				else
					gController.message = (Label_t){"Bindings reset. Vibration could not be saved.",
						"割り当てを初期化しました。振動の設定は保存できませんでした"};
			}
			else
				gController.message = ControllerError(result);
		}
	}
	else if(action == CONTROLLER_SHOW_FAMILY)
		ChangeControllerPage(CONTROLLER_FAMILY, CONTROLLER_FAMILY_FIRST + MobilePad_GetFamily());
	else if(action == CONTROLLER_VIBRATION_ON || action == CONTROLLER_VIBRATION_OFF)
		SetOption(CONTROLLER_VIBRATION, action == CONTROLLER_VIBRATION_OFF);
	else if(action == CONTROLLER_CAPTURE)
	{
		gController.message = MobilePad_BeginCapture(gController.binding) ? (Label_t){0} :
			(Label_t){"Connect a controller or choose a button manually", "コントローラーを接続するか、手動で選択してください"};
		gPadSettings.transfer = 0;
	}
	else if(action == CONTROLLER_CANCEL_CAPTURE)
		MobilePad_CancelCapture();
	else if(action == CONTROLLER_SHOW_MANUAL)
	{
		int button = MobilePad_GetBinding(gController.binding);
		ChangeControllerPage(CONTROLLER_MANUAL, button == PAD_UNBOUND ? CONTROLLER_UNASSIGN :
			CONTROLLER_BUTTON_FIRST + button);
	}
	else if(action >= CONTROLLER_BIND_FIRST && action < CONTROLLER_FAMILY_FIRST)
	{
		gController.binding = (MobilePadAction_t)(PAD_CONFIRM + action - CONTROLLER_BIND_FIRST);
		ChangeControllerPage(CONTROLLER_BINDING, CONTROLLER_CAPTURE);
	}
	else if(action >= CONTROLLER_FAMILY_FIRST && action < CONTROLLER_BUTTON_FIRST)
	{
		MobilePadBindResult_t result = MobilePad_SetFamily((MobilePadFamily_t)(action - CONTROLLER_FAMILY_FIRST));
		if(result == PAD_BIND_OK)
			ChangeControllerPage(CONTROLLER_HOME, CONTROLLER_SHOW_FAMILY);
		else
			gController.message = ControllerError(result);
	}
	else if(action == CONTROLLER_UNASSIGN || action >= CONTROLLER_BUTTON_FIRST)
	{
		MobilePadBindResult_t result = MobilePad_Bind(gController.binding,
			action == CONTROLLER_UNASSIGN ? PAD_UNBOUND : action - CONTROLLER_BUTTON_FIRST);
		if(result == PAD_BIND_OK)
		{
			ChangeControllerPage(CONTROLLER_BINDING, CONTROLLER_SHOW_MANUAL);
			gController.message = (Label_t){"Assignment saved", "割り当てを保存しました"};
		}
		else
			gController.message = ControllerError(result);
	}
}

static void SubpageActivate(int action)
{
	if(!action)
		return;
	if(gController.page)
		ControllerActivate(action);
	else
	{
		BeginSubpageFade();
		gPadSettings.transfer = 0;
		SaveTransferPage_Activate(action);
	}
	gTransferHitCount = 0;
	TransferRepaint();
}

static void PaintScrollBar(Bmp_t* sheet, int x, int y, int height, int content, int scroll)
{
	int overflow = content - height;
	if(overflow <= 0 || gScrollBar.opacity <= 0)
		return;
	int thumb = height * height / content;
	int top = y + (height - thumb) * scroll / overflow;
	Bmp_t line = *sheet, handle = *sheet;
	const Rect_t track = {x, y, x + 1, y + height - 1};
	const Rect_t marker = {x, top, x + 2, top + thumb - 1};
	Bmp_Crop(&line, &track);
	Blit_Tint(&line, &line, 0x006c7484, gScrollBar.opacity / 2);
	Bmp_Crop(&handle, &marker);
	Blit_Tint(&handle, &handle, 0x00ecf0f8, gScrollBar.opacity);
}

static MobileViewport_t SliderFeedbackCell(int group, int option, int count, int landscape)
{
	if(landscape && !MobileSlider(group))
		return PadNativeSettingCell(group, option);
	MobileViewport_t track = SliderScreenTrack(group, count);
	int size = landscape ? 25 : BGI_MIN(23, track.width / count - 3);
	return StepCell(track, count, option, size);
}

static void PaintSliderTrailTile(Bmp_t* dst, int32_t id, MobileViewport_t cell, int opacity)
{
	Bmp_t art, tile;
	if(id < 0 || !BmpMgr_GetInfo(gPanelBmpMgr, &art, id))
		return;
	MobileViewport_t fit = MobileViewport_Fit(art.w, art.h, cell);
	if(!fit.width || !fit.height || !Bmp_Alloc(&tile, fit.width, fit.height, art.mode))
		return;
	Blit_Scale(&tile, &art, (tile.w << 16) / art.w, (tile.h << 16) / art.h);
	Bmp_Blit(dst, fit.x, fit.y, &tile, art.mode == PM_ARGB32, 256 - opacity);
	Bmp_Free(&tile);
}

static int LandscapeFooterTop(void)
{
	int safeBottom = gWideConfigChrome.pixels ? gWideConfigSafe.y + gWideConfigSafe.height : 960;
	return BGI_MIN(LAND_FOOTER_TOP, safeBottom - 126);
}

static int LandscapeListBottom(void)
{
	return LandscapeFooterTop() - 23;
}

static void PaintSliderFeedback(Bmp_t* dst, const SettingState_t* state, int landscape)
{
	int held = gConfigPointer.mode == CONFIG_SLIDING;
	int group = held ? gConfigPointer.group : gPadSettings.editing ? gPadSettings.group : 0;
	int option = held ? gConfigPointer.option : gPadSettings.option;
	int count = SliderCount(group);
	if(!gPanel || !count || (unsigned)option >= (unsigned)count)
		return;
	int32_t active = state->square[1];
	if(!MobileSlider(group))
	{
		const PanelButton_t* button = gPanel->buttons[gOffsets[group] + option].button;
		active = button->bmpSelected >= 0 ? button->bmpSelected : state->art[group][option];
	}
	int top = landscape ? LAND_LIST_TOP + LAND_LOGO_CLEARANCE : gListTop;
	int bottom = landscape ? LandscapeListBottom() : gListTop + gBodyHeight;
	uint32_t now = GetTicks();
	for(int i = 0; gSliderTrail.group == group && i < gSliderTrail.count; ++i)
	{
		const SliderTrail_t* trail = &gSliderTrail.trail[i];
		uint32_t age = now - trail->at;
		if(trail->option == option || age >= SLIDER_TRAIL_MS)
			continue;
		MobileViewport_t cell = SliderFeedbackCell(group, trail->option, count, landscape);
		if(cell.y >= top && cell.y + cell.height <= bottom)
			PaintSliderTrailTile(dst, active, cell, (SLIDER_TRAIL_MS - age) * 116 / SLIDER_TRAIL_MS);
	}
	MobileViewport_t cell = SliderFeedbackCell(group, option, count, landscape);
	if(cell.width <= 0 || cell.height <= 0)
		return;
	int growX = BGI_MAX(2, (cell.width + 5) / 10), growY = BGI_MAX(2, (cell.height + 5) / 10);
	cell = (MobileViewport_t){cell.x - growX, cell.y - growY, cell.width + 2 * growX, cell.height + 2 * growY};
	if(cell.y >= top && cell.y + cell.height <= bottom)
		StampButtonWidth(dst, active, cell, 0);
}

/* Fade the moving ink into the plate at its edges. The glass itself is continuous. */
static void FadeConfigListEdges(Bmp_t* dst, const Bmp_t* chrome, int top, int bottom, int above, int below)
{
	int depth = BGI_MIN(28, (bottom - top) / 4);
	for(int i = 0; i < depth; ++i)
	{
		int rows[] = {top + i, bottom - 1 - i};
		int active[] = {above, below};
		for(int edge = 0; edge < 2; ++edge)
			if(active[edge])
			{
				Rect_t rect = {0, rows[edge], dst->w - 1, rows[edge]};
				Bmp_t ink = *dst, glass = *chrome;
				Bmp_Crop(&ink, &rect);
				Bmp_Crop(&glass, &rect);
				Blit_Blend(&ink, &glass, i * 256 / depth);
			}
	}
}

static void PaintScreen(const SettingState_t* state)
{
	Blit_Copy(&gSheet, &gChrome);
	if(gController.page)
	{
		PaintControllerPage(&gSheet, (MobileViewport_t){LEFT, gListTop + 6, RIGHT - LEFT, gBodyHeight - 10}, 0);
		PaintPortraitLogo();
		return;
	}
	if(SaveTransferPage_Active())
	{
		PaintTransferPage(&gSheet, (MobileViewport_t){LEFT, gListTop + 6, RIGHT - LEFT, gBodyHeight - 10}, 0);
		PaintPortraitLogo();
		return;
	}
	Bmp_t list = *ListArtwork();
	int visualScroll = gScroll + MobileScroll_EdgeOffset(&gConfigMomentum);
	int clipTop = gTop + 3;
	int start = BGI_MAX(0, visualScroll + clipTop - gListTop);
	int end = BGI_MIN(list.h, visualScroll + gBodyHeight);
	if(end > start)
	{
		const Rect_t portion = {0, start, WIDTH - 1, end - 1};
		Bmp_Crop(&list, &portion);
		Bmp_Blit(&gSheet, 0, gListTop + start - visualScroll, &list, 1, 0);
	}
	PaintSliderFeedback(&gSheet, state, 0);
	FadeConfigListEdges(&gSheet, &gChrome, clipTop, gListTop + gBodyHeight,
		visualScroll > gListTop - clipTop, visualScroll < gContent.h - gBodyHeight);
	PaintScrollBar(&gSheet, PORTRAIT_SCROLLBAR_X, gListTop, gBodyHeight, gContent.h, gScroll);
	for(int i = 0; i < 3; ++i)
	{
		MobileViewport_t cell = FooterCell(i);
		cell.x += 3;
		cell.width -= 6;
		int32_t art = state->art[FOOTER][i];
		ButtonPanel_t* p = gPanel;
		int pressed = SettingsFooterPressed(i);
		if(p && (pressed || gFooterHover == i + 1 || (MobilePad_IsActive() && gPadSettings.footer == i + 1)))
		{
			const PanelButton_t* original = p->buttons[gOffsets[FOOTER] + i].button;
			int32_t active = pressed ? original->bmpSelected : original->bmpFocus;
			if(active >= 0)
				art = active;
		}
		if(!StampSettingsFooter(&gSheet, art, cell, i))
			Text(&gSheet, cell.x, cell.y, cell.width, cell.height, kFooter[i], WHITE_INK, 1);
	}
	if(!gSettingsPrompt)
		PaintPadFocus(&gSheet);
	PaintPortraitLogo();
	if(gSettingsPrompt)
		PaintConfigPrompt(&gSheet, (MobileViewport_t){0, gSafeTop, gSheet.w, gSafeBottom - gSafeTop});
}

static void BeginOptionsReturn(void);

static int ConfigEdition(const Thread_t* thread, const Window_t* window, int offset, int voices)
{
	const ModuleNode_t* module = Thread_OpcodeModule(thread);
	if(!window || (!gMobileReading && !gMobileJapanese) || !module ||
		strcmp(module->name, "cnfgwnd._bp") != 0 || thread->opIP - module->base != (uint32_t)offset ||
		window->frame.w != 1280 || window->frame.h != 960 ||
		window->frame.bpp != 4 || !window->frame.pixels || !window->frameVisible)
		return 0;
	uint32_t fingerprint = Thread_ModuleFingerprint(thread, module);
	if(voices == 11 && module->size == 8992 && fingerprint == 0x9dbbd382u)
		return 1;
	if(voices == 9 && module->size == 8960 && fingerprint == 0xf2c74189u)
		return 2;
	return 0;
}

static MobileViewport_t UnderlayViewport(MobileViewport_t view, const Bmp_t* frame)
{
	int x = (int)(((int64_t)view.x * frame->w + gOutput.width / 2) / gOutput.width);
	int y = (int)(((int64_t)view.y * frame->h + gOutput.height / 2) / gOutput.height);
	int right = (int)(((int64_t)(view.x + view.width) * frame->w + gOutput.width / 2) / gOutput.width);
	int bottom = (int)(((int64_t)(view.y + view.height) * frame->h + gOutput.height / 2) / gOutput.height);
	return (MobileViewport_t){x, y, right - x, bottom - y};
}

void PortraitPanel_ComposeUnderlay(Bmp_t* frame, const Bmp_t* panel, DispObj_t* owner,
	uint32_t chapter, MobileViewport_t source)
{
	const Bmp_t* back = Reading_PresentationFrame(&gGfx->back);
	MobileViewport_t screen = {0, 0, frame->w, frame->h};
	ReadingLayout_t layout = {0};
	const Bmp_t* art = panel ? Reading_Artwork(owner) : back;
	int gap = gCompositionGap > 0 ? gCompositionGap : gSafe.width / 36;
	/* Compute the camera in physical pixels as in the presenting host.
	 * Fitting again inside the smaller transition texture moves its edges. */
	int reading = panel && art && (HudLayout_Source(source) ? HudLayout_GameLayout(&layout, gSafe, source, gap) :
		chapter ? PortraitPanel_Layout(&layout, chapter, PortraitPanel_IsCoverTitle(chapter) ||
			PortraitPanel_IsSettings(chapter) || PortraitPanel_IsLandscapeFullBleed(chapter) ? gOutput : gSafe,
			art->w, art->h, panel->w, panel->h, gap) :
		Reading_AuthoredLayout(&layout, gSafe, art->w, art->h, panel->w, panel->h, gap));
	Bmp_Clear(frame, NULL);
	if(!reading)
	{
		MobileViewport_t picture = Reading_StoryPicture(gSafe, back->w, back->h, gap);
		if(!picture.width)
			picture = MobileViewport_Fit(back->w, back->h, gSafe);
		picture = UnderlayViewport(picture, frame);
		back = Reading_SceneArtwork(back);
		const Bmp_t* backdrop = Reading_SceneBackdrop(back, screen, picture);
		if(backdrop)
			StampEdgeSafe(frame, backdrop, screen, 0);
		StampArt(frame, Reading_FeatherLandscapeEdges(back, backdrop, screen, picture), picture);
	}
	else
	{
		if(!chapter && !HudLayout_Source(source))
		{
			MobileViewport_t story = Reading_StoryPicture(gSafe, back->w, back->h, gap);
			if(story.width)
				layout.picture = story;
		}
		layout.picture = UnderlayViewport(layout.picture, frame);
		layout.panel = UnderlayViewport(layout.panel, frame);
		int scene = !chapter || PortraitPanel_IsRouteChoice(chapter) || PortraitPanel_IsStandaloneConfirmation(chapter);
		if(scene)
			art = Reading_SceneArtwork(art);
		const Bmp_t* backdrop = scene ? Reading_SceneBackdrop(art, screen, layout.picture) : NULL;
		if(backdrop)
			StampEdgeSafe(frame, backdrop, screen, 0);
		if(scene)
			art = Reading_FeatherLandscapeEdges(art, backdrop, screen, layout.picture);
		StampEdgeSafe(frame, art, layout.picture, 0);
		if(chapter || source.width)
			StampEdgeSafe(frame, panel, layout.panel, 0);
		if(source.height == back->h && !HudLayout_Source(source) && layout.panel.y > 0)
		{
			Bmp_t edge = *panel;
			edge.h = 1;
			StampEdgeSafe(frame, &edge, (MobileViewport_t){layout.panel.x, 0, layout.panel.width, layout.panel.y}, 0);
		}
		int lower = layout.panel.y + layout.panel.height;
		if(source.width && !HudLayout_Source(source) && lower < frame->h)
		{
			Bmp_t edge = *panel;
			const Rect_t lastRow = {0, panel->h - 1, panel->w - 1, panel->h - 1};
			Bmp_Crop(&edge, &lastRow);
			StampEdgeSafe(frame, &edge,
				(MobileViewport_t){layout.panel.x, lower, layout.panel.width, frame->h - lower}, 0);
		}
	}
}

void SettingsPanel_CaptureUnderlay(const Thread_t* thread, Window_t* window)
{
	if(gConfigWindow || !gGfx || !gGfx->back.pixels ||
		(!ConfigEdition(thread, window, 0x21f, 9) && !ConfigEdition(thread, window, 0x21f, 11)))
		return;
	Reading_CaptureHudSample();
	if(Reading_TitleOwns(PORTRAIT_SETTINGS_SERIAL) || gOutput.width <= 0 || gOutput.height <= 0)
		return;
	MobileViewport_t safe;
	int wide = MobileViewport_LandscapeCanvas(gOutput, gSafe, &safe);
	int height = wide ? 960 : BGI_MIN(2340, (int)((int64_t)WIDTH * gOutput.height / gOutput.width));
	Bmp_Free(&gFadeUnderlay);
	if(!Bmp_Alloc(&gFadeUnderlay, wide ? wide : WIDTH, height, PM_RGB32))
		return;
	/* This opcode runs before the original settings window can enter the
	 * compositor. Capture the portrait presentation rather than its VM frame. */
	uint32_t serial, chapter;
	DispObj_t* owner;
	MobileViewport_t source;
	const Bmp_t* panel = Reading_Panel(&serial, &owner, &chapter, &source);
	gOptionsUnderlayIsDialogue = panel && !chapter && source.width;
	PortraitPanel_ComposeUnderlay(&gFadeUnderlay, panel, owner, chapter, source);
	gOptionsOpening = 1;
	gOptionsFadeTick = gOptionsFadeElapsed = gOptionsFadeNext = 0;
	gConfigFade = CONFIG_WAIT_FADE;
	gPixels = PORTRAIT_SETTINGS_SERIAL | ((gPixels + 1) & 0x0fffffffu);
}

int SettingsPanel_TrackFade(const Thread_t* thread, uint32_t handle, int duration)
{
	if(!gConfigWindow ||
		(!gFadeUnderlay.pixels && !Reading_TitleOwns(PORTRAIT_SETTINGS_SERIAL)))
		return duration;
	int voices = gCounts[VOICES];
	DispObj_t* object = Gfx_FindObject(gGfx, handle);
	if(ConfigEdition(thread, gConfigWindow, 0x257, voices) && object && object->vt == &Sprite_Vtbl &&
		((Sprite_t*)object)->bmp1 == 3778)
	{
		gConfigFade = CONFIG_NO_FADE;
		duration = 0;
	}
	else if(ConfigEdition(thread, gConfigWindow, 0x57a, voices) && object == &gConfigWindow->obj)
	{
		BeginOptionsReturn();
		gConfigFade = CONFIG_FADE_OUT;
		gOptionsOpening = 0;
		/* The retained portrait sheet handles the exit after the original
		 * window has closed. Let the VM finish its hidden tween immediately. */
		if(gOptionsReturn.sheet.pixels || Reading_TitleOwns(PORTRAIT_SETTINGS_SERIAL))
			duration = 0;
	}
	else
		return duration;
	gFadeHandle = handle;
	gFadeReported = 0;
	return duration;
}

int SettingsPanel_CloseDelay(const Thread_t* thread, int duration)
{
	if(duration != 120 || !gConfigClosing ||
		(!SettingsPanel_ReturnActive() && !Reading_TitleOwns(PORTRAIT_SETTINGS_SERIAL)))
		return duration;
	const ModuleNode_t* module = Thread_OpcodeModule(thread);
	return module && !strcmp(module->name, "cnfgwnd._bp") ? 32 : duration;
}

static int OptionsFadeProgress(uint32_t now, uint32_t* tick, uint32_t* elapsed)
{
	if(!Reading_MenuAnimationsEnabled())
		return 256;
	if(*tick)
		*elapsed = BGI_MIN((uint32_t)OPTIONS_FADE_MS,
			*elapsed + BGI_MIN(now - *tick, (uint32_t)OPTIONS_FADE_MS));
	*tick = now;
	return (int)(256 * *elapsed / OPTIONS_FADE_MS);
}

static void ResetSubpageFade(void)
{
	Bmp_Free(&gSubpageFade.source);
	Bmp_Free(&gSubpageFade.blended);
	memset(&gSubpageFade, 0, sizeof gSubpageFade);
}

static void BeginSubpageFade(void)
{
	if(!Reading_MenuAnimationsEnabled() || !gPanel || gSubpageFade.source.pixels)
		return;
	const Bmp_t* visible = SettingsPanel_InPortrait() ? &gSheet :
		SubpageActive() ? &gTransferLandscapeScreen : &gLandscapeSheet;
	if(!visible->pixels || !Bmp_Alloc(&gSubpageFade.source, visible->w, visible->h, PM_RGB32) ||
		!Bmp_Alloc(&gSubpageFade.blended, visible->w, visible->h, PM_RGB32))
	{
		ResetSubpageFade();
		return;
	}
	Blit_Copy(&gSubpageFade.source, visible);
	/* As with Options, timing starts when the destination has drawn. */
	gSubpageFade.next = GetTicks();
}

static const Bmp_t* BlendSubpage(const Bmp_t* page)
{
	if(!gSubpageFade.source.pixels)
		return page;
	int fade = OptionsFadeProgress(GetTicks(), &gSubpageFade.tick, &gSubpageFade.elapsed);
	if(fade >= 256 || page->w != gSubpageFade.source.w || page->h != gSubpageFade.source.h)
	{
		ResetSubpageFade();
		return page;
	}
	Blit_Copy(&gSubpageFade.blended, &gSubpageFade.source);
	Blit_Blend(&gSubpageFade.blended, page, 256 - fade);
	return &gSubpageFade.blended;
}

void SettingsPanel_ResetReturn(void)
{
	Bmp_Free(&gOptionsReturn.sheet);
	Bmp_Free(&gOptionsReturn.dialogue);
	Bmp_Free(&gOptionsReturn.frame);
	memset(&gOptionsReturn, 0, sizeof gOptionsReturn);
}

int SettingsPanel_ReturnActive(void)
{
	return gOptionsReturn.sheet.pixels != NULL;
}

static void BeginOptionsReturn(void)
{
	const Bmp_t* visible = SettingsPanel_InPortrait() ? &gSheet : &gLandscapeSheet;
	if(SaveTransferLoad_ClosesConfig() || SettingsPanel_ReturnActive() || !gFadeUnderlay.pixels || !visible->pixels ||
		Reading_TitleOwns(PORTRAIT_SETTINGS_SERIAL) ||
		visible->w != gFadeUnderlay.w || visible->h != gFadeUnderlay.h)
		return;
	if(!gLastOpacity)
		visible = &gFadeUnderlay;
	else if(gLastOpacity < 256 && gFadeSheet.pixels)
		visible = &gFadeSheet;
	int width = visible->w, height = visible->h;
	if(!Bmp_Alloc(&gOptionsReturn.sheet, width, height, PM_RGB32) ||
		!Bmp_Alloc(&gOptionsReturn.dialogue, width, height, PM_RGB32) ||
		!Bmp_Alloc(&gOptionsReturn.frame, width, height, PM_RGB32))
	{
		SettingsPanel_ResetReturn();
		return;
	}
	Blit_Copy(&gOptionsReturn.sheet, visible);
	Blit_Copy(&gOptionsReturn.dialogue, &gFadeUnderlay);
	gOptionsReturn.requestedAt = gOptionsReturn.next = GetTicks();
	gOptionsReturn.opacity = 256;
	gOptionsReturn.serial = gPixels = PORTRAIT_SETTINGS_SERIAL | ((gPixels + 1) & 0x0fffffffu);
	Present_RequestFull();
}

const Bmp_t* SettingsPanel_ReturnBitmap(const Bmp_t* panel, DispObj_t* owner, uint32_t chapter,
	MobileViewport_t source, uint32_t* serial)
{
	if(!SettingsPanel_ReturnActive())
		return NULL;
	uint32_t now = GetTicks();
	int refreshed = 0;
	if(!gOptionsReturn.live && !gConfigWindow && panel && !chapter && Reading_OptionsDialogueReady(owner))
	{
		PortraitPanel_ComposeUnderlay(&gOptionsReturn.dialogue, panel, owner, chapter, source);
		gOptionsReturn.live = refreshed = 1;
	}
	int progress = OptionsFadeProgress(now, &gOptionsReturn.tick, &gOptionsReturn.elapsed);
	if(!Reading_MenuAnimationsEnabled() && !gOptionsReturn.live &&
		now - gOptionsReturn.requestedAt < OPTIONS_RETURN_WAIT_MS)
		progress = 0;
	int opacity = 256 - progress;
	if(progress == 256 && (gOptionsReturn.live || now - gOptionsReturn.requestedAt >= OPTIONS_RETURN_WAIT_MS))
	{
		SettingsPanel_ResetReturn();
		return NULL;
	}
	if(opacity != gOptionsReturn.opacity || refreshed)
	{
		if(getenv("BGI_PREVIEW_PRESENTATION") && gOptionsReturn.opacity == 256 && opacity < 256)
			fprintf(stderr, "mobile: portrait options return opacity=%d\n", opacity);
		gOptionsReturn.opacity = opacity;
		Blit_Copy(&gOptionsReturn.frame, &gOptionsReturn.dialogue);
		Blit_Blend(&gOptionsReturn.frame, &gOptionsReturn.sheet, 256 - opacity);
		gOptionsReturn.serial = gPixels = PORTRAIT_SETTINGS_SERIAL | ((gPixels + 1) & 0x0fffffffu);
	}
	*serial = gOptionsReturn.serial;
	return opacity == 256 ? &gOptionsReturn.sheet : &gOptionsReturn.frame;
}

static int ConfigOpacity(void)
{
	if(gOptionsOpening)
	{
		/* Start at the first composed frame. Keep intermediate opacity
		 * levels even if the game or renderer stalls between presents. */
		uint32_t now = GetTicks();
		if(!gOptionsFadeTick)
			gOptionsFadeNext = now + 16;
		return OptionsFadeProgress(now, &gOptionsFadeTick, &gOptionsFadeElapsed);
	}
	if(gConfigFade == CONFIG_WAIT_FADE)
		return 0;
	if(gConfigFade == CONFIG_NO_FADE)
		return 256;
	DispObj_t* fade = Gfx_FindObject(gGfx, gFadeHandle);
	int level = fade ? fade->vt->getLevel(fade) : 256;
	level = BGI_MAX(0, BGI_MIN(256, level));
	return gConfigFade == CONFIG_FADE_IN ? level : 256 - level;
}

static int BindConfig(Window_t* window, int edition, const int counts[FOOTER + 1])
{
	int offset = 0;
	for(int group = 0; group <= FOOTER; ++group)
		if(counts[group] < 1 || counts[group] > MAX_VOICES)
			return 0;
	if(counts[FOOTER] != 3)
		return 0;
	if(gConfigWindow && (gConfigWindow != window || memcmp(gCounts, counts, sizeof gCounts)))
		SettingsPanel_Release(gConfigWindow);
	if(!gConfigWindow)
	{
		int key = edition * 4 + !!gMobileJapanese * 2 + ConfigHasPinkSky(&window->frame);
		if(key != gConfigArtKey)
		{
			SettingsPanel_ResetArt();
			gConfigArtKey = key;
		}
		gConfigWindow = window;
		gSteam = edition == 2;
		gDraft = Reading_GetPrefs();
		gDrawnScroll = -1;
	}
	for(int group = 0; group <= FOOTER; ++group)
	{
		gCounts[group] = counts[group];
		gOffsets[group] = offset;
		offset += counts[group];
	}
	return 1;
}

void SettingsPanel_Prepare(const Thread_t* thread, Window_t* window, const SpriteDesc_t* desc)
{
	if(gPanel || !desc->modal || desc->groupCount != FOOTER + 1)
		return;
	int edition = ConfigEdition(thread, window, 0x229, desc->groups[VOICES].count);
	int counts[FOOTER + 1];
	for(int group = 0; group <= FOOTER; ++group)
		counts[group] = desc->groups[group].count;
	if(!edition || !BindConfig(window, edition, counts))
		return;
	gResting.mobile = gDraft;
	gResting.square[0] = gResting.square[1] = -1;
	for(int group = 1; group <= FOOTER; ++group)
	{
		gResting.selected[group] = desc->groups[group].selected;
		for(int i = 0; i < counts[group]; ++i)
		{
			int slot = gOffsets[group] + i;
			const DispObj_t* sub = slot < window->subCount ? window->sub[slot] : NULL;
			gResting.art[group][i] = sub && sub->vt == &Sprite_Vtbl ? ((const Sprite_t*)sub)->bmp1 : -1;
		}
	}
	gIdentity = PORTRAIT_SETTINGS_SERIAL | ((gIdentity + 1) & 0x0fffffffu);
}

void SettingsPanel_Start(const Thread_t* thread, ButtonPanel_t* panel)
{
	Window_t* window = panel->win;
	int edition = panel->modal && panel->groupCount == FOOTER + 1 ?
		ConfigEdition(thread, window, 0x2b8, (int)panel->groups[VOICES].count) : 0;
	int counts[FOOTER + 1];
	if(edition)
		for(int group = 0; group <= FOOTER; ++group)
			counts[group] = (int)panel->groups[group].count;
	if(!edition || !BindConfig(window, edition, counts))
	{
		SettingsPanel_Release(window);
		return;
	}
	gPanel = panel;
	gResting.square[0] = SquareArt(panel, 0);
	gResting.square[1] = SquareArt(panel, 1);
	gConfigFade = CONFIG_NO_FADE;
	int resetting = gResetProc == panel->p.id;
	if(!resetting)
	{
		gDraft = Reading_GetPrefs();
		ReadState(&gOpened);
	}
	gResetProc = 0;
	gScrollBar.opacity = gScrollBar.from = resetting ? 0 : SCROLLBAR_REST;
	gScrollBar.changedAt = gScrollBar.nextFrame = GetTicks();
	gScrollBar.active = 0;
	gReadyLogged = 0;
	gIdentity = PORTRAIT_SETTINGS_SERIAL | ((gIdentity + 1) & 0x0fffffffu);
	if(SaveTransferLoad_TakeReturn())
		OpenTransferPage(1);
}

void SettingsPanel_Hide(const ButtonPanel_t* panel)
{
	if(gPanel != panel)
		return;
	if(gPaintedContent)
		gResting = gPainted;
	memset(&gConfigPointer, 0, sizeof gConfigPointer);
	gSliderTrail.count = 0;
	gWheelMuteUntil = 0;
	gPendingSliderGroup = 0;
	gPointerRepaint = 1;
	gPanel = NULL;
}

void SettingsPanel_Release(const Window_t* window)
{
	if(!window || gConfigWindow != window)
		return;
	if(gSaveNativeConfig)
	{
		if(!GlobalDB_Save())
			fprintf(stderr, "mobile: could not save game settings\n");
		else if(getenv("BGI_PREVIEW_PRESENTATION"))
			fprintf(stderr, "preview: saved native configuration\n");
	}
	gSaveNativeConfig = gConfigClosing = 0;
	gSettingsPrompt = gSettingsPromptPressed = gSettingsPromptConfirmed = gSettingsPromptDecision = 0;
	gConfigWindow = NULL;
	gPanel = NULL;
	memset(&gPadSettings, 0, sizeof gPadSettings);
	gFooterActivation = 0;
	gFooterHover = 0;
	memset(&gConfigPointer, 0, sizeof gConfigPointer);
	gSliderTrail.count = 0;
	memset(&gResting, 0, sizeof gResting);
	Bmp_Free(&gLandscapeSheet);
	Bmp_Free(&gLandscapeOriginal);
	Bmp_Free(&gLandscapeRows);
	gLandscapeOriginalReady = gLandscapeRowsReady = 0;
	Bmp_Free(&gTransferLandscapeScreen);
	for(int i = 0; i < BGI_COUNTOF(gTransferButton); ++i)
		Bmp_Free(&gTransferButton[i]);
	Bmp_Free(&gSubpageBackArt);
	gSubpageBackLoaded = gSubpageClicked = 0;
	ResetSubpageFade();
	SaveTransferPage_Close();
	if(gController.page)
		CloseControllerPage();
	gTransferHitCount = gTransferPressed = gTransferHover = gTransferHighlight = 0;
	gMutedBuilt = 0;
	gWheelMuteUntil = 0;
	gPendingSliderGroup = 0;
	MobileScroll_Stop(&gConfigMomentum);
	Bmp_Free(&gFadeUnderlay);
	Bmp_Free(&gFadeSheet);
	gConfigFade = CONFIG_NO_FADE;
	gOptionsOpening = 0;
	gLastOpacity = 256;
}

void SettingsPanel_ResetArt(void)
{
	gScroll = gLandscapeScroll = 0;
	gConfigArtKey = -1;
	gPortraitArt = gPaintedContent = gMutedBuilt = 0;
	Bmp_Free(&gSheet);
	Bmp_Free(&gChrome);
	Bmp_Free(&gContent);
	Bmp_Free(&gMutedContent);
	Bmp_Free(&gRooftop);
	Bmp_Free(&gConfigWatermark);
	Bmp_Free(&gConfigLogo);
	Bmp_Free(&gScaledConfigLogo);
	gConfigLogoArea = (MobileViewport_t){0};
	Bmp_Free(&gTransferLandscapeChrome);
	Bmp_Free(&gLandscapeBackdropArt);
	Bmp_Free(&gWideConfigChrome);
	gWideConfigSafe = (MobileViewport_t){0};
	for(int i = 1; i <= VOICES; ++i)
		Bmp_Free(&gCaptions[i]);
	for(int guide = 0; guide < GUIDE_COUNT; ++guide)
		for(int side = 0; side < 2; ++side)
			Bmp_Free(&gGuides[guide][side]);
	Bmp_Free(&gGlyph);
	Bmp_Free(&gHeadingGlyph);
	if(gFont)
		FontRaster_Delete(gFont);
	gFont = NULL;
	if(gHeadingFont)
		FontRaster_Delete(gHeadingFont);
	gHeadingFont = NULL;
	if(gChoiceFont)
		FontRaster_Delete(gChoiceFont);
	gChoiceFont = NULL;
	Bmp_Free(&gChoiceGlyph);
}

static int InitializeConfigTypeface(FontRaster_t** font, Bmp_t* glyph, int type)
{
	if(*font && (*font)->size != type)
	{
		FontRaster_Delete(*font);
		*font = NULL;
		Bmp_Free(glyph);
	}
	if(!*font)
	{
		*font = FontRaster_New();
		if(FontRaster_Init(*font, gMobileJapanese ? "serif" : "Times New Roman", type, 0, 1, 0, 128) ||
			!Bmp_Alloc(glyph, (*font)->cellW, type, PM_ARGB32))
		{
			FontRaster_Delete(*font);
			*font = NULL;
			return 0;
		}
	}
	return 1;
}

static int InitializeConfigFont(void)
{
	return InitializeConfigTypeface(&gFont, &gGlyph, TYPE);
}

void SettingsPanel_HudLabel(Bmp_t* dst, MobileViewport_t box, MobileLabel_t label, uint32_t color)
{
	if(InitializeConfigFont())
		Text(dst, box.x, box.y, box.width, box.height, label, color, TEXT_CENTER);
}

int SettingsPanel_HudLabelWidth(MobileLabel_t label, int height)
{
	if(height <= 0 || !InitializeConfigFont())
		return 0;
	char sjis[96];
	int width = TextWidth(MobileLabel_Text(label, sjis, sizeof sjis), gFont) + 9;
	return MobileViewport_Fit(width, gFont->size + 6, (MobileViewport_t){0, 0, width, height}).width;
}

static void SetSwipe(int group, unsigned char value)
{
	unsigned char* target = group == NEXT_SWIPE ? &gDraft.nextSwipe : &gDraft.backlogSwipe;
	unsigned char* other = group == NEXT_SWIPE ? &gDraft.backlogSwipe : &gDraft.nextSwipe;
	*target = value;
	if(value && value == *other)
		*other = 0;
}

enum {
	LAND_PLAYBACK_FIRST = LAND_LIST_TOP + LAND_LOGO_CLEARANCE + LAND_HEADING,
	LAND_AUDIO_HEADING_Y = LAND_PLAYBACK_FIRST + BGI_COUNTOF(kPlaybackRows) * LAND_ROW,
	LAND_AUDIO_FIRST = LAND_AUDIO_HEADING_Y + LAND_HEADING,
	LAND_AUDIO_ALLOW_Y = LAND_AUDIO_FIRST + (BGI_COUNTOF(kAudioRows) - 1) * LAND_ROW,
	LAND_VOICE_LABEL_Y = LAND_AUDIO_ALLOW_Y + LAND_ROW + 8,
	LAND_VOICE_HINT_Y = LAND_VOICE_LABEL_Y + LAND_ROW - 4,
	LAND_VOICE_GRID_Y = LAND_VOICE_HINT_Y + 42,
	LAND_VOICE_GRID_HEIGHT = 154,
	LAND_NATIVE_HEIGHT = LAND_VOICE_GRID_Y - LAND_LIST_TOP + LAND_VOICE_GRID_HEIGHT + 10
};

static uint32_t LandscapeListIdentity(void)
{
	return LANDSCAPE_ORIENTATION_SERIAL | LANDSCAPE_SETTINGS_LIST | gOrientationSerial |
		(gWideConfigChrome.pixels ? LANDSCAPE_SETTINGS_FULL_BLEED : 0);
}

static int LandscapeLabelsX(void)
{
	return gSteam ? 104 : 119;
}

enum { LAND_VALUES_SHIFT = 26 };

static int LandscapeControlsX(void)
{
	return (gSteam ? 511 : 487) - LAND_VALUES_SHIFT;
}

static int LandscapeTrackInset(void)
{
	return gSteam ? 10 : 16;
}

static int LandscapeNativeControlOffset(int group)
{
	return group > 0 && group < VOICES && !Choices(group, &(int){0}) ?
		-LAND_VALUES_SHIFT - LandscapeTrackInset() : 0;
}

static int LandscapeColumnSplit(void)
{
	return LandscapeControlsX() - 16;
}

static int LandscapeVoiceTop(void)
{
	return LAND_VOICE_GRID_Y - gLandscapeScroll;
}

static MobileViewport_t LandscapeFooterCell(Rect_t button, Rect_t window)
{
	int left = gWideConfigChrome.pixels ? gWideConfigSafe.x + LAND_PLATE_MARGIN : 46;
	int right = gWideConfigChrome.pixels ?
		gWideConfigSafe.x + gWideConfigSafe.width - LAND_PLATE_MARGIN : 1280 - 46;
	int nativeLeft = button.l, nativeRight = button.r;
	for(int i = 0; i < 3; ++i)
	{
		int item = gOffsets[FOOTER] + i;
		DispObj_t* sprite = gPanel ? gPanel->buttons[item].virt :
			item < gConfigWindow->subCount ? gConfigWindow->sub[item] : NULL;
		if(sprite)
		{
			Rect_t cell;
			DispObj_ScreenRect(sprite, &cell);
			nativeLeft = BGI_MIN(nativeLeft, cell.l);
			nativeRight = BGI_MAX(nativeRight, cell.r);
		}
	}
	int nativeSpan = nativeRight - nativeLeft + 1;
	int scale = BGI_MIN(176, (right - left) * 100 / nativeSpan);
	int bottom = gWideConfigChrome.pixels ? gWideConfigSafe.y + gWideConfigSafe.height : 960;
	int width = (button.r - button.l + 1) * scale / 100;
	int height = (button.b - button.t + 1) * scale / 100;
	int y = (button.t + button.b + 1 - height) / 2 - window.t;
	y = BGI_MAX(LandscapeFooterTop(), BGI_MIN(y, bottom - height - 10));
	int span = nativeSpan * scale / 100;
	int anchor = gDraft.leftHandControls ? left : right - span;
	return (MobileViewport_t){anchor + (nativeRight - button.r) * scale / 100, y, width, height};
}

static int LandscapeScrollTrackX(void)
{
	return gWideConfigChrome.pixels ? gWideConfigSafe.x + gWideConfigSafe.width - LAND_PLATE_MARGIN - 11 :
		LAND_LIST_RIGHT;
}

static int LandscapeNativeX(int x, int y)
{
	if(y >= LandscapeListBottom())
		return x;
	if(!gWideConfigChrome.pixels)
		return x;
	x -= gWideConfigLeft;
	if(y >= LandscapeVoiceTop() && y < LandscapeVoiceTop() + LAND_VOICE_GRID_HEIGHT)
		return x - (gWideConfigVoiceOffset - gWideConfigLeft);
	int split = LandscapeColumnSplit();
	if(x >= split + gWideConfigGap)
		return x - gWideConfigGap;
	return x < split ? x : -1;
}

static MobileViewport_t LandscapeStepTrack(int y)
{
	return (MobileViewport_t){LandscapeControlsX() + (gSteam ? 84 : 86) - LandscapeTrackInset(), y, gSteam ? 341 : 318, LAND_ROW};
}

static int LandscapeRowTop(int group)
{
	if(group < 9)
		return LAND_PLAYBACK_FIRST + (group - 1) * LAND_ROW;
	if(group < VOICES)
		return LAND_AUDIO_FIRST + (group - 9) * LAND_ROW;
	return LAND_VOICE_LABEL_Y;
}

static int LandscapeRowShift(int group)
{
	if(group == VOICES)
		return LAND_VOICE_GRID_Y - (gSteam ? 708 : 693);
	if(group < VOICES)
	{
		int originalY = 216 + (group - 1) * (gSteam ? 37 : 35);
		return LandscapeRowTop(group) + LAND_ROW / 2 - originalY;
	}
	return 0;
}

static int LandscapeAudioMixY(void)
{
	return LAND_AUDIO_ALLOW_Y - LAND_LIST_TOP;
}

static void PaintLandscapeCaption(Bmp_t* dst, int group, int y, int height)
{
	int left = LandscapeLabelsX();
	Label_t label = kLabels[group];
	if(gSteam && group == 6)
		label.en = "Retain Auto Mode after choices";
	if(gSteam && group == 8)
		label.en = "Voices continue after advancing";
	Fill(dst, left + 2, y + height / 2 - 2, 6, 6, 0xff16171cu);
	Fill(dst, left + 3, y + height / 2 - 1, 4, 4, 0xfffcfcfau);
	Text(dst, left + 10, y, LandscapeColumnSplit() - left - 14, height, label, WHITE_INK, TEXT_LEFT);
}

static void PaintLandscapeButtons(Bmp_t* dst, const SettingState_t* state, int first, int last, int yOffset)
{
	ButtonPanel_t* p = gPanel;
	Rect_t window;
	DispObj_ScreenRect(&gConfigWindow->obj, &window);
	for(int group = first; group <= last; ++group)
	{
		if(Choices(group, &(int){0}))
			continue;
		for(int i = 0; i < gCounts[group]; ++i)
		{
			int item = gOffsets[group] + i;
			DispObj_t* sprite = item < gConfigWindow->subCount ? gConfigWindow->sub[item] : NULL;
			int32_t art = state->art[group][i];
			if(p)
			{
				const PanelInfo_t* button = &p->buttons[item];
				if(!button->hasBitmap)
					continue;
				sprite = button->virt;
				if(group == FOOTER && SettingsFooterPressed(i) && button->button->bmpSelected >= 0)
					art = button->button->bmpSelected;
				else if(p->focus == item || (group == FOOTER && (gFooterHover == i + 1 || (MobilePad_IsActive() && gPadSettings.footer == i + 1))))
					PANEL_VT(p)->getBitmap(p, &art, group, i, 1, 1);
			}
			if(!sprite)
				continue;
			Rect_t box;
			DispObj_ScreenRect(sprite, &box);
			if(group == FOOTER)
				StampSettingsFooter(dst, art, LandscapeFooterCell(box, window), i);
			else
			{
				int x = box.l - window.l + LandscapeNativeControlOffset(group);
				MobileViewport_t cell = {x, box.t - window.t - yOffset + LandscapeRowShift(group),
					box.r - box.l + 1, box.b - box.t + 1};
				StampButtonWidth(dst, art, cell, 0);
			}
		}
	}
}

static void PaintLandscapeMobileRow(Bmp_t* dst, const SettingState_t* state, int group, int y)
{
	int left = LandscapeLabelsX(), controls = LandscapeControlsX();
	if(group >= CUSTOMIZE_LAYOUT)
	{
		PaintConfigLink(dst, group, left + 10, controls, y, LAND_ROW);
		return;
	}
	int count;
	const Label_t* options = Choices(group, &count);
	int height = gLandscapeList.height[group] ? gLandscapeList.height[group] : LAND_ROW;
	PaintLandscapeCaption(dst, group, y, height);
	if(options)
		PaintChoices(dst, state, group, options, count, (MobileViewport_t){controls, y, LAND_LIST_RIGHT - controls, height});
	else
	{
		MobileViewport_t track = LandscapeStepTrack(y);
		MobileGuides(dst, group, track, track.x - controls);
		PaintStepTiles(dst, state, group, track, count, 25);
	}
}

static void PaintLandscapeVoiceHint(void)
{
	int left = LandscapeLabelsX() + 10;
	int right = LandscapeColumnSplit() - 4;
	if(gSteam)
	{
		left = LAND_LIST_LEFT;
		right = LAND_LIST_RIGHT;
		if(gPanel)
		{
			Rect_t window;
			DispObj_ScreenRect(&gConfigWindow->obj, &window);
			int first = right, last = left;
			for(int i = 0; i < gCounts[VOICES]; ++i)
			{
				const PanelInfo_t* card = &gPanel->buttons[gOffsets[VOICES] + i];
				if(!card->virt || !card->hasBitmap)
					continue;
				Rect_t rect;
				DispObj_ScreenRect(card->virt, &rect);
				first = BGI_MIN(first, rect.l - window.l);
				last = BGI_MAX(last, rect.r - window.l + 1);
			}
			if(first < last)
			{
				left = first;
				right = last;
			}
		}
	}
	PaintVoiceHint(&gLandscapeOriginal, left, LAND_VOICE_HINT_Y - LAND_LIST_TOP, right - left);
}

static int PrepareLandscapeOriginal(const SettingState_t* state)
{
	if(!gLandscapeOriginal.pixels && !Bmp_Alloc(&gLandscapeOriginal, 1280, LAND_NATIVE_HEIGHT, PM_ARGB32))
		return 0;
	int focus = gPanel ? gPanel->focus : -2;
	if(gLandscapeOriginalReady && gLandscapeFocus == focus &&
		gLandscapeOriginalState.mobile.allowOtherAudio == state->mobile.allowOtherAudio &&
		!memcmp(gLandscapeOriginalState.selected, state->selected, sizeof state->selected) &&
		!memcmp(gLandscapeOriginalState.art, state->art, sizeof state->art))
		return 1;
	Bmp_Clear(&gLandscapeOriginal, NULL);
	int headingX = LandscapeLabelsX() + 10;
	PaintConfigHeading(&gLandscapeOriginal, headingX, LAND_LIST_RIGHT - 12, LAND_LOGO_CLEARANCE,
		LAND_HEADING, kSections[PLAYBACK_SECTION].label);
	PaintConfigHeading(&gLandscapeOriginal, headingX, LAND_LIST_RIGHT - 12, LAND_AUDIO_HEADING_Y - LAND_LIST_TOP,
		LAND_HEADING, kSections[AUDIO_SECTION].label);
	for(int group = 1; group <= VOICES; ++group)
	{
		int y = LandscapeRowTop(group) - LAND_LIST_TOP;
		PaintLandscapeCaption(&gLandscapeOriginal, group, y, LAND_ROW);
		if(group == VOICES)
			continue;
		int count;
		const Label_t* choices = Choices(group, &count);
		if(choices)
		{
			int controls = LandscapeControlsX();
			PaintChoices(&gLandscapeOriginal, state, group, choices, count,
				(MobileViewport_t){controls, y, LAND_LIST_RIGHT - controls, LAND_ROW});
		}
		else
		{
			MobileViewport_t track = LandscapeStepTrack(y);
			if(group == 1 && gSteam)
			{
				track.x = 638 - LAND_VALUES_SHIFT - LandscapeTrackInset();
				track.width = 366;
			}
			else if(group < 4 && group != 1)
				track.width = gSteam ? 177 : 158;
			PaintGuide(&gLandscapeOriginal, group, track, track.x - LandscapeControlsX());
		}
	}
	PaintLandscapeVoiceHint();
	PaintLandscapeMobileRow(&gLandscapeOriginal, state, ALLOW_OTHER_AUDIO, LandscapeAudioMixY());
	PaintLandscapeButtons(&gLandscapeOriginal, state, 1, VOICES, LAND_LIST_TOP);
	gLandscapeOriginalState = *state;
	gLandscapeFocus = focus;
	gLandscapeOriginalReady = 1;
	return 1;
}

static int PrepareLandscapeRows(const SettingState_t* state)
{
	if(!gLandscapeRows.pixels)
	{
		MeasureConfigList(&gLandscapeList, READING_SECTION, LAND_HEADING, LAND_ROW, 0);
		if(!Bmp_Alloc(&gLandscapeRows, 1280, gLandscapeList.end + 12, PM_ARGB32))
			return 0;
	}
	if(gLandscapeRowsReady && SameNonSliderOptions(&gLandscapePainted.mobile, &state->mobile) &&
		!memcmp(gLandscapePainted.square, state->square, sizeof state->square))
	{
		RepaintMobileSliderChanges(&gLandscapeRows, &gLandscapePainted, state, 1);
		gLandscapePainted.mobile = state->mobile;
		return 1;
	}
	Bmp_Clear(&gLandscapeRows, NULL);
	for(int i = READING_SECTION; i < BGI_COUNTOF(kSections); ++i)
	{
		PaintConfigHeading(&gLandscapeRows, LandscapeLabelsX() + 10, LAND_LIST_RIGHT - 12,
			gLandscapeList.heading[i], LAND_HEADING, kSections[i].label);
		for(int j = 0; j < kSections[i].count; ++j)
		{
			int group = kSections[i].rows[j];
			PaintLandscapeMobileRow(&gLandscapeRows, state, group, gLandscapeList.row[group]);
		}
	}
	gLandscapePainted = *state;
	gLandscapeRowsReady = 1;
	return 1;
}

static int LandscapeRibbonWidth(int span, int safeTop)
{
	int ribbonWidth = gSteam ? 371 : 338;
	int ribbonSpace = BGI_MAX(1, LAND_PLATE_TOP - safeTop - 16);
	return BGI_MIN(BGI_MIN(gSteam ? 495 : 452, span * 41 / 100), ribbonSpace * ribbonWidth / 77);
}

static void PaintLandscapeLogo(Bmp_t* dst, int wide, MobileViewport_t safe)
{
	int left = wide ? safe.x + LAND_PLATE_MARGIN : 46;
	int right = wide ? safe.x + safe.width - LAND_PLATE_MARGIN : 1234;
	int top = wide ? safe.y : 0;
	int span = right - left;
	int width = BGI_MIN(gSteam ? 760 : 725, span - LandscapeRibbonWidth(span, top) - 26);
	int x = gDraft.leftHandControls ? right - width : left;
	PaintConfigLogo(dst, (MobileViewport_t){x, top + 12, width, LAND_HEADER_BOTTOM - top - 28}, 0);
}

static void PaintLandscapeConfigChrome(Bmp_t* dst, int left, int right, int safeTop)
{
	int plateBottom = LandscapeFooterTop() - 22;
	PaintConfigPlate(dst, left, right, LAND_PLATE_TOP, plateBottom);
	if(!gSteam)
		StampWatermark(dst, (MobileViewport_t){right - 303, plateBottom - 251, 295, 242});

	int span = right - left;
	int ribbonWidth = gSteam ? 371 : 338;
	int headerWidth = LandscapeRibbonWidth(span, safeTop);
	int headerHeight = headerWidth * 77 / ribbonWidth;
	int logoOnRight = gDraft.leftHandControls;
	StampFeather(dst, (MobileViewport_t){logoOnRight ? left : right - headerWidth,
		safeTop + (LAND_PLATE_TOP - safeTop - headerHeight) / 2, headerWidth, headerHeight});
}

static int PrepareLandscapeChrome(void)
{
	if(gTransferLandscapeChrome.pixels && gLandscapeChromeLeftHand == gDraft.leftHandControls)
		return 1;
	if(!gTransferLandscapeChrome.pixels && !Bmp_Alloc(&gTransferLandscapeChrome, 1280, 960, PM_RGB32))
		return 0;
	if(!gRooftop.pixels)
		LoadRooftop(&gConfigWindow->frame);
	if(gRooftop.pixels)
	{
		Bmp_t picture = gRooftop;
		int top = 0;
		/* The unlettered rooftop contains a few padding rows that
		 * are replaced by the authored header in the desktop frame. */
		while(top < 24)
		{
			const uint8_t* middle = picture.pixels + top * picture.pitch + picture.w / 2 * 4;
			if(middle[0] >= 8 || middle[1] >= 8 || middle[2] >= 8)
				break;
			++top;
		}
		const Rect_t scene = {0, top, picture.w - 1, picture.h - 1};
		Bmp_Crop(&picture, &scene);
		Blit_Scale(&gTransferLandscapeChrome, &picture, 65536, (960 << 16) / picture.h);
	}
	else
		Bmp_Fill(&gTransferLandscapeChrome, NULL, 0x0057607d);
	FadeConfigFooter(&gTransferLandscapeChrome, 875, 57);
	if(!gLandscapeBackdropArt.pixels && Bmp_Alloc(&gLandscapeBackdropArt, 320, 240, PM_RGB32))
		Blit_Scale(&gLandscapeBackdropArt, &gTransferLandscapeChrome, 16384, 16384);
	PaintLandscapeConfigChrome(&gTransferLandscapeChrome, 46, 1234, 0);
	gLandscapeChromeLeftHand = gDraft.leftHandControls;
	gTransferDirty = 1;
	return 1;
}

static int PrepareWideConfig(int width, MobileViewport_t safe)
{
	if(gWideConfigChrome.pixels && gWideChromeLeftHand == gDraft.leftHandControls)
		return 1;
	if(!gRooftop.pixels)
		LoadRooftop(&gConfigWindow->frame);
	if(!gRooftop.pixels ||
		(!gWideConfigChrome.pixels && !Bmp_Alloc(&gWideConfigChrome, width, 960, PM_RGB32)))
		return 0;
	MobileViewport_t crop = MobileViewport_AspectCrop(gRooftop.w, gRooftop.h,
		(MobileViewport_t){0, 0, width, 960});
	Bmp_t art = gRooftop;
	Bmp_Crop(&art, &(Rect_t){crop.x, crop.y, crop.x + crop.width - 1, crop.y + crop.height - 1});
	Blit_Scale(&gWideConfigChrome, &art, (width << 16) / art.w, (960 << 16) / art.h);
	FadeConfigFooter(&gWideConfigChrome, 875, 57);

	int plateLeft = safe.x + LAND_PLATE_MARGIN, plateRight = safe.x + safe.width - LAND_PLATE_MARGIN;
	/* Keep the paired labels and values close on wide displays. The
	 * individual voice grid keeps its own centered placement. */
	int extra = plateRight - plateLeft - (1280 - 2 * 46);
	int nudge = BGI_MAX(0, BGI_MIN(48, extra / 8));
	gWideConfigLeft = plateLeft - 46 + (extra - BGI_MAX(0, extra * 3 / 4)) / 2 - nudge;
	gWideConfigGap = BGI_MAX(0, extra / 5);
	gWideConfigVoiceOffset = gWideConfigLeft + BGI_MAX(0, extra * 3 / 4 + nudge * 5 / 8) / 2;
	gWideConfigSafe = safe;
	PaintLandscapeConfigChrome(&gWideConfigChrome, plateLeft, plateRight, safe.y);
	gWideChromeLeftHand = gDraft.leftHandControls;
	gTransferDirty = 1;
	return 1;
}

const Bmp_t* SettingsPanel_LandscapeBackdropArt(void)
{
	return gLandscapeBackdropArt.pixels ? &gLandscapeBackdropArt : NULL;
}

static const Bmp_t* SubpageLandscape(uint32_t* serial)
{
	MobileViewport_t safe;
	int width = MobileViewport_LandscapeCanvas(gOutput, gSafe, &safe);
	int wide = width >= 1280 && PrepareWideConfig(width, safe);
	if(!wide)
		width = 1280;
	if(!wide && !PrepareLandscapeChrome())
		return NULL;
	if(gTransferLandscapeScreen.w != width)
		Bmp_Free(&gTransferLandscapeScreen);
	if(!gTransferLandscapeScreen.pixels)
	{
		if(!Bmp_Alloc(&gTransferLandscapeScreen, width, 960, PM_RGB32))
			return NULL;
		gTransferDirty = 1;
	}
	if(gTransferDirty)
	{
		Blit_Copy(&gTransferLandscapeScreen, wide ? &gWideConfigChrome : &gTransferLandscapeChrome);
		int top = LAND_LIST_TOP + LAND_LOGO_CLEARANCE;
		MobileViewport_t body = wide ? (MobileViewport_t){safe.x + 34, top, safe.width - 68, LandscapeListBottom() - top} :
			(MobileViewport_t){LAND_LIST_LEFT, top, LAND_LIST_RIGHT - LAND_LIST_LEFT, LandscapeListBottom() - top};
		if(gController.page)
			PaintControllerPage(&gTransferLandscapeScreen, body, 1);
		else
			PaintTransferPage(&gTransferLandscapeScreen, body, 1);
		PaintLandscapeLogo(&gTransferLandscapeScreen, wide, safe);
		gTransferDirty = 0;
		gOrientationPixels = (gOrientationPixels + 1) & 0x001fffffu;
	}
	int fading = gSubpageFade.source.pixels != NULL;
	const Bmp_t* page = BlendSubpage(&gTransferLandscapeScreen);
	if(fading)
		gOrientationPixels = (gOrientationPixels + 1) & 0x001fffffu;
	*serial = LANDSCAPE_ORIENTATION_SERIAL | LANDSCAPE_SETTINGS_LIST | LANDSCAPE_SAVE_TRANSFER | gOrientationPixels |
		(wide ? LANDSCAPE_SETTINGS_FULL_BLEED : 0);
	return page;
}

uint32_t SettingsPanel_OrientationIdentity(uint32_t pixels)
{
	return (pixels & ~0x001fffffu) | gOrientationSerial;
}

static void CopyLandscapeList(Bmp_t* sheet, const Bmp_t* source, int listY)
{
	int y = LAND_LIST_TOP + listY - gLandscapeScroll - MobileScroll_EdgeOffset(&gConfigMomentum);
	int start = BGI_MAX(y, LAND_CLIP_TOP);
	int end = BGI_MIN(y + source->h, LandscapeListBottom());
	if(end <= start)
		return;
	int left = gWideConfigChrome.pixels ? gWideConfigLeft : 0;
	int gap = gWideConfigChrome.pixels ? gWideConfigGap : 0;
	int split = LandscapeColumnSplit();
	/* Scroll the English voice hint with its grid as a single centered band. */
	int voiceGrid = LAND_VOICE_GRID_Y - LAND_LIST_TOP;
	int voiceStart = gSteam ? LAND_VOICE_HINT_Y - LAND_LIST_TOP : voiceGrid;
	for(int row = start; row < end; ++row)
	{
		Bmp_t strip = *source;
		int sy = row - y;
		int voiceBand = source == &gLandscapeOriginal && sy >= voiceStart && sy < voiceGrid + LAND_VOICE_GRID_HEIGHT;
		if(!gap || voiceBand)
		{
			Bmp_Crop(&strip, &(Rect_t){LAND_LIST_LEFT, sy, LAND_LIST_RIGHT - 1, sy});
			Bmp_Blit(sheet, LAND_LIST_LEFT + (voiceBand && gWideConfigChrome.pixels ? gWideConfigVoiceOffset : left), row, &strip, 1, 0);
			continue;
		}
		Bmp_Crop(&strip, &(Rect_t){LAND_LIST_LEFT, sy, split - 1, sy});
		Bmp_Blit(sheet, LAND_LIST_LEFT + left, row, &strip, 1, 0);
		const uint32_t* pixel = (const uint32_t*)(source->pixels + sy * source->pitch);
		/* Keep the full-width section rule while moving the controls inward. */
		int divider = pixel[split - 1] == pixel[split] && pixel[split] >> 24;
		int rowGap = divider ? 2 * (gWideConfigVoiceOffset - left) : gap;
		strip = *source;
		Bmp_Crop(&strip, &(Rect_t){split, sy, LAND_LIST_RIGHT - 1, sy});
		Bmp_Blit(sheet, split + left + rowGap, row, &strip, 1, 0);
		if(divider)
		{
			Bmp_t bridge = *source;
			Bmp_Crop(&bridge, &(Rect_t){split, sy, split, sy});
			PortraitPanel_Stamp(sheet, &bridge, split + left, row, rowGap, 1);
		}
	}
}

const Bmp_t* SettingsPanel_OrientationBitmap(uint32_t* serial)
{
	Window_t* window = gConfigWindow;
	if(SettingsPanel_InPortrait() || gOutput.width <= 0)
		return NULL;
	if(!window || !window->frameVisible || !window->obj.vt->isVisible(&window->obj))
	{
		if(!gOptionsOpening || !gFadeUnderlay.pixels)
			return NULL;
		*serial = LANDSCAPE_ORIENTATION_SERIAL | LANDSCAPE_SETTINGS_LIST | LANDSCAPE_SETTINGS_FULL_BLEED;
		return &gFadeUnderlay;
	}
	if(SubpageActive() && gPanel)
		return InitializeConfigTypeface(&gFont, &gGlyph, LAND_TYPE) ? SubpageLandscape(serial) : NULL;
	if(!InitializeConfigTypeface(&gFont, &gGlyph, LAND_TYPE))
		return NULL;
	if(!gPortraitArt)
	{
		LoadConfigArt();
		gPortraitArt = 1;
	}
	MobileViewport_t safe;
	int width = MobileViewport_LandscapeCanvas(gOutput, gSafe, &safe);
	int wide = width >= 1280 && PrepareWideConfig(width, safe);
	if(!wide)
		width = 1280;
	if(gLandscapeSheet.w != width)
		Bmp_Free(&gLandscapeSheet);
	if(!gLandscapeSheet.pixels && !Bmp_Alloc(&gLandscapeSheet, width, 960, PM_RGB32))
		return NULL;
	SettingState_t state;
	ReadState(&state);
	if((wide || PrepareLandscapeChrome()) && PrepareLandscapeOriginal(&state) && PrepareLandscapeRows(&state))
	{
		/* The rooftop, plate glow, logo and footer have screen coordinates.
		 * Only the original controls and appended rows move with the list. */
		Blit_Copy(&gLandscapeSheet, wide ? &gWideConfigChrome : &gTransferLandscapeChrome);
		CopyLandscapeList(&gLandscapeSheet, &gLandscapeOriginal, 0);
		CopyLandscapeList(&gLandscapeSheet, &gLandscapeRows, LAND_NATIVE_HEIGHT);
		PaintSliderFeedback(&gLandscapeSheet, &state, 1);
		int scroll = gLandscapeScroll + MobileScroll_EdgeOffset(&gConfigMomentum);
		FadeConfigListEdges(&gLandscapeSheet, wide ? &gWideConfigChrome : &gTransferLandscapeChrome,
			LAND_CLIP_TOP, LandscapeListBottom(), scroll > LAND_PLAYBACK_FIRST - LAND_CLIP_TOP - LAND_HEADING,
			scroll < LAND_NATIVE_HEIGHT + gLandscapeRows.h - (LandscapeListBottom() - LAND_LIST_TOP));
		PaintLandscapeButtons(&gLandscapeSheet, &state, FOOTER, FOOTER, 0);
	}
	else
		return NULL;
	PaintScrollBar(&gLandscapeSheet, LandscapeScrollTrackX(),
		LAND_LIST_TOP + LAND_LOGO_CLEARANCE,
		(LandscapeListBottom() - LAND_LIST_TOP) - LAND_LOGO_CLEARANCE, LAND_NATIVE_HEIGHT + gLandscapeRows.h - LAND_LOGO_CLEARANCE,
		gLandscapeScroll);
	if(!gSettingsPrompt)
		PaintPadFocus(&gLandscapeSheet);
	PaintLandscapeLogo(&gLandscapeSheet, wide, safe);
	if(gSettingsPrompt)
		PaintConfigPrompt(&gLandscapeSheet, wide ? gWideConfigSafe : (MobileViewport_t){0, 0, 1280, 960});
	gOrientationPixels = (gOrientationPixels + 1) & 0x001fffffu;
	*serial = (LandscapeListIdentity() & ~0x001fffffu) | gOrientationPixels;
	if(gPanel && !gReadyLogged && getenv("BGI_PREVIEW_PRESENTATION"))
	{
		gReadyLogged = 1;
		fprintf(stderr, "mobile: landscape config ready language=%s voices=%d\n",
			gMobileJapanese ? "ja" : "en", gCounts[VOICES]);
	}
	gLastOpacity = ConfigOpacity();
	if(wide && gLastOpacity < 256 && gFadeUnderlay.w == width && gFadeUnderlay.h == gLandscapeSheet.h)
	{
		if(!gFadeSheet.pixels && !Bmp_Alloc(&gFadeSheet, width, gLandscapeSheet.h, PM_RGB32))
			return &gLandscapeSheet;
		if(gFadeSheet.w == width && gFadeSheet.h == gLandscapeSheet.h)
		{
			Blit_Copy(&gFadeSheet, &gFadeUnderlay);
			Blit_Blend(&gFadeSheet, &gLandscapeSheet, 256 - gLastOpacity);
			return &gFadeSheet;
		}
	}
	return BlendSubpage(&gLandscapeSheet);
}

static int ConfigPromptButtonAt(int x, int y)
{
	int landscape = !SettingsPanel_InPortrait();
	x = x * (landscape ? gLandscapeSheet.w : WIDTH) / 65536;
	y = y * (landscape ? 960 : gSheet.h) / 65536;
	for(int i = 0; i < 2; ++i)
		if(Contains(gSettingsPromptButtons[i], x, y))
			return i + 1;
	return 0;
}

static void RepaintConfigPrompt(void)
{
	gPointerRepaint = 1;
	++gOrientationPixels;
	Present_RequestFull();
}

static void QueueConfigPrompt(int button)
{
	if(!gSettingsPrompt || !button || gSettingsPromptDecision)
		return;
	gSettingsPromptDecision = button;
	gSettingsPromptDecisionAt = GetTicks();
	RepaintConfigPrompt();
}

static void FinishConfigPrompt(int button)
{
	if(!gSettingsPrompt || !button)
		return;
	int prompt = gSettingsPrompt;
	int option = prompt == SETTINGS_PROMPT_RESET ? 2 : 1;
	gSettingsPrompt = SETTINGS_PROMPT_NONE;
	gSettingsPromptPressed = gSettingsPromptDecision = 0;
	MobilePad_CancelPending();
	RepaintConfigPrompt();
	if(button == 1)
	{
		if(prompt == SETTINGS_PROMPT_SETUP)
		{
			ReadingPrefs_t saved = Reading_GetPrefs();
			if(memcmp(&gDraft, &saved, sizeof saved) != 0)
				Reading_SavePrefs(gDraft);
			if(!GlobalDB_Save())
				fprintf(stderr, "mobile: could not save the current game progress before returning to setup\n");
			Engine_ReturnToSetup();
			return;
		}
		gSettingsPromptConfirmed = 1;
		Decide(FOOTER, option);
		gSettingsPromptConfirmed = 0;
	}
}

static int SettingsFooterAt(int x, int y, int landscape, int padded)
{
	int found = -1, nearest = 49;
	for(int i = 0; i < 3; ++i)
	{
		MobileViewport_t cell = landscape ? PadNativeSettingCell(FOOTER, i) : FooterCell(i);
		if(!gPanel->buttons[gOffsets[FOOTER] + i].button->enabled)
			continue;
		int distance = MobileScroll_HitDistance(cell, x, y, padded ? 10 : 0, padded ? (landscape ? 38 : 22) : 0);
		if(distance >= 0 && distance < nearest)
		{
			found = i;
			nearest = distance;
		}
	}
	return found;
}

static int LandscapeNativeHit(int x, int y, int32_t offset[2])
{
	if(x < 0 || y < LAND_CLIP_TOP)
		return -1;
	if(y >= LandscapeListBottom())
	{
		for(int i = 0; i < 3; ++i)
		{
			MobileViewport_t cell = PadNativeSettingCell(FOOTER, i);
			int item = gOffsets[FOOTER] + i;
			if(Contains(cell, x, y) && gPanel->buttons[item].button->enabled)
			{
				if(offset)
					offset[0] = x - cell.x, offset[1] = y - cell.y;
				return item;
			}
		}
		return -1;
	}
	int group = FOOTER;
	if(y < LandscapeListBottom())
	{
		y += gLandscapeScroll;
		if(y >= LAND_PLAYBACK_FIRST && y < LAND_AUDIO_HEADING_Y)
			group = 1 + (y - LAND_PLAYBACK_FIRST) / LAND_ROW;
		else if(y >= LAND_AUDIO_FIRST && y < LAND_AUDIO_ALLOW_Y)
			group = 9 + (y - LAND_AUDIO_FIRST) / LAND_ROW;
		else if(y >= LAND_VOICE_GRID_Y && y < LAND_VOICE_GRID_Y + LAND_VOICE_GRID_HEIGHT)
			group = VOICES;
		else
			return -1;
		int count;
		const Label_t* choices = Choices(group, &count);
		if(choices)
		{
			int option = ChoiceAt(choices, count, LandscapeControlsX(), LAND_LIST_RIGHT, x);
			if(option < 0)
				return -1;
			int item = gOffsets[group] + OriginalOption(group, option, count);
			const PanelInfo_t* info = &gPanel->buttons[item];
			if(offset)
				offset[0] = offset[1] = 0;
			return info->hasBitmap && info->button->enabled ? item : -1;
		}
		y -= LandscapeRowShift(group);
	}
	Rect_t rect;
	DispObj_ScreenRect(&gConfigWindow->obj, &rect);
	int32_t point[] = {rect.l + x - LandscapeNativeControlOffset(group), rect.t + y};
	int hit = ButtonPanel_HitTestAt(gPanel, point, offset, 1);
	return hit >= 0 && gPanel->buttons[hit].group == group ? hit : -1;
}

static void TapLandscapeRow(int group, int x)
{
	if(x < LAND_LIST_LEFT || x >= LAND_LIST_RIGHT)
		return;
	if(group >= CUSTOMIZE_LAYOUT)
	{
		SetOption(group, 0);
		return;
	}
	int controls = LandscapeControlsX(), count;
	if(!group || x < controls)
		return;
	const Label_t* choices = Choices(group, &count);
	if(choices)
	{
		int option = ChoiceAt(choices, count, controls, LAND_LIST_RIGHT, x);
		if(option >= 0)
			SetOption(group, (unsigned char)OriginalOption(group, option, count));
	}
	else
	{
		MobileViewport_t track = LandscapeStepTrack(0);
		if(x < track.x + track.width + track.x - controls)
			SetOption(group, (unsigned char)StepAt(track, count, x));
	}
}

static void LandscapeTap(int x, int y)
{
	int contentY = y - LAND_LIST_TOP + gLandscapeScroll;
	if(y >= LAND_CLIP_TOP && y < LandscapeListBottom())
	{
		if(contentY >= LAND_NATIVE_HEIGHT)
		{
			TapLandscapeRow(ConfigEntryAt(&gLandscapeList, READING_SECTION,
				contentY - LAND_NATIVE_HEIGHT), x);
			return;
		}
		int audioY = LandscapeAudioMixY();
		if(contentY >= audioY && contentY < audioY + LAND_ROW)
		{
			TapLandscapeRow(ALLOW_OTHER_AUDIO, x);
			return;
		}
	}

	int32_t offset[2];
	int hit = LandscapeNativeHit(x, y, offset);
	if(hit >= 0)
	{
		gPanel->clickX = offset[0];
		gPanel->clickY = offset[1];
		Decide(gPanel->buttons[hit].group, gPanel->buttons[hit].index);
	}
}

void SettingsPanel_OrientationTap(uint32_t serial, int x, int y)
{
	if(gConfigMomentumScope == serial && MobileScroll_Stop(&gConfigMomentum))
	{
		gPointerRepaint = 1;
		Present_RequestFull();
		return;
	}
	if(gSubpageFade.source.pixels || gSubpageClicked || !PortraitPanel_IsOrientation(serial) ||
		(serial & 0x001fffffu) != gOrientationSerial ||
		(unsigned)x >= 65536 || (unsigned)y >= 65536 || !PortraitPanel_Active(gPanel) || SettingsPanel_InPortrait())
		return;
	SettingsPanel_ClearPadFocus();
	if(gSettingsPrompt)
		QueueConfigPrompt(ConfigPromptButtonAt(x, y));
	else
	{
		int subpage = (serial & LANDSCAPE_SAVE_TRANSFER) != 0;
		int px = x * (subpage ? gTransferLandscapeScreen.w : gLandscapeSheet.w) / 65536;
		int py = y * 960 / 65536;
		if(ConfigLogoHit(px, py))
			return;
		if(subpage)
			QueueSubpageClick(TransferHit(px, py));
		else if(!SubpageActive())
			LandscapeTap(LandscapeNativeX(px, py), py);
	}
}

static const Bmp_t* PendingOptions(uint32_t* serial, uint32_t* menuSerial)
{
	if(!gOptionsOpening || !gFadeUnderlay.pixels || gOptionsFadeTick ||
		gFadeUnderlay.h != BGI_MIN(2340, (int)((int64_t)WIDTH * gOutput.height / gOutput.width)))
		return NULL;
	/* Keep the outgoing production composition until the settings sheet
	 * exists. Keep its input identity inert while the VM builds controls. */
	*serial = gPixels;
	*menuSerial = PORTRAIT_SETTINGS_SERIAL;
	return &gFadeUnderlay;
}

const Bmp_t* SettingsPanel_Bitmap(uint32_t* serial, uint32_t* menuSerial)
{
	Window_t* w = gConfigWindow;
	if(SettingsPanel_ReturnActive() || !SettingsPanel_InPortrait())
		return NULL;
	if(!w || !gGfx || !gWindowsShown || !w->frameVisible ||
		!w->obj.vt->isVisible(&w->obj) || w->obj.vt->sortKey(&w->obj) < Gfx_GetDrawLimit(gGfx) ||
		!InitializeConfigFont())
		return PendingOptions(serial, menuSerial);
	if(!gPortraitArt)
	{
		if(!gRooftop.pixels)
			LoadRooftop(&w->frame);
		LoadConfigArt();
		gPortraitArt = 1;
	}
	if(!PrepareChrome())
		return PendingOptions(serial, menuSerial);
	SettingState_t state;
	ReadState(&state);
	int changed = !gPaintedContent || memcmp(&state, &gPainted, sizeof state) != 0;
	if(changed)
	{
		if(!UpdateContent(&state))
			return NULL;
		gPainted = state;
		gPaintedContent = 1;
	}
	gScroll = BGI_MIN(gScroll, BGI_MAX(0, gContent.h - gBodyHeight));
	if(changed || gDrawnScroll != gScroll || gPointerRepaint)
	{
		PaintScreen(&state);
		gPointerRepaint = 0;
		if(gDrawnScroll < 0 && !gPanel && getenv("BGI_PREVIEW_PRESENTATION"))
			fprintf(stderr, "mobile: portrait config opening\n");
		gDrawnScroll = gScroll;
		gPixels = PORTRAIT_SETTINGS_SERIAL | ((gPixels + 1) & 0x0fffffffu);
	}
	*serial = gPixels;
	*menuSerial = gIdentity;
	if(!gReadyLogged && PortraitPanel_Active(gPanel) && getenv("BGI_PREVIEW_PRESENTATION"))
	{
		gReadyLogged = 1;
		fprintf(stderr, "mobile: portrait config ready language=%s voices=%d\n",
			gMobileJapanese ? "ja" : "en", gCounts[VOICES]);
	}
	int opacity = ConfigOpacity();
	if(!gFadeReported && opacity > 0 && opacity < 256 && getenv("BGI_PREVIEW_PRESENTATION"))
	{
		fprintf(stderr, "mobile: portrait config %s opacity=%d\n",
			gOptionsOpening || gConfigFade == CONFIG_FADE_IN ? "fade-in" : "fade-out", opacity);
		gFadeReported = 1;
	}
	if(opacity != gLastOpacity)
	{
		gLastOpacity = opacity;
		gPixels = PORTRAIT_SETTINGS_SERIAL | ((gPixels + 1) & 0x0fffffffu);
		*serial = gPixels;
	}
	if(opacity >= 256 || !gFadeUnderlay.pixels || gFadeUnderlay.w != gSheet.w || gFadeUnderlay.h != gSheet.h)
	{
		if(gSubpageFade.source.pixels)
		{
			gPixels = PORTRAIT_SETTINGS_SERIAL | ((gPixels + 1) & 0x0fffffffu);
			*serial = gPixels;
		}
		return BlendSubpage(&gSheet);
	}
	if(opacity == 0)
		return &gFadeUnderlay;
	if(gFadeSheet.w != gSheet.w || gFadeSheet.h != gSheet.h || !gFadeSheet.pixels)
	{
		Bmp_Free(&gFadeSheet);
		if(!Bmp_Alloc(&gFadeSheet, gSheet.w, gSheet.h, PM_RGB32))
			return &gSheet;
	}
	Blit_Copy(&gFadeSheet, &gFadeUnderlay);
	Blit_Blend(&gFadeSheet, &gSheet, 256 - opacity);
	return &gFadeSheet;
}

static void ScrollPixels(int shift)
{
	int next = BGI_MAX(0, BGI_MIN(gScroll - shift, gContent.h - gBodyHeight));
	if(next != gScroll)
	{
		gScroll = next;
		Present_RequestFull();
	}
}

static void LandscapeScrollPixels(int shift)
{
	int limit = LAND_NATIVE_HEIGHT + gLandscapeRows.h - (LandscapeListBottom() - LAND_LIST_TOP);
	int next = BGI_MAX(0, BGI_MIN(gLandscapeScroll - shift, limit));
	if(next != gLandscapeScroll)
	{
		gLandscapeScroll = next;
		Present_RequestFull();
	}
}

int SettingsPanel_Scroll(uint32_t serial, int delta)
{
	int landscape = !SettingsPanel_InPortrait() && serial == LandscapeListIdentity();
	if((!landscape && (!SettingsPanel_InPortrait() || serial != gIdentity || !gPaintedContent)) ||
		!PortraitPanel_Active(gPanel))
		return 0;
	if(SubpageActive() || gSettingsPrompt || gConfigPointer.mode == CONFIG_SLIDING)
		return 1;
	gConfigMomentum.active = 0;
	SettingsPanel_ClearPadFocus();
	if(landscape)
		LandscapeScrollPixels((int)((int64_t)delta * 960 / 65536));
	else
		ScrollPixels((int)((int64_t)delta * gSheet.h / 65536));
	gWheelMuteUntil = GetTicks() + 140;
	gPointerRepaint = 1;
	Present_RequestFull();
	return 1;
}

void SettingsPanel_UpdateScroll(uint32_t now)
{
	if(gConfigMomentum.active)
	{
		int edge = MobileScroll_EdgeOffset(&gConfigMomentum);
		int portrait = SettingsPanel_InPortrait();
		uint32_t scope = portrait ? gIdentity : LandscapeListIdentity();
		if(scope != gConfigMomentumScope || !PortraitPanel_Active(gPanel) ||
			SubpageActive() || gSettingsPrompt || HudLayout_Active())
			gConfigMomentum.active = 0;
		int shift = MobileScroll_Step(&gConfigMomentum, now);
		if(shift)
		{
			int before = portrait ? gScroll : gLandscapeScroll;
			if(portrait)
				ScrollPixels(shift);
			else
				LandscapeScrollPixels(shift);
			if(before == (portrait ? gScroll : gLandscapeScroll))
			{
				int height = portrait ? gBodyHeight : LandscapeListBottom() - LAND_LIST_TOP;
				int content = portrait ? gContent.h : LAND_NATIVE_HEIGHT + gLandscapeRows.h;
				MobileScroll_HitEdge(&gConfigMomentum, now, height, -shift,
					content > height && Reading_MenuAnimationsEnabled());
			}
			else
				gWheelMuteUntil = now + 140;
		}
		if(edge != MobileScroll_EdgeOffset(&gConfigMomentum))
		{
			gPointerRepaint = 1;
			Present_RequestFull();
		}
	}
	if(gSettingsPromptDecision && now - gSettingsPromptDecisionAt >= PANEL_TOUCH_CLICK_MS)
		FinishConfigPrompt(gSettingsPromptDecision);
	int pressed = MobilePad_ConfirmHeld() | (MobilePad_ActionHeld(PAD_BACK) << 1) |
		(MobilePad_ActionHeld(PAD_DOCK) << 2) | (MobilePad_ActionHeld(PAD_TITLE) << 3);
	if(MobilePad_IsActive())
		pressed |= 16 | (MobilePad_EffectiveFamily() << 5) |
			((MobilePad_GetBinding(PAD_BACK) + 1) << 8) | ((MobilePad_GetBinding(PAD_CONFIRM) + 1) << 13) |
			((MobilePad_GetBinding(PAD_DOCK) + 1) << 18) | ((MobilePad_GetBinding(PAD_TITLE) + 1) << 23);
	if(gPaintedControllerPress != pressed)
	{
		gPaintedControllerPress = pressed;
		if(gPanel)
			RedrawPadSettings();
	}
	if(SaveTransferPage_Update())
	{
		gPadSettings.transfer = 0;
		TransferRepaint();
		if(!SaveTransferPage_Active())
			SavePanel_ImportChanged();
	}
	if(SaveTransferLoad_ClosesConfig() && gPanel && !gSubpageClicked && !gSubpageFade.source.pixels &&
		Decide(FOOTER, 0))
		SaveTransferLoad_Request();
	if(gController.page && gController.renderedDetectedFamily != MobilePad_DetectedFamily() && PortraitPanel_Active(gPanel))
		TransferRepaint();
	if(gSubpageClicked && now - gSubpageClickTime >= PANEL_TOUCH_CLICK_MS)
	{
		int action = gSubpageClicked;
		gSubpageClicked = 0;
		if(SubpageActive() && PortraitPanel_Active(gPanel))
			SubpageActivate(action);
	}
	if(gSubpageFade.source.pixels && (int32_t)(now - gSubpageFade.next) >= 0)
	{
		gSubpageFade.next = now + 16;
		Present_RequestFull();
	}
	if(SubpageActive() && gTransferPressed && gTransferHover == gTransferPressed &&
		!gTransferHighlight && now - gTransferDownAt >= PANEL_TOUCH_HOVER_MS)
	{
		gTransferHighlight = gTransferPressed;
		TouchFeedback_Haptic(TOUCH_HAPTIC_HOLD);
		TransferRepaint();
	}
	if(gController.page && !gController.restore)
	{
		MobilePadCaptureState_t result = MobilePad_TakeCaptureResult();
		if(result > PAD_CAPTURE_ACTIVE)
		{
			switch(result)
			{
				case PAD_CAPTURE_BOUND:
				case PAD_CAPTURE_CLEARED:
					gController.message = (Label_t){"Assignment saved", "割り当てを保存しました"};
					break;
				case PAD_CAPTURE_CANCELLED:
					gController.message = (Label_t){"Capture cancelled", "入力を中止しました"};
					break;
				case PAD_CAPTURE_REJECTED: gController.message = ControllerError(PAD_BIND_INVALID); break;
				case PAD_CAPTURE_IO_ERROR: gController.message = ControllerError(PAD_BIND_IO_ERROR); break;
				default: break;
			}
			gPadSettings.transfer = MobilePad_IsActive() ? CONTROLLER_CAPTURE : 0;
			TransferRepaint();
		}
	}
	if(gSettingsPrompt && gSettingsPromptPressed && !gSettingsPromptHold &&
		now - gSettingsPromptDownAt >= PANEL_TOUCH_HOVER_MS)
	{
		gSettingsPromptHold = 1;
		TouchFeedback_Haptic(TOUCH_HAPTIC_HOLD);
		RepaintConfigPrompt();
	}
	if(gConfigPointer.footer && gConfigPointer.footerInside && !gFooterHover &&
		now - gConfigPointer.downAt >= PANEL_TOUCH_HOVER_MS)
	{
		gFooterHover = gConfigPointer.footer;
		TouchFeedback_Haptic(TOUCH_HAPTIC_HOLD);
		gPointerRepaint = 1;
		Present_RequestFull();
	}
	if(gConfigPointer.mode == CONFIG_SLIDING && !gConfigPointer.sliderHaptic &&
		now - gConfigPointer.downAt >= PANEL_TOUCH_HOVER_MS)
	{
		gConfigPointer.sliderHaptic = 1;
		TouchFeedback_Haptic(TOUCH_HAPTIC_HOLD);
	}
	if(gFooterActivation && now - gFooterActivationTime >= (gFooterActivation == 3 ? 72u : 32u))
	{
		int option = gFooterActivation - 1;
		gFooterActivation = 0;
		if(PortraitPanel_Active(gPanel) && Panel_Allowed())
			Decide(FOOTER, option);
		gPointerRepaint = 1;
		Present_RequestFull();
	}
	if(gOptionsOpening && gOptionsFadeTick && gLastOpacity < 256 &&
		(int32_t)(now - gOptionsFadeNext) >= 0)
	{
		gOptionsFadeNext = now + 16;
		Present_RequestFull();
	}
	if(SettingsPanel_ReturnActive() && (int32_t)(now - gOptionsReturn.next) >= 0)
	{
		gOptionsReturn.next = now + (Reading_MenuAnimationsEnabled() ? 16 : 100);
		Present_RequestFull();
	}
	int repaint = 0;
	if(gSliderTrail.count && (int32_t)(now - gSliderTrail.next) >= 0)
	{
		int remaining = 0;
		for(int i = 0; i < gSliderTrail.count; ++i)
			if(now - gSliderTrail.trail[i].at < SLIDER_TRAIL_MS)
				gSliderTrail.trail[remaining++] = gSliderTrail.trail[i];
		gSliderTrail.count = remaining;
		gSliderTrail.next = now + 16;
		repaint = 1;
	}
	if(gWheelMuteUntil && (int32_t)(now - gWheelMuteUntil) >= 0)
	{
		gWheelMuteUntil = 0;
		repaint = 1;
	}
	if(gPanel)
	{
		if(gPendingSliderGroup &&
			(gPanel->groups[gPendingSliderGroup].selected == gPendingSliderOption ||
				Decide(gPendingSliderGroup, gPendingSliderOption)))
			gPendingSliderGroup = 0;
		if(gPadSettings.scrollUntil && (int32_t)(now - gPadSettings.scrollUntil) >= 0)
			gPadSettings.scrollUntil = 0;
		int active = gConfigPointer.mode == CONFIG_SCROLLING || gConfigPointer.mode == CONFIG_SCROLLBAR ||
			gWheelMuteUntil || gPadSettings.scrollUntil;
		if(active != gScrollBar.active)
		{
			gScrollBar.active = active;
			gScrollBar.changedAt = now;
			gScrollBar.from = gScrollBar.opacity;
		}
		if((active || gScrollBar.opacity || gScrollBar.from) && (int32_t)(now - gScrollBar.nextFrame) >= 0)
		{
			uint32_t elapsed = now - gScrollBar.changedAt;
			int duration = active ? SCROLLBAR_RISE_MS : SCROLLBAR_DIM_MS;
			int goal = active ? SCROLLBAR_BRIGHT : SCROLLBAR_REST;
			int fade = (int)BGI_MIN(elapsed, (uint32_t)duration);
			int opacity = gScrollBar.from + (goal - gScrollBar.from) * fade / duration;
			if(!active && elapsed >= SCROLLBAR_IDLE_MS)
				opacity = SCROLLBAR_REST * (SCROLLBAR_HIDE_MS -
					(int)BGI_MIN(elapsed - SCROLLBAR_IDLE_MS, (uint32_t)SCROLLBAR_HIDE_MS)) / SCROLLBAR_HIDE_MS;
			if(opacity != gScrollBar.opacity)
			{
				gScrollBar.opacity = opacity;
				repaint = 1;
			}
			gScrollBar.nextFrame = now + 16;
		}
	}
	if(repaint)
	{
		gPointerRepaint = 1;
		Present_RequestFull();
	}
}

static int NativeSettingsChanged(const SettingState_t* state)
{
	return memcmp(&state->selected[1], &gOpened.selected[1], (VOICES - 1) * sizeof state->selected[0]) ||
		memcmp(state->art[VOICES], gOpened.art[VOICES], sizeof state->art[VOICES]);
}

int SettingsPanel_InterceptDecision(const ButtonPanel_t* panel, int group, int option, int flag)
{
	if(!panel || panel != gPanel || gSettingsPromptConfirmed)
		return 0;
	int cancel = group == -1 || (flag && group == FOOTER && option == 1);
	int reset = flag && group == FOOTER && option == 2;
	if(gController.page && cancel)
		return ControllerBack();
	if(gSettingsPrompt)
	{
		if(cancel)
			QueueConfigPrompt(2);
		return 1;
	}
	if(!cancel && !reset)
		return 0;
	SettingState_t current;
	ReadState(&current);
	if(!NativeSettingsChanged(&current) && !memcmp(&current.mobile, &gOpened.mobile, sizeof current.mobile))
		return 0;
	gSettingsPrompt = reset ? SETTINGS_PROMPT_RESET : SETTINGS_PROMPT_DISCARD;
	gSettingsPromptPressed = 0;
	MobilePad_CancelPending();
	if(getenv("BGI_PREVIEW_PRESENTATION"))
		fprintf(stderr, "mobile: %s settings prompt\n", reset ? "reset" : "discard");
	RepaintConfigPrompt();
	return 1;
}

void SettingsPanel_Commit(const ButtonPanel_t* panel, int group, int option, int flag)
{
	if(panel != gPanel || group != FOOTER || !flag)
		return;
	if(option < 2)
	{
		gConfigClosing = 1;
		BeginOptionsReturn();
	}
	if(option == 0)
	{
		SettingState_t current;
		ReadState(&current);
		gSaveNativeConfig = NativeSettingsChanged(&current);
		ReadingPrefs_t saved = Reading_GetPrefs();
		if(memcmp(&gDraft, &saved, sizeof saved) != 0)
			Reading_SavePrefs(gDraft);
	}
	else if(option == 2)
	{
		gDraft = Reading_DefaultPrefs();
		gResetProc = gPanel->p.id;
		gWheelMuteUntil = 0;
		memset(&gScrollBar, 0, sizeof gScrollBar);
		gPointerRepaint = 1;
	}
}

static int Decide(int group, int option)
{
	if(group == FOOTER && option > 0 && SettingsPanel_InterceptDecision(gPanel, group, option, 1))
		return 1;
	int item = gOffsets[group] + option;
	int decided;
	if(group == FOOTER && option == 0 && SaveTransferLoad_ClosesConfig())
		decided = Reading_SaveTransferTransition(gPanel, item, 0);
	else if(group == FOOTER && option < 2 && Reading_TitleOwns(PORTRAIT_SETTINGS_SERIAL))
		decided = Reading_TitleTransition(gPanel, item, PORTRAIT_SETTINGS_SERIAL, PORTRAIT_COVER_TITLE_SERIAL, NULL);
	else
		decided = PortraitPanel_Decide(gPanel, item);
	if(!decided)
		return 0;
	if(getenv("BGI_PREVIEW_PRESENTATION"))
		fprintf(stderr, "mobile: configuration group %d option %d\n", group, option);
	Present_RequestFull();
	return 1;
}

int SettingsPanel_LoadImportCanOpen(void)
{
	return !gConfigWindow && !SettingsPanel_ReturnActive();
}

void SettingsPanel_CloseAfterHud(void)
{
	if(gPanel && (gOptionsUnderlayIsDialogue || Reading_HudInGame()) && !Reading_TitleOwns(PORTRAIT_SETTINGS_SERIAL))
		Decide(FOOTER, 0);
}

static void TapPortraitRow(int group, int x)
{
	int count, displayed = 0;
	const Label_t* choices = Choices(group, &count);
	if(count < 3 && (x < CONTROL_X || x >= RIGHT))
		return;
	if(choices)
	{
		displayed = ChoiceAt(choices, count, CONTROL_X, RIGHT, x);
		if(displayed < 0)
			return;
	}
	else
	{
		MobileViewport_t track = StepTrack(group, count, gPortraitList.row[group]);
		/* The end captions and gaps share the tap row, so the compact
		 * original marks do not become the touch-target size. */
		if(x > track.x + track.width + StepGuideWidth(group))
			return;
		displayed = StepAt(track, count, x);
	}
	SetOption(group, (unsigned char)OriginalOption(group, displayed, count));
}

static void SetOption(int group, unsigned char option)
{
	switch(group)
	{
		case TEXT_SIZE: gDraft.textSize = option; break;
		case LINE_SPACING: gDraft.lineSpacing = option; break;
		case BACKDROP: gDraft.backdrop = option ? READING_BACKDROP_SOFT : READING_BACKDROP_PLAIN; break;
		case ORIENTATION: gDraft.orientation = option; break;
		case TOUCH_FEATHER: gDraft.touchFeatherOff = option; break;
		case TAP_ANYWHERE: gDraft.tapAnywhereOff = option; break;
		case ALLOW_OTHER_AUDIO: gDraft.allowOtherAudio = option; break;
		case CONFIRMATIONS: gDraft.confirmationsOff = option; break;
		case DOCK_STYLE: gDraft.dockStyle = option; break;
		case LEFT_HAND_CONTROLS: gDraft.leftHandControls = option; break;
		case HOLD_ACTION: gDraft.holdAction = kHoldActionValues[option]; break;
		case NEXT_SWIPE: case BACKLOG_SWIPE: SetSwipe(group, option); break;
		case RESUME_ON_LAUNCH: gDraft.resumeOnLaunch = option; break;
		case READER_MODE: gDraft.readerMode = option; break;
		case SAVE_PROGRESS: gDraft.saveProgress = option; break;
		case STORY_HAPTICS: gDraft.storyHapticsOff = option; break;
		case LOW_POWER: gDraft.lowPower = option; break;
		case MENU_ANIMATIONS:
			if(!gDraft.lowPower)
				gDraft.menuAnimationsOff = option;
			break;
		case CONTROL_HAPTICS: gDraft.controlHapticsOff = option; break;
		case CONTROLLER_VIBRATION: gDraft.controllerVibrationOff = option; break;
		case CHARACTER_SPRITES: gDraft.characterSpritesOff = option; break;
		case FULL_PAGE_TINT: case SCENE_DIM: *SliderValue(&gDraft, group) = option; break;
		case CUSTOMIZE_LAYOUT: HudLayout_Open(gSteam, gDraft); return;
		case CONTROLLER_CONFIG: OpenControllerPage(); return;
		case SAVE_TRANSFERS: OpenTransferPage(0); return;
		case RETURN_TO_SETUP:
			gSettingsPrompt = SETTINGS_PROMPT_SETUP;
			gSettingsPromptPressed = gSettingsPromptHold = 0;
			MobilePad_CancelPending();
			RepaintConfigPrompt();
			return;
		default: Decide(group, option); return;
	}
	Present_RequestFull();
}

static MobileViewport_t PadNativeSettingCell(int group, int option)
{
	const PanelInfo_t* item = &gPanel->buttons[gOffsets[group] + option];
	if(!item->virt)
		return (MobileViewport_t){0};
	Rect_t rect, window;
	DispObj_ScreenRect(item->virt, &rect);
	DispObj_ScreenRect(&gConfigWindow->obj, &window);
	int x = rect.l - window.l, y = rect.t - window.t;
	if(group == FOOTER)
		return LandscapeFooterCell(rect, window);
	else
	{
		x += LandscapeNativeControlOffset(group);
		y += LandscapeRowShift(group) - gLandscapeScroll;
		if(gWideConfigChrome.pixels)
			x += group == VOICES ? gWideConfigVoiceOffset :
				gWideConfigLeft + (x >= LandscapeColumnSplit() ? gWideConfigGap : 0);
	}
	return (MobileViewport_t){x, y, rect.r - rect.l + 1, rect.b - rect.t + 1};
}

static MobileViewport_t PadSettingsList(void)
{
	return SettingsPanel_InPortrait() ? (MobileViewport_t){LEFT, gListTop, RIGHT - LEFT, gBodyHeight} :
		(MobileViewport_t){LAND_LIST_LEFT + (gWideConfigChrome.pixels ? gWideConfigLeft : 0),
			LAND_LIST_TOP + LAND_LOGO_CLEARANCE,
			LAND_LIST_RIGHT - LAND_LIST_LEFT + (gWideConfigChrome.pixels ? gWideConfigGap : 0),
			(LandscapeListBottom() - LAND_LIST_TOP) - LAND_LOGO_CLEARANCE};
}

static MobileViewport_t PadSettingRow(int group)
{
	MobileViewport_t row = PadSettingsList();
	if(SettingsPanel_InPortrait())
	{
		row.y = gListTop + gPortraitList.row[group] - gScroll;
		row.height = ROW;
		if(group == VOICES)
		{
			row.y = gListTop + gVoiceY - SECTION - 39 - gScroll;
			row.height = SECTION + 39 + VoiceRows() * (VoiceHeight() + VOICE_GAP);
		}
	}
	else
	{
		row.y = LAND_LIST_TOP - gLandscapeScroll;
		row.height = LAND_ROW;
		if(group == VOICES)
		{
			row.y = LAND_VOICE_LABEL_Y - gLandscapeScroll;
			row.height = LAND_VOICE_GRID_Y - LAND_VOICE_LABEL_Y + LAND_VOICE_GRID_HEIGHT;
		}
		else if(group < VOICES)
			row.y = LandscapeRowTop(group) - gLandscapeScroll;
		else if(group == ALLOW_OTHER_AUDIO)
			row.y += LandscapeAudioMixY();
		else
		{
			row.y += LAND_NATIVE_HEIGHT + gLandscapeList.row[group];
			row.height = gLandscapeList.height[group];
		}
	}
	return row;
}

static MobileViewport_t SliderScreenTrack(int group, int count)
{
	MobileViewport_t row = PadSettingRow(group);
	if(SettingsPanel_InPortrait())
		return StepTrack(group, count, row.y);
	if(MobileSlider(group))
	{
		MobileViewport_t track = LandscapeStepTrack(row.y);
		if(gWideConfigChrome.pixels)
			track.x += gWideConfigLeft + gWideConfigGap;
		return track;
	}
	MobileViewport_t first = PadNativeSettingCell(group, 0);
	MobileViewport_t last = PadNativeSettingCell(group, count - 1);
	if(!first.width || !last.width)
		return (MobileViewport_t){0};
	return (MobileViewport_t){first.x, row.y, last.x + last.width - first.x, row.height};
}

static MobileViewport_t PadSettingCell(int group, int option)
{
	int count;
	const Label_t* choices = Choices(group, &count);
	if((unsigned)option >= (unsigned)count)
		return (MobileViewport_t){0};
	int original = OriginalOption(group, option, count);
	int portrait = SettingsPanel_InPortrait();
	if(group <= FOOTER)
	{
		const PanelInfo_t* item = &gPanel->buttons[gOffsets[group] + original];
		if(!item->hasBitmap || !item->button->enabled)
			return (MobileViewport_t){0};
		if(!portrait && !choices)
			return PadNativeSettingCell(group, original);
		if(group == FOOTER)
			return FooterCell(original);
		if(group == VOICES)
		{
			MobileViewport_t cell = VoiceCell(original);
			cell.y += gListTop - gScroll;
			return cell;
		}
	}
	MobileViewport_t row = PadSettingRow(group);
	int shift = !portrait && gWideConfigChrome.pixels ? gWideConfigLeft + gWideConfigGap : 0;
	if(choices)
	{
		int left = portrait ? CONTROL_X : LandscapeControlsX(), right = portrait ? RIGHT : LAND_LIST_RIGHT;
		ChoiceLayout_t layout = LayoutChoices(choices, count, left, right - left);
		int padding = BGI_MAX(2, layout.gap / 2);
		if(count >= 3)
			return (MobileViewport_t){layout.boundary[option] + shift + 2, row.y + 1,
				layout.boundary[option + 1] - layout.boundary[option] - 4, row.height - 2};
		return (MobileViewport_t){layout.left[option] + shift - padding, row.y + 1,
			layout.width[option] + 2 * padding, row.height - 2};
	}
	MobileViewport_t track = portrait ? StepTrack(group, count, row.y) : LandscapeStepTrack(row.y);
	int size = BGI_MIN(36, track.width / count - 2);
	int center = track.x + (2 * option + 1) * track.width / (2 * count);
	return (MobileViewport_t){center + shift - size / 2, track.y + (track.height - size) / 2, size, size};
}

static void PaintPadFocus(Bmp_t* sheet)
{
	if(!gPanel || !MobilePad_IsActive() || gSettingsPrompt || gController.restore)
		return;
	Rect_t clip;
	Rect_FromBmp(&clip, sheet);
	MobileViewport_t focus = {0};
	if(SubpageActive())
	{
		for(int i = 0; i < gTransferHitCount; ++i)
			if(gTransferHits[i].action == gPadSettings.transfer)
			{
				int action = gTransferHits[i].action;
				if(gSteam && gController.page && (action == CONTROLLER_BACK || action == CONTROLLER_RESTORE))
					return; /* The authored footer focus plate is already visible. */
				focus = gTransferHits[i].box;
			}
	}
	else if(gPadSettings.footer)
	{
		if(gSteam)
			return;  /* The original footer hover artwork already shows focus. */
		focus = PadSettingCell(FOOTER, gPadSettings.footer - 1);
	}
	else if(gPadSettings.group)
	{
		MobileViewport_t list = PadSettingsList();
		clip.t = list.y;
		clip.b = list.y + list.height - 1;
		focus = gPadSettings.editing ? PadSettingCell(gPadSettings.group, gPadSettings.option) :
			PadSettingRow(gPadSettings.group);
	}
	Rect_t area = {focus.x, focus.y, focus.x + focus.width - 1, focus.y + focus.height - 1};
	if(focus.width <= 0 || focus.height <= 0 || !Rect_Clip(&area, &clip))
		return;
	if(MobilePad_ConfirmHeld())
	{
		PortraitPanel_PadAura(sheet, (MobileViewport_t){area.l, area.t, area.r - area.l + 1,
			area.b - area.t + 1}, gSteam);
		return;
	}
	uint32_t tint = gSteam ? 0x00d7f0f6u : 0x00efddeeu;
	int rim = BGI_MAX(3, BGI_MIN(7, focus.height / 6));
	for(int y = area.t; y <= area.b; ++y)
	{
		int distance = BGI_MIN(y - focus.y, focus.y + focus.height - 1 - y);
		int corner = BGI_MAX(0, rim - 2 - distance);
		Rect_t line = {BGI_MAX(area.l, focus.x + corner), y,
			BGI_MIN(area.r, focus.x + focus.width - corner - 1), y};
		if(line.l > line.r)
			continue;
		Bmp_t row = *sheet;
		Bmp_Crop(&row, &line);
		int strength = 59 + 96 * BGI_MAX(0, rim - distance) / rim;
		Blit_TintKeepAlpha(&row, &row, tint, strength);
	}
}

static void RedrawPadSettings(void)
{
	if(SubpageActive())
		TransferRepaint();
	else
	{
		gPointerRepaint = 1;
		Present_RequestFull();
	}
}

void SettingsPanel_ClearPadFocus(void)
{
	if(!gPadSettings.group && !gPadSettings.footer && !gPadSettings.transfer && !MobilePad_IsActive())
		return;
	memset(&gPadSettings, 0, sizeof gPadSettings);
	gSliderTrail.count = 0;
	RedrawPadSettings();
}

static void RevealPadSetting(void)
{
	MobileViewport_t list = PadSettingsList();
	MobileViewport_t cell = gPadSettings.editing ? PadSettingCell(gPadSettings.group, gPadSettings.option) :
		PadSettingRow(gPadSettings.group);
	if(cell.height <= 0 || list.height <= 0)
		return;
	for(int i = 0; i < CONFIG_SECTION_COUNT; ++i)
		if(gPadSettings.group == kSections[i].rows[0])
		{
			int heading = SettingsPanel_InPortrait() ? PORTRAIT_HEADING : LAND_HEADING;
			if(cell.height + heading <= list.height)
			{
				cell.y -= heading;
				cell.height += heading;
			}
			break;
		}
	int limit = list.y + list.height;
	int bottom = cell.y + BGI_MIN(cell.height, list.height);
	int shift = cell.y < list.y ? list.y - cell.y : bottom > limit ? limit - bottom : 0;
	if(SettingsPanel_InPortrait())
		ScrollPixels(shift);
	else
		LandscapeScrollPixels(shift);
	gPadSettings.scrollUntil = GetTicks() + 240;
}

static int PadAdjacentSetting(int group, int step, int jump)
{
	int rows[SETTINGS_ENTRY_COUNT], count = 0, at = -1, section = -1;
	for(int i = 0; i < CONFIG_SECTION_COUNT; ++i)
	{
		for(int j = 0; j < kSections[i].count; ++j)
		{
			int row = kSections[i].rows[j];
			if(row == group)
			{
				at = count;
				section = i;
			}
			rows[count++] = row;
		}
		if(i == AUDIO_SECTION)
		{
			if(group == VOICES)
			{
				at = count;
				section = i;
			}
			rows[count++] = VOICES;
		}
	}
	if(at < 0)
		return rows[0];
	if(jump)
		return kSections[BGI_MAX(0, BGI_MIN(CONFIG_SECTION_COUNT - 1, section + step))].rows[0];
	return rows[BGI_MAX(0, BGI_MIN(count - 1, at + step))];
}

static int PadFirstSettingOption(int group)
{
	int count;
	Choices(group, &count);
	if(count <= 0)
		return 0;
	int selected = MobileChoice(&gDraft, group);
	if(MobileSlider(group))
		selected = SliderSelection(&gDraft, group);
	else if(group < VOICES)
		selected = gPanel->groups[group].selected;
	int display = OriginalOption(group, selected, count);
	if(selected >= 0 && PadSettingCell(group, display).width > 0)
		return display;
	for(int option = 0; option < count; ++option)
		if(PadSettingCell(group, option).width > 0)
			return option;
	return 0;
}

static int MovePadSettingOption(int group, int option, MobilePadAction_t action)
{
	int count;
	Choices(group, &count);
	if(group == VOICES && (action == PAD_MOVE_LEFT || action == PAD_MOVE_RIGHT))
	{
		int step = action == PAD_MOVE_LEFT ? -1 : 1;
		for(int next = option + step; (unsigned)next < (unsigned)count; next += step)
			if(PadSettingCell(group, next).width > 0)
				return next;
		return option;
	}
	MobileViewport_t cells[MAX_VOICES];
	for(int i = 0; i < count; ++i)
		cells[i] = PadSettingCell(group, i);
	return MobilePad_NextRect(cells, count, option, action);
}

static void PadTransfer(MobilePadAction_t action)
{
	if(gController.restore)
	{
		if(action == PAD_CONFIRM || action == PAD_BACK)
			QueueSubpageClick(action == PAD_CONFIRM ? CONTROLLER_RESTORE_YES : CONTROLLER_RESTORE_NO);
		return;
	}
	int index = -1;
	int focus = gPadSettings.transfer;
	if(!focus && !gController.page && action == PAD_CONFIRM)
	{
		TransferPage_t page;
		SaveTransferPage_Describe(&page);
		focus = page.importAction;
	}
	MobileViewport_t cells[BGI_COUNTOF(gTransferHits)];
	for(int i = 0; i < gTransferHitCount; ++i)
	{
		cells[i] = gTransferHits[i].box;
		if(gTransferHits[i].action == focus)
			index = i;
	}
	if((action == PAD_RESTORE_DEFAULTS || (action == PAD_TITLE && gController.page == CONTROLLER_HOME)) &&
		gController.page && !gController.restore)
		ControllerRestorePrompt(1);
	else if(action == PAD_BACK)
	{
		gPadSettings.transfer = 0;
		if(gController.page)
			QueueSubpageClick(CONTROLLER_BACK);
		else
		{
			TransferPage_t page;
			SaveTransferPage_Describe(&page);
			if(page.footerCount)
				QueueSubpageClick(page.footer[0].action);
			else
				SettingsPanel_TransferBack();
		}
	}
	else if(action == PAD_CONFIRM && index >= 0)
	{
		int target = gTransferHits[index].action;
		if(!gController.page)
			gPadSettings.transfer = 0;
		QueueSubpageClick(target);
	}
	else if(action == PAD_CONFIRM || (action >= PAD_MOVE_UP && action <= PAD_MOVE_RIGHT))
	{
		index = MobilePad_NextRect(cells, gTransferHitCount, index, action);
		gPadSettings.transfer = index >= 0 ? gTransferHits[index].action : 0;
		if((action == PAD_MOVE_UP || action == PAD_MOVE_DOWN) &&
			(gPadSettings.transfer == CONTROLLER_VIBRATION_ON || gPadSettings.transfer == CONTROLLER_VIBRATION_OFF))
			gPadSettings.transfer = CONTROLLER_VIBRATION_ON + (gDraft.controllerVibrationOff != 0);
	}
}

int SettingsPanel_Pad(MobilePadAction_t action)
{
	gConfigMomentum.active = 0;
	if(!PortraitPanel_Active(gPanel))
		return 0;
	if(!Panel_Allowed() || gConfigClosing || gLastOpacity < 256 ||
		gFooterActivation || gSubpageClicked || gSubpageFade.source.pixels || gConfigPointer.mode != CONFIG_IDLE)
		return 1;
	if(gSettingsPrompt)
	{
		if(action == PAD_CONFIRM || action == PAD_BACK)
			QueueConfigPrompt(action == PAD_CONFIRM ? 1 : 2);
	}
	else if(SubpageActive())
		PadTransfer(action);
	else if(action == PAD_BACK && gPadSettings.editing)
		gPadSettings.editing = 0;
	else if(!gPadSettings.editing && (action == PAD_DOCK || action == PAD_BACK || action == PAD_TITLE))
	{
		gFooterActivation = action == PAD_DOCK ? 1 : action == PAD_BACK ? 2 : 3;
		gFooterActivationTime = GetTicks();
	}
	else if(gPadSettings.footer)
	{
		if(action == PAD_MOVE_UP)
			gPadSettings.footer = 0;
		else if(action == PAD_MOVE_DOWN)
			gPadSettings.scrollUntil = GetTicks() + 240;
		else if(action == PAD_MOVE_LEFT || action == PAD_MOVE_RIGHT)
		{
			int option = MovePadSettingOption(FOOTER, gPadSettings.footer - 1, action);
			if(option >= 0)
				gPadSettings.footer = option + 1;
		}
		else if(action == PAD_CONFIRM)
		{
			gFooterActivation = gPadSettings.footer;
			gFooterActivationTime = GetTicks();
		}
	}
	else if(!gPadSettings.group && (action == PAD_CONFIRM || (action >= PAD_MOVE_UP && action <= PAD_MOVE_RIGHT)))
	{
		gPadSettings.group = PadAdjacentSetting(0, 1, 0);
		RevealPadSetting();
	}
	else if(gPadSettings.group)
	{
		int group = gPadSettings.group, count;
		int meter = SliderCount(group);
		if(action == PAD_CONFIRM)
		{
			if(!gPadSettings.editing && group >= CUSTOMIZE_LAYOUT)
				SetOption(group, 0);
			else if(!gPadSettings.editing)
			{
				gPadSettings.option = PadFirstSettingOption(group);
				gPadSettings.editing = 1;
				RevealPadSetting();
			}
			else
			{
				Choices(group, &count);
				SetOption(group, (unsigned char)OriginalOption(group, gPadSettings.option, count));
			}
		}
		else if(action >= PAD_MOVE_UP && action <= PAD_NEXT_PAGE)
		{
			int vertical = action == PAD_MOVE_UP || action == PAD_MOVE_DOWN;
			int jump = action == PAD_PREVIOUS_PAGE || action == PAD_NEXT_PAGE;
			int reverse = action == PAD_MOVE_UP || action == PAD_PREVIOUS_PAGE;
			int option = gPadSettings.option;
			if(!jump && !vertical && !gPadSettings.editing && group < CUSTOMIZE_LAYOUT)
			{
				gPadSettings.option = option = PadFirstSettingOption(group);
				gPadSettings.editing = 1;
			}
			if(gPadSettings.editing && (group == VOICES || (!vertical && !jump)))
			{
				if(!jump)
					option = MovePadSettingOption(group, option, action);
				if(option >= 0 && option != gPadSettings.option)
				{
					if(meter)
					{
						RecordSliderTrail(group, gPadSettings.option, option);
						TouchFeedback_Haptic(TOUCH_HAPTIC_STEP);
					}
					gPadSettings.option = option;
					RevealPadSetting();
				}
			}
			else if(vertical || jump)
			{
				int next = PadAdjacentSetting(group, reverse ? -1 : 1, jump);
				if(action == PAD_MOVE_DOWN && group == next)
					gPadSettings.footer = 1;
				gPadSettings.group = next;
				gPadSettings.editing = 0;
				RevealPadSetting();
			}
		}
	}
	if(!gPadSettings.editing || gSliderTrail.group != gPadSettings.group)
		gSliderTrail.count = 0;
	RedrawPadSettings();
	return 1;
}

void SettingsPanel_Tap(uint32_t serial, int x, int y)
{
	if(gConfigMomentumScope == serial && MobileScroll_Stop(&gConfigMomentum))
	{
		gPointerRepaint = 1;
		Present_RequestFull();
		return;
	}
	if(gSubpageFade.source.pixels || gSubpageClicked || serial != gIdentity || !gPaintedContent || gDrawnScroll != gScroll ||
		(unsigned)x >= 65536 || (unsigned)y >= 65536 || !SettingsPanel_InPortrait() ||
		!PortraitPanel_Active(gPanel) || !Panel_Allowed())
		return;
	SettingsPanel_ClearPadFocus();
	if(gSettingsPrompt)
	{
		QueueConfigPrompt(ConfigPromptButtonAt(x, y));
		return;
	}
	x = x * WIDTH / 65536;
	y = y * gSheet.h / 65536;
	if(ConfigLogoHit(x, y))
		return;
	if(SubpageActive())
	{
		QueueSubpageClick(TransferHit(x, y));
		return;
	}
	for(int i = 0; i < 3; ++i)
		if(Contains(FooterCell(i), x, y))
		{
			Decide(FOOTER, i);
			return;
		}
	y -= gListTop;
	if(y < gTop + 3 - gListTop || y >= gBodyHeight)
		return;
	y += gScroll;
	int group = ConfigEntryAt(&gPortraitList, PLAYBACK_SECTION, y);
	if(group >= CUSTOMIZE_LAYOUT)
		SetOption(group, 0);
	else if(group)
		TapPortraitRow(group, x);
	else if(y >= gVoiceY && y < gPortraitList.heading[READING_SECTION])
		for(int i = 0; i < (int)gPanel->groups[VOICES].count; ++i)
			if(Contains(VoiceCell(i), x, y))
			{
				Decide(VOICES, i);
				return;
			}
}

static int SliderAt(int x, int y, MobileViewport_t* track)
{
	MobileViewport_t list = PadSettingsList();
	if(!Contains(list, x, y) || ConfigLogoHit(x, y))
		return 0;
	int group = 0;
	if(SettingsPanel_InPortrait())
		group = ConfigEntryAt(&gPortraitList, PLAYBACK_SECTION, y - gListTop + gScroll);
	else
	{
		int nativeY = y + gLandscapeScroll;
		if(nativeY >= LAND_PLAYBACK_FIRST && nativeY < LAND_AUDIO_HEADING_Y)
			group = 1 + (nativeY - LAND_PLAYBACK_FIRST) / LAND_ROW;
		else if(nativeY >= LAND_AUDIO_FIRST && nativeY < LAND_AUDIO_ALLOW_Y)
			group = 9 + (nativeY - LAND_AUDIO_FIRST) / LAND_ROW;
		else
			group = ConfigEntryAt(&gLandscapeList, READING_SECTION, nativeY - LAND_LIST_TOP - LAND_NATIVE_HEIGHT);
	}
	int count = SliderCount(group);
	if(!count)
		return 0;
	*track = SliderScreenTrack(group, count);
	return Contains(*track, x, y) ? group : 0;
}

static void RecordSliderTrail(int group, int previous, int option)
{
	if(gSliderTrail.group != group)
	{
		gSliderTrail.group = group;
		gSliderTrail.count = 0;
	}
	uint32_t now = GetTicks();
	int distance = abs(option - previous), direction = option > previous ? 1 : -1;
	int steps = BGI_MIN(distance, SLIDER_TRAIL_STEPS);
	int keep = BGI_MIN(gSliderTrail.count, SLIDER_TRAIL_STEPS - steps);
	memmove(gSliderTrail.trail + steps, gSliderTrail.trail, (size_t)keep * sizeof gSliderTrail.trail[0]);
	for(int i = 0; i < steps; ++i)
		gSliderTrail.trail[i] = (SliderTrail_t){now - i * 24u, option - (i + 1) * direction};
	gSliderTrail.count = steps + keep;
	gSliderTrail.next = now + 16;
}

static int SliderPressOption(int x)
{
	int group = gConfigPointer.group, count = SliderCount(group);
	if(SettingsPanel_InPortrait() || MobileSlider(group))
		return StepAt(gConfigPointer.track, count, x);
	MobileViewport_t previous = PadNativeSettingCell(group, 0);
	for(int option = 1; option < count; ++option)
	{
		MobileViewport_t current = PadNativeSettingCell(group, option);
		int boundary = (previous.x + previous.width / 2 + current.x + current.width / 2) / 2;
		if(x < boundary)
			return option - 1;
		previous = current;
	}
	return count - 1;
}

static void StartSliderPress(int x, int y)
{
	gSliderTrail.count = 0;
	gConfigPointer.group = SliderAt(x, y, &gConfigPointer.track);
	if(!gConfigPointer.group)
		return;
	/* A press on the track owns the gesture until release or cancellation. */
	gConfigPointer.mode = CONFIG_SLIDING;
	gWheelMuteUntil = 0;
	gConfigPointer.option = SliderPressOption(x);
}

static void UpdateSliderPress(int x, int finish)
{
	int group = gConfigPointer.group, option = SliderPressOption(x);
	int previous = gConfigPointer.option;
	if(option != previous)
	{
		gConfigPointer.sliderHaptic = 1;
		TouchFeedback_Haptic(TOUCH_HAPTIC_STEP);
		if(!finish)
			RecordSliderTrail(group, previous, option);
	}
	gConfigPointer.option = option;
	if(!MobileSlider(group))
	{
		gPendingSliderGroup = group;
		gPendingSliderOption = option;
	}
	else if(finish)
		SetOption(group, (unsigned char)option);
}

static int ScrollbarDragShift(int y, int lastY, int height, int content)
{
	int thumb = height * height / content;
	int travel = BGI_MAX(1, height - thumb);
	int overflow = content - height;
	return (int)((int64_t)lastY * overflow / travel - (int64_t)y * overflow / travel);
}

static int LandscapeSettingsPointer(uint32_t serial, int phase, int x, int y)
{
	if(SettingsPanel_InPortrait() || serial != LandscapeListIdentity() || !PortraitPanel_Active(gPanel))
		return 0;
	if(gFooterActivation)
		return 1;
	int py = y * 960 / 65536;
	int pixelX = x * gLandscapeSheet.w / 65536;
	int px = LandscapeNativeX(pixelX, py);
	int listBottom = LandscapeListBottom();
	int footer = py >= listBottom ? SettingsFooterAt(px, py, 1, phase != CONFIG_POINTER_HOVER) + 1 : 0;
	int trackTop = LAND_LIST_TOP + LAND_LOGO_CLEARANCE;
	int trackHeight = listBottom - trackTop;
	int trackContent = LAND_NATIVE_HEIGHT + gLandscapeRows.h - LAND_LOGO_CLEARANCE;
	if(phase == CONFIG_POINTER_HOVER)
		gFooterHover = footer;
	if(phase == CONFIG_POINTER_DOWN)
	{
		memset(&gConfigPointer, 0, sizeof gConfigPointer);
		gConfigPointer.mode = CONFIG_PRESSED;
		gConfigPointer.footer = footer;
		gConfigPointer.footerInside = footer != 0;
		gConfigPointer.downAt = GetTicks();
		gFooterHover = 0;
		gConfigPointer.x = pixelX;
		gConfigPointer.y = gConfigPointer.lastY = py;
		int scrollbar = LandscapeScrollTrackX();
		if(pixelX >= scrollbar - 3 && pixelX < scrollbar + 11 && trackContent > trackHeight &&
			py >= trackTop && py < listBottom)
			gConfigPointer.mode = CONFIG_SCROLLBAR;
		else
		{
			StartSliderPress(pixelX, py);
		}
	}
	else if(phase == CONFIG_POINTER_MOVE && gConfigPointer.mode != CONFIG_IDLE)
	{
		if(gConfigPointer.footer)
		{
			gConfigPointer.footerInside &= footer == gConfigPointer.footer &&
				abs(pixelX - gConfigPointer.x) < 12 && abs(py - gConfigPointer.y) < 12;
			if(!gConfigPointer.footerInside)
				gFooterHover = 0;
		}
		int dy = py - gConfigPointer.y, dx = pixelX - gConfigPointer.x;
		if(gConfigPointer.mode == CONFIG_PRESSED && gConfigPointer.y >= LAND_CLIP_TOP &&
			gConfigPointer.y < listBottom && abs(dy) >= 12 && abs(dy) > abs(dx))
			gConfigPointer.mode = CONFIG_SCROLLING;
		if(gConfigPointer.mode == CONFIG_SLIDING)
			UpdateSliderPress(pixelX, 0);
		if(gConfigPointer.mode == CONFIG_SCROLLING || gConfigPointer.mode == CONFIG_SCROLLBAR)
		{
			int shift = gConfigPointer.mode == CONFIG_SCROLLBAR ?
				ScrollbarDragShift(py, gConfigPointer.lastY, trackHeight, trackContent) :
				py - gConfigPointer.lastY;
			MobileScroll_Drag(&gConfigMomentum, shift, GetTicks());
			LandscapeScrollPixels(shift);
		}
		gConfigPointer.lastY = py;
	}
	else if(phase == CONFIG_POINTER_UP || phase == CONFIG_POINTER_CANCEL)
	{
		if(phase == CONFIG_POINTER_UP && (gConfigPointer.mode == CONFIG_SCROLLING || gConfigPointer.mode == CONFIG_SCROLLBAR))
			MobileScroll_Release(&gConfigMomentum, GetTicks(), listBottom - LAND_LIST_TOP);
		int activate = phase == CONFIG_POINTER_UP && gConfigPointer.mode == CONFIG_PRESSED &&
			abs(pixelX - gConfigPointer.x) < 12 && abs(py - gConfigPointer.y) < 12;
		if(phase == CONFIG_POINTER_UP && gConfigPointer.mode == CONFIG_SLIDING)
			UpdateSliderPress(pixelX, 1);
		if(phase == CONFIG_POINTER_CANCEL)
			gPendingSliderGroup = 0;
		int click = activate && gConfigPointer.footerInside && footer == gConfigPointer.footer ? footer : 0;
		if(gConfigPointer.footer)
			activate = 0;
		memset(&gConfigPointer, 0, sizeof gConfigPointer);
		gSliderTrail.count = 0;
		gFooterHover = 0;
		if(click)
		{
			gFooterActivation = click;
			gFooterActivationTime = GetTicks();
		}
		else if(activate)
			SettingsPanel_OrientationTap(serial, x, y);
	}
	ButtonPanel_t* p = gPanel;
	if(PortraitPanel_Active(p))
	{
		int focus = -1;
		if(!footer && !ConfigLogoHit(pixelX, py) && (phase == CONFIG_POINTER_HOVER ||
			(gConfigPointer.mode == CONFIG_PRESSED && !gConfigPointer.group)))
			focus = LandscapeNativeHit(px, py, NULL);
		PANEL_VT(p)->setFocus(p, focus, 0);
	}
	Present_RequestFull();
	return 1;
}

/* The common gesture handler runs on the engine thread. The initial press
 * on a slider or scrollbar determines what the drag controls. */
int SettingsPanel_Pointer(uint32_t serial, int phase, int x, int y)
{
	if(phase == CONFIG_POINTER_DOWN || phase == CONFIG_POINTER_CLICK)
	{
		int stopping = gConfigMomentumScope == serial && MobileScroll_Stop(&gConfigMomentum);
		MobileScroll_Begin(&gConfigMomentum, GetTicks());
		gConfigMomentumScope = serial;
		if(stopping)
		{
			memset(&gConfigPointer, 0, sizeof gConfigPointer);
			gFooterHover = 0;
			gPointerRepaint = 1;
			Present_RequestFull();
			return 1;
		}
	}
	else if(phase == CONFIG_POINTER_CANCEL && gConfigMomentumScope == serial)
		MobileScroll_Stop(&gConfigMomentum);
	if((gSubpageFade.source.pixels || gSubpageClicked) && (serial == gIdentity ||
		(PortraitPanel_IsOrientation(serial) && (serial & 0x001fffffu) == gOrientationSerial)))
		return 1;
	if(phase == CONFIG_POINTER_DOWN && (serial == gIdentity || serial == LandscapeListIdentity() ||
		(PortraitPanel_IsOrientation(serial) && (serial & LANDSCAPE_SAVE_TRANSFER))))
		SettingsPanel_ClearPadFocus();
	if(gSettingsPrompt && (serial == gIdentity || serial == LandscapeListIdentity()))
	{
		int button = (unsigned)x < 65536 && (unsigned)y < 65536 ? ConfigPromptButtonAt(x, y) : 0;
		if(phase == CONFIG_POINTER_DOWN)
		{
			gSettingsPromptPressed = button;
			gSettingsPromptDownAt = GetTicks();
			gSettingsPromptHold = 0;
			RepaintConfigPrompt();
		}
		else if(phase == CONFIG_POINTER_MOVE && button != gSettingsPromptPressed)
		{
			gSettingsPromptPressed = 0;
			RepaintConfigPrompt();
		}
		else if(phase == CONFIG_POINTER_UP || phase == CONFIG_POINTER_CANCEL)
		{
			int chosen = phase == CONFIG_POINTER_UP && button == gSettingsPromptPressed && !gSettingsPromptHold ? button : 0;
			gSettingsPromptPressed = 0;
			RepaintConfigPrompt();
			QueueConfigPrompt(chosen);
		}
		return 1;
	}
	int landscapeTransfer = !SettingsPanel_InPortrait() && PortraitPanel_IsOrientation(serial) &&
		(serial & LANDSCAPE_SAVE_TRANSFER) && (serial & 0x001fffffu) == gOrientationSerial;
	int portraitTransfer = SettingsPanel_InPortrait() && serial == gIdentity;
	if(SubpageActive() && (portraitTransfer || landscapeTransfer) && PortraitPanel_Active(gPanel))
	{
		int px = x * (landscapeTransfer ? gTransferLandscapeScreen.w : WIDTH) / 65536;
		int py = y * (landscapeTransfer ? 960 : gSheet.h) / 65536;
		int hit = TransferHit(px, py);
		int previous = gTransferHighlight;
		if(phase == CONFIG_POINTER_DOWN)
		{
			gTransferPressed = hit;
			gTransferDownAt = GetTicks();
			gTransferHighlight = 0;
		}
		if(phase == CONFIG_POINTER_MOVE && hit != gTransferPressed)
			gTransferPressed = 0;
		if(phase == CONFIG_POINTER_UP)
		{
			if(hit && gTransferPressed == hit)
				QueueSubpageClick(hit);
			gTransferHitCount = 0;
		}
		if(phase == CONFIG_POINTER_UP || phase == CONFIG_POINTER_CANCEL || phase == CONFIG_POINTER_HOVER)
			gTransferPressed = 0;
		if(phase == CONFIG_POINTER_HOVER)
			gTransferHighlight = hit;
		else if(!gTransferPressed || hit != gTransferPressed)
			gTransferHighlight = 0;
		gTransferHover = hit;
		if(phase == CONFIG_POINTER_UP || previous != gTransferHighlight)
			TransferRepaint();
		return 1;
	}
	if(LandscapeSettingsPointer(serial, phase, x, y))
		return 1;
	if(serial != gIdentity || !gPaintedContent || !SettingsPanel_InPortrait() ||
		!PortraitPanel_Active(gPanel))
		return 0;
	if(gFooterActivation)
		return 1;
	int px = BGI_MAX(-65536, BGI_MIN(131072, x)) * WIDTH / 65536;
	int py = BGI_MAX(-65536, BGI_MIN(131072, y)) * gSheet.h / 65536;
	if(phase == CONFIG_POINTER_HOVER)
	{
		gFooterHover = 0;
		for(int i = 0; i < 3; ++i)
			if(Contains(FooterCell(i), px, py))
				gFooterHover = i + 1;
		gPointerRepaint = 1;
		Present_RequestFull();
		return 1;
	}
	if(phase == CONFIG_POINTER_DOWN)
	{
		memset(&gConfigPointer, 0, sizeof gConfigPointer);
		gConfigPointer.mode = CONFIG_PRESSED;
		gConfigPointer.downAt = GetTicks();
		gFooterHover = 0;
		gConfigPointer.x = px;
		gConfigPointer.y = gConfigPointer.lastY = py;
		gConfigPointer.footer = py >= gListTop + gBodyHeight ? SettingsFooterAt(px, py, 0, 1) + 1 : 0;
		gConfigPointer.footerInside = gConfigPointer.footer != 0;
		if(py >= gTop + 3 && py < gListTop + gBodyHeight)
		{
			if(gContent.h > gBodyHeight &&
				px >= PORTRAIT_SCROLLBAR_X - 7 && px < PORTRAIT_SCROLLBAR_X + 11)
				gConfigPointer.mode = CONFIG_SCROLLBAR;
			else
			{
				StartSliderPress(px, py);
			}
		}
	}
	else if(gConfigPointer.mode == CONFIG_IDLE)
		return 0;
	if(gConfigPointer.footer)
	{
		int option = gConfigPointer.footer;
		gConfigPointer.footerInside &= SettingsFooterAt(px, py, 0, 1) + 1 == option &&
			abs(px - gConfigPointer.x) < 12 && abs(py - gConfigPointer.y) < 12;
		int activate = phase == CONFIG_POINTER_UP && gConfigPointer.footerInside;
		if(!gConfigPointer.footerInside || phase == CONFIG_POINTER_UP || phase == CONFIG_POINTER_CANCEL)
			gFooterHover = 0;
		if(phase == CONFIG_POINTER_UP || phase == CONFIG_POINTER_CANCEL)
			memset(&gConfigPointer, 0, sizeof gConfigPointer);
		if(activate)
		{
			gFooterActivation = option;
			gFooterActivationTime = GetTicks();
		}
		gPointerRepaint = 1;
		Present_RequestFull();
		return 1;
	}
	if(phase == CONFIG_POINTER_MOVE)
	{
		int dx = abs(px - gConfigPointer.x), dy = abs(py - gConfigPointer.y);
		if(gConfigPointer.mode == CONFIG_PRESSED)
		{
			if(dy >= 12 && dy > dx)
				gConfigPointer.mode = CONFIG_SCROLLING;
			else if(dx >= 12 && dx >= dy)
				gConfigPointer.mode = CONFIG_IGNORED;
		}
		if(gConfigPointer.mode == CONFIG_SCROLLING || gConfigPointer.mode == CONFIG_SCROLLBAR)
		{
			int shift = gConfigPointer.mode == CONFIG_SCROLLBAR ?
				ScrollbarDragShift(py, gConfigPointer.lastY, gBodyHeight, gContent.h) :
				py - gConfigPointer.lastY;
			MobileScroll_Drag(&gConfigMomentum, shift, GetTicks());
			ScrollPixels(shift);
			gConfigPointer.lastY = py;
		}
	}
	if(gConfigPointer.mode == CONFIG_SLIDING && (phase == CONFIG_POINTER_MOVE || phase == CONFIG_POINTER_UP))
		UpdateSliderPress(px, phase == CONFIG_POINTER_UP);
	else if(phase == CONFIG_POINTER_UP && gConfigPointer.mode == CONFIG_PRESSED &&
		abs(px - gConfigPointer.x) < 12 && abs(py - gConfigPointer.y) < 12)
		SettingsPanel_Tap(serial, x, y);
	if(phase == CONFIG_POINTER_UP || phase == CONFIG_POINTER_CANCEL)
	{
		if(phase == CONFIG_POINTER_UP && (gConfigPointer.mode == CONFIG_SCROLLING || gConfigPointer.mode == CONFIG_SCROLLBAR))
			MobileScroll_Release(&gConfigMomentum, GetTicks(), gBodyHeight);
		memset(&gConfigPointer, 0, sizeof gConfigPointer);
		gSliderTrail.count = 0;
	}
	if(phase == CONFIG_POINTER_CANCEL)
		gPendingSliderGroup = 0;
	gPointerRepaint = 1;
	Present_RequestFull();
	return 1;
}
