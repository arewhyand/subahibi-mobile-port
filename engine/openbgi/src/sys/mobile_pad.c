/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/mobile_pad.h"
#include "bgi/display.h"
#include "bgi/gfx/reading.h"
#include "bgi/gfx/hud_layout.h"
#include "bgi/os.h"
#include <ctype.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

enum { PAD_DEVICES = 8, FIRST_REPEAT = 260, DOCK_REPEAT = 125, STICK_PRESS = 18022, STICK_RELEASE = 14745,
	TRIGGER_PRESS = 22937, TRIGGER_RELEASE = 18022, RECOVERY_HOLD = 700,
	BIND_COUNT = PAD_SKIP - PAD_CONFIRM + 1, SAVED_UNBOUND = UINT8_MAX };

typedef struct PadDevice
{
	int connected, id, stick[2], trigger[2];
	uint32_t buttons;
	char name[96];
} PadDevice_t;

typedef struct PadPrefs
{
	uint8_t magic[4], buttons[BIND_COUNT], family;
} PadPrefs_t;

static const PadPrefs_t kDefaults = {
	{'P', 'A', 'D', 1}, {PAD_SOUTH, PAD_EAST, PAD_WEST, PAD_NORTH, PAD_MENU, PAD_R2},
	PAD_FAMILY_AUTO
};

static const MobilePadAction_t kUnboundActions[PAD_BUTTONS] = {
	[PAD_UP] = PAD_MOVE_UP, [PAD_DOWN] = PAD_MOVE_DOWN, [PAD_LEFT] = PAD_MOVE_LEFT,
	[PAD_RIGHT] = PAD_MOVE_RIGHT, [PAD_L1] = PAD_PREVIOUS_PAGE, [PAD_R1] = PAD_NEXT_PAGE
};

static PadPrefs_t gPrefs;
static PadDevice_t gDevices[PAD_DEVICES];
static PadDevice_t* gActive;
static uint32_t gScope, gHeld;
static int gSkipHeld, gConfirmHeld;
static MobilePadAction_t gRepeat;
static int gRepeatButton = -1;
static uint32_t gRepeatStart, gRepeatAt;
static MobilePadRecoveryMode_t gRecovery;
static uint32_t gRecoveryStarted;
static struct
{
	PadDevice_t* device;
	MobilePadAction_t action;
	MobilePadCaptureState_t state;
	int button, blocked;
	uint32_t pressedAt;
} gCapture;

static PadDevice_t* FindDevice(int id)
{
	for(int i = 0; i < PAD_DEVICES; ++i)
		if(gDevices[i].connected && gDevices[i].id == id)
			return &gDevices[i];
	return NULL;
}

void MobilePad_CancelPending(void)
{
	if(gHeld)
		Present_RequestFull();
	gConfirmHeld = 0;
	if(gSkipHeld)
	{
		gSkipHeld = 0;
		MobilePad_Dispatch(gScope, PAD_SKIP, 0);
	}
	gHeld = 0;
	gRepeat = PAD_NO_ACTION;
	gRepeatButton = -1;
}

static PadDevice_t* PreferredDevice(void)
{
	if(gActive)
		return gActive;
	for(int i = 0; i < PAD_DEVICES; ++i)
		if(gDevices[i].connected)
			return &gDevices[i];
	return NULL;
}

static const PadPrefs_t* CurrentPrefs(void)
{
	return gPrefs.magic[0] ? &gPrefs : &kDefaults;
}

static int CanRemap(MobilePadAction_t action)
{
	return action >= PAD_CONFIRM && action <= PAD_SKIP;
}

static int IsEssential(MobilePadAction_t action)
{
	return action == PAD_CONFIRM || action == PAD_BACK || action == PAD_PAUSE;
}

int MobilePad_IsBindable(int button)
{
	return (unsigned)button < PAD_BUTTONS && (button < PAD_UP || button > PAD_RIGHT);
}

static int ValidBindings(const PadPrefs_t* prefs)
{
	uint32_t used = 0;
	for(int i = 0; i < BIND_COUNT; ++i)
	{
		int button = prefs->buttons[i];
		if(button == SAVED_UNBOUND)
		{
			if(IsEssential((MobilePadAction_t)(PAD_CONFIRM + i)))
				return 0;
			continue;
		}
		if(!MobilePad_IsBindable(button) || (used & (1u << button)))
			return 0;
		used |= 1u << button;
	}
	return 1;
}

void MobilePad_LoadPrefs(void)
{
	MobilePad_CancelPending();
	gCapture.state = PAD_CAPTURE_IDLE;
	gCapture.device = NULL;
	gRecovery = PAD_RECOVERY_NONE;
	gPrefs = kDefaults;
#if defined(__ANDROID__) || defined(__APPLE__)
	OsFile_t* file = OS_FileOpenRead("C:\\UserData\\mobile-controller-v1.dat");
	PadPrefs_t stored;
	int read = file && OS_FileSize(file) == sizeof stored &&
		OS_FileRead(file, &stored, sizeof stored) == sizeof stored;
	OS_FileClose(file);
	if(read && memcmp(stored.magic, kDefaults.magic, sizeof stored.magic) == 0)
	{
		if(ValidBindings(&stored))
			memcpy(gPrefs.buttons, stored.buttons, sizeof stored.buttons);
		if(stored.family <= PAD_FAMILY_GENERIC)
			gPrefs.family = stored.family;
	}
#endif
}

static MobilePadBindResult_t SavePrefs(const PadPrefs_t* prefs)
{
	if(!ValidBindings(prefs) || prefs->family > PAD_FAMILY_GENERIC)
		return PAD_BIND_INVALID;
	if(memcmp(CurrentPrefs(), prefs, sizeof *prefs) == 0)
		return PAD_BIND_OK;
#if defined(__ANDROID__) || defined(__APPLE__)
	if(!OS_FileWriteAtomic("C:\\UserData\\mobile-controller-v1.dat", prefs, sizeof *prefs))
		return PAD_BIND_IO_ERROR;
#endif
	MobilePad_CancelPending();
	gPrefs = *prefs;
	return PAD_BIND_OK;
}

int MobilePad_GetBinding(MobilePadAction_t action)
{
	if(!CanRemap(action))
		return PAD_UNBOUND;
	int button = CurrentPrefs()->buttons[action - PAD_CONFIRM];
	return button == SAVED_UNBOUND ? PAD_UNBOUND : button;
}

MobilePadBindResult_t MobilePad_Bind(MobilePadAction_t action, int button)
{
	if(!CanRemap(action) || (button != PAD_UNBOUND && !MobilePad_IsBindable(button)))
		return PAD_BIND_INVALID;
	PadPrefs_t draft = *CurrentPrefs();
	int index = action - PAD_CONFIRM, previous = draft.buttons[index];
	if(button != PAD_UNBOUND)
		for(int i = 0; i < BIND_COUNT; ++i)
			if(i != index && draft.buttons[i] == button)
			{
				draft.buttons[i] = previous;
				break;
			}
	draft.buttons[index] = button == PAD_UNBOUND ? SAVED_UNBOUND : (uint8_t)button;
	return SavePrefs(&draft);
}

MobilePadBindResult_t MobilePad_RestoreDefaults(void)
{
	return SavePrefs(&kDefaults);
}

MobilePadFamily_t MobilePad_GetFamily(void)
{
	return (MobilePadFamily_t)CurrentPrefs()->family;
}

MobilePadBindResult_t MobilePad_SetFamily(MobilePadFamily_t family)
{
	if((unsigned)family > PAD_FAMILY_GENERIC)
		return PAD_BIND_INVALID;
	PadPrefs_t draft = *CurrentPrefs();
	draft.family = (uint8_t)family;
	return SavePrefs(&draft);
}

static int NameContains(const char* name, const char* text)
{
	for(; *name; ++name)
	{
		const char* p = name;
		const char* q = text;
		while(*p && *q && tolower((unsigned char)*p) == *q)
		{
			++p;
			++q;
		}
		if(!*q)
			return 1;
	}
	return 0;
}

MobilePadFamily_t MobilePad_DetectedFamily(void)
{
	const PadDevice_t* device = gActive ? gActive : PreferredDevice();
	const char* name = device ? device->name : "";
	if(NameContains(name, "dualsense") || NameContains(name, "dualshock") ||
		NameContains(name, "playstation") || NameContains(name, "ps4") || NameContains(name, "ps5"))
		return PAD_FAMILY_PLAYSTATION;
	if(NameContains(name, "switch") || NameContains(name, "joy-con") || NameContains(name, "nintendo"))
		return PAD_FAMILY_NINTENDO;
	if(NameContains(name, "xbox") || NameContains(name, "xinput"))
		return PAD_FAMILY_XBOX;
	return PAD_FAMILY_GENERIC;
}

MobilePadFamily_t MobilePad_EffectiveFamily(void)
{
	MobilePadFamily_t configured = MobilePad_GetFamily();
	return configured == PAD_FAMILY_AUTO ? MobilePad_DetectedFamily() : configured;
}

const char* MobilePad_ButtonLabel(int button)
{
	static const char* const labels[][PAD_BUTTONS] = {
		[PAD_FAMILY_PLAYSTATION] = {"Cross", "Circle", "Square", "Triangle", "Share", "Options",
			"L1", "R1", "L3", "R3", "Up", "Down", "Left", "Right", "L2", "R2"},
		[PAD_FAMILY_XBOX] = {"A", "B", "X", "Y", "View", "Menu",
			"LB", "RB", "LS", "RS", "Up", "Down", "Left", "Right", "LT", "RT"},
		[PAD_FAMILY_NINTENDO] = {"B", "A", "Y", "X", "Minus", "Plus",
			"L", "R", "L Stick", "R Stick", "Up", "Down", "Left", "Right", "ZL", "ZR"},
		[PAD_FAMILY_GENERIC] = {"South", "East", "West", "North", "Back", "Start",
			"L1", "R1", "L3", "R3", "Up", "Down", "Left", "Right", "L2", "R2"}
	};
	return (unsigned)button < PAD_BUTTONS ? labels[MobilePad_EffectiveFamily()][button] : "Unassigned";
}

static uint32_t HeldCandidates(const PadDevice_t* device)
{
	enum { DIRECTIONS = (1u << PAD_UP) | (1u << PAD_DOWN) | (1u << PAD_LEFT) | (1u << PAD_RIGHT) };
	return device->buttons & ~DIRECTIONS;
}

int MobilePad_BeginCapture(MobilePadAction_t action)
{
	PadDevice_t* device = PreferredDevice();
	if(!CanRemap(action) || !device || gCapture.state == PAD_CAPTURE_ACTIVE)
		return 0;
	MobilePad_CancelPending();
	gCapture.device = device;
	gCapture.action = action;
	gCapture.state = PAD_CAPTURE_ACTIVE;
	gCapture.button = PAD_UNBOUND;
	gCapture.blocked = HeldCandidates(device) != 0;
	return 1;
}

MobilePadCaptureState_t MobilePad_CaptureState(void)
{
	return gCapture.state;
}

MobilePadCaptureState_t MobilePad_TakeCaptureResult(void)
{
	MobilePadCaptureState_t result = gCapture.state;
	if(result != PAD_CAPTURE_ACTIVE)
		gCapture.state = PAD_CAPTURE_IDLE;
	return result;
}

static void EndCapture(MobilePadCaptureState_t result)
{
	gCapture.device = NULL;
	gCapture.state = result;
}

void MobilePad_CancelCapture(void)
{
	if(gCapture.state == PAD_CAPTURE_ACTIVE)
		EndCapture(PAD_CAPTURE_CANCELLED);
}

void MobilePad_SetRecoveryMode(MobilePadRecoveryMode_t mode)
{
	if((unsigned)mode > PAD_RECOVERY_RESTORE || mode == gRecovery)
		return;
	MobilePad_CancelCapture();
	MobilePad_CancelPending();
	gRecovery = mode;
}

static void CaptureButton(PadDevice_t* device, int button, int down)
{
	if(gCapture.device != device || !MobilePad_IsBindable(button))
		return;
	uint32_t held = HeldCandidates(device);
	if(gCapture.blocked)
	{
		if(!held)
			gCapture.blocked = 0;
		return;
	}
	if(down)
	{
		gActive = device;
		if(gCapture.button != PAD_UNBOUND)
		{
			gCapture.blocked = 1;
			gCapture.button = PAD_UNBOUND;
			return;
		}
		gCapture.button = button;
		gCapture.pressedAt = OS_TicksMs();
		return;
	}
	if(button != gCapture.button)
		return;
	int longPress = OS_TicksMs() - gCapture.pressedAt >= RECOVERY_HOLD;
	if(longPress && button == PAD_EAST)
	{
		EndCapture(PAD_CAPTURE_CANCELLED);
		return;
	}
	int clear = longPress && button == PAD_SOUTH;
	MobilePadBindResult_t result = MobilePad_Bind(gCapture.action, clear ? PAD_UNBOUND : button);
	EndCapture(result == PAD_BIND_OK ? (clear ? PAD_CAPTURE_CLEARED : PAD_CAPTURE_BOUND) :
		result == PAD_BIND_IO_ERROR ? PAD_CAPTURE_IO_ERROR : PAD_CAPTURE_REJECTED);
}

void MobilePad_Connect(int id, const char* name)
{
	if(FindDevice(id))
		return;
	for(int i = 0; i < PAD_DEVICES; ++i)
		if(!gDevices[i].connected)
		{
			gDevices[i] = (PadDevice_t){.connected = 1, .id = id};
			snprintf(gDevices[i].name, sizeof gDevices[i].name, "%s", name ? name : "");
			return;
		}
}

void MobilePad_Disconnect(int id)
{
	PadDevice_t* device = FindDevice(id);
	if(!device)
		return;
	if(gCapture.device == device)
		MobilePad_CancelCapture();
	if(device == gActive)
		MobilePad_Touch();
	device->connected = 0;
}

void MobilePad_SetScope(uint32_t scope)
{
	if(scope != gScope)
	{
		/* The native Save/Load script rebuilds its panel on each page.
		 * Crossing a page while browsing is still the same direction hold. */
		int browsingSlots = (gRepeat == PAD_MOVE_UP || gRepeat == PAD_MOVE_DOWN) &&
			PortraitPanel_IsSave(gScope) && PortraitPanel_IsSave(scope);
		if(!browsingSlots)
		{
			MobilePad_CancelCapture();
			MobilePad_CancelPending();
		}
		gScope = scope;
		Reading_PadDockScope(scope);
	}
}

void MobilePad_Touch(void)
{
	MobilePad_CancelCapture();
	if(gActive)
	{
		MobilePad_ClearFocus();
		gActive = NULL;
		Present_RequestFull();
	}
	MobilePad_CancelPending();
}

void MobilePad_Suspend(void)
{
	MobilePad_Touch();
	/* Hosts may stop forwarding releases as soon as their window resigns
	 * focus. Arm the next fresh input when the game becomes active again. */
	for(int i = 0; i < PAD_DEVICES; ++i)
	{
		gDevices[i].buttons = 0;
		memset(gDevices[i].stick, 0, sizeof gDevices[i].stick);
		memset(gDevices[i].trigger, 0, sizeof gDevices[i].trigger);
	}
}

const char* MobilePad_StoryHapticTarget(void)
{
	const PadDevice_t* device = PreferredDevice();
	return device ? device->name : NULL;
}

int MobilePad_IsActive(void)
{
	return gActive != NULL;
}

int MobilePad_ConfirmHeld(void)
{
	return gConfirmHeld;
}

int MobilePad_VibrationEnabled(void)
{
	return !Reading_GetPrefs().controllerVibrationOff;
}

static void ChooseDevice(PadDevice_t* device)
{
	if(gActive != device)
	{
		MobilePad_Touch();
		gActive = device;
		Present_RequestFull();
	}
}

static int Immediate(MobilePadAction_t action)
{
	return action >= PAD_MOVE_UP && action <= PAD_MOVE_RIGHT;
}

static void StartRepeat(int button, MobilePadAction_t action)
{
	if(gConfirmHeld)
		return;
	gRepeat = action;
	gRepeatButton = button;
	gRepeatStart = OS_TicksMs();
	gRepeatAt = gRepeatStart + FIRST_REPEAT;
	MobilePad_Dispatch(gScope, action, 1);
}

static MobilePadAction_t ActionForButton(int button)
{
	if(gRecovery == PAD_RECOVERY_RESTORE)
	{
		if(button == PAD_SOUTH)
			return PAD_CONFIRM;
		if(button == PAD_EAST)
			return PAD_BACK;
		return button >= PAD_UP && button <= PAD_RIGHT ? kUnboundActions[button] : PAD_NO_ACTION;
	}
	const uint8_t* bindings = CurrentPrefs()->buttons;
	for(int i = 0; i < BIND_COUNT; ++i)
		if(bindings[i] == button)
			return (MobilePadAction_t)(PAD_CONFIRM + i);
	return kUnboundActions[button];
}

int MobilePad_ActionHeld(MobilePadAction_t action)
{
	if(!gActive || action == PAD_NO_ACTION)
		return 0;
	if(gRepeatButton >= PAD_BUTTONS && gRepeat == action)
		return 1;
	for(int button = 0; button < PAD_BUTTONS; ++button)
		if((gHeld & (1u << button)) && ActionForButton(button) == action)
			return 1;
	return 0;
}

void MobilePad_Button(int id, int button, int down)
{
	PadDevice_t* device = FindDevice(id);
	if(!device || (unsigned)button >= PAD_BUTTONS)
		return;
	uint32_t bit = 1u << button;
	if(((device->buttons & bit) != 0) == (down != 0))
		return;
	if(down)
		device->buttons |= bit;
	else
		device->buttons &= ~bit;
	if(gCapture.state == PAD_CAPTURE_ACTIVE)
	{
		CaptureButton(device, button, down);
		return;
	}
	MobilePadAction_t action = ActionForButton(button);
	int restoreHold = gRecovery == PAD_RECOVERY_BINDINGS && button == PAD_RIGHT;
	if(down)
	{
		ChooseDevice(device);
		if(action == PAD_NO_ACTION || (gConfirmHeld && action != PAD_BACK))
			return;
		if(gConfirmHeld && action == PAD_BACK)
			MobilePad_CancelPending();
		gHeld |= bit;
		Present_RequestFull();
		if(restoreHold)
			gRecoveryStarted = OS_TicksMs();
		else if(action == PAD_CONFIRM)
		{
			gConfirmHeld = 1;
			gRepeat = PAD_NO_ACTION;
			gRepeatButton = -1;
			Present_RequestFull();
		}
		else if(Immediate(action))
			StartRepeat(button, action);
		else if(action == PAD_SKIP)
		{
			gSkipHeld = 1;
			MobilePad_Dispatch(gScope, action, 1);
		}
	}
	else if(device == gActive && (gHeld & bit))
	{
		gHeld &= ~bit;
		Present_RequestFull();
		if(gRepeatButton == button)
		{
			gRepeat = PAD_NO_ACTION;
			gRepeatButton = -1;
		}
		if(restoreHold)
			MobilePad_Dispatch(gScope,
				OS_TicksMs() - gRecoveryStarted >= RECOVERY_HOLD ? PAD_RESTORE_DEFAULTS : PAD_MOVE_RIGHT, 1);
		else if(action == PAD_SKIP)
		{
			gSkipHeld = 0;
			MobilePad_Dispatch(gScope, PAD_SKIP, 0);
		}
		else if(action == PAD_CONFIRM && gConfirmHeld)
		{
			gConfirmHeld = 0;
			MobilePad_Dispatch(gScope, action, 1);
			Present_RequestFull();
		}
		else if(!Immediate(action) && action != PAD_NO_ACTION && action != PAD_CONFIRM && !gConfirmHeld)
			MobilePad_Dispatch(gScope, action, 1);
	}
}

void MobilePad_Axis(int id, int axis, int value)
{
	PadDevice_t* device = FindDevice(id);
	if(!device)
		return;
	if(device == gActive && HudLayout_PadAxis(axis, value))
	{
		if(gRepeatButton == PAD_BUTTONS + axis)
		{
			gRepeat = PAD_NO_ACTION;
			gRepeatButton = -1;
			device->stick[axis] = 0;
		}
		return;
	}
	if(axis == PAD_LT || axis == PAD_RT)
	{
		int* down = &device->trigger[axis - PAD_LT];
		int next = *down ? value > TRIGGER_RELEASE : value >= TRIGGER_PRESS;
		if(next != *down)
		{
			*down = next;
			MobilePad_Button(id, axis == PAD_LT ? PAD_L2 : PAD_R2, next);
		}
	}
	else if(axis == PAD_LX || axis == PAD_LY)
	{
		int* held = &device->stick[axis];
		int next = value <= -STICK_PRESS ? -1 : value >= STICK_PRESS ? 1 :
			value <= -STICK_RELEASE && *held < 0 ? -1 : value >= STICK_RELEASE && *held > 0 ? 1 : 0;
		if(next == *held)
			return;
		int source = PAD_BUTTONS + axis;
		if(device == gActive && gRepeatButton == source)
		{
			gRepeat = PAD_NO_ACTION;
			gRepeatButton = -1;
		}
		*held = next;
		if(next && gCapture.state != PAD_CAPTURE_ACTIVE)
		{
			ChooseDevice(device);
			StartRepeat(source, axis == PAD_LX ? (next < 0 ? PAD_MOVE_LEFT : PAD_MOVE_RIGHT) :
				(next < 0 ? PAD_MOVE_UP : PAD_MOVE_DOWN));
		}
	}
}

void MobilePad_Tick(void)
{
	uint32_t now = OS_TicksMs();
	if(gConfirmHeld || gRepeat == PAD_NO_ACTION || (int32_t)(now - gRepeatAt) < 0)
		return;
	uint32_t elapsed = now - gRepeatStart;
	int interval = Reading_PadDockFocus() >= 0 ? DOCK_REPEAT : elapsed < 550 ? 140 : elapsed < 900 ? 75 : 35;
	if(HudLayout_PadAdjusting())
		interval = elapsed < 600 ? 65 : 35;
	else if(gRepeat == PAD_MOVE_UP || gRepeat == PAD_MOVE_DOWN)
		interval = BGI_MAX(80, interval);
	gRepeatAt = now + interval;
	MobilePad_Dispatch(gScope, gRepeat, 1);
}

int MobilePad_NextRect(const MobileViewport_t* items, int count, int focus, MobilePadAction_t direction)
{
	int next = focus, lowest = INT_MAX;
	if(focus < 0 || focus >= count || !items[focus].width)
	{
		for(int i = 0; i < count; ++i)
			if(items[i].width > 0 && items[i].height > 0)
				return i;
		return -1;
	}
	int horizontal = direction == PAD_MOVE_LEFT || direction == PAD_MOVE_RIGHT;
	int reverse = direction == PAD_MOVE_LEFT || direction == PAD_MOVE_UP;
	MobileViewport_t from = items[focus];
	for(int i = 0; i < count; ++i)
	{
		MobileViewport_t cell = items[i];
		if(i == focus || cell.width <= 0 || cell.height <= 0)
			continue;
		int deltaX = cell.x + cell.width / 2 - from.x - from.width / 2;
		int deltaY = cell.y + cell.height / 2 - from.y - from.height / 2;
		int forward = horizontal ? deltaX : deltaY;
		if(reverse)
			forward = -forward;
		if(forward <= 0)
			continue;
		int gap = horizontal ?
			BGI_MAX(cell.y - from.y - from.height, from.y - cell.y - cell.height) :
			BGI_MAX(cell.x - from.x - from.width, from.x - cell.x - cell.width);
		if(horizontal && gap >= 0)
			continue;
		int score = forward + 4 * BGI_MAX(0, gap) + abs(horizontal ? deltaY : deltaX) / 3;
		if(score < lowest)
		{
			lowest = score;
			next = i;
		}
	}
	return next;
}
