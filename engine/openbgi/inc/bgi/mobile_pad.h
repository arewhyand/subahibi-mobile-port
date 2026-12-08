/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BGI_MOBILE_PAD_H
#define BGI_MOBILE_PAD_H

#include "bgi/common.h"
#include "bgi/mobile_viewport.h"

enum MobilePadButton
{
	PAD_SOUTH, PAD_EAST, PAD_WEST, PAD_NORTH, PAD_SHARE, PAD_MENU, PAD_L1, PAD_R1,
	PAD_L3, PAD_R3, PAD_UP, PAD_DOWN, PAD_LEFT, PAD_RIGHT, PAD_L2, PAD_R2, PAD_BUTTONS
};

enum MobilePadAxis { PAD_LX, PAD_LY, PAD_RX, PAD_RY, PAD_LT, PAD_RT };

typedef enum MobilePadAction
{
	PAD_NO_ACTION, PAD_CONFIRM, PAD_BACK, PAD_TITLE, PAD_DOCK, PAD_PAUSE, PAD_SKIP,
	PAD_MOVE_UP, PAD_MOVE_DOWN, PAD_MOVE_LEFT, PAD_MOVE_RIGHT, PAD_PREVIOUS_PAGE, PAD_NEXT_PAGE,
	PAD_RESTORE_DEFAULTS
} MobilePadAction_t;

enum { PAD_UNBOUND = -1 };
typedef enum MobilePadBindResult
{
	PAD_BIND_OK, PAD_BIND_INVALID, PAD_BIND_IO_ERROR
} MobilePadBindResult_t;

typedef enum MobilePadCaptureState
{
	PAD_CAPTURE_IDLE, PAD_CAPTURE_ACTIVE, PAD_CAPTURE_BOUND, PAD_CAPTURE_CLEARED,
	PAD_CAPTURE_CANCELLED, PAD_CAPTURE_REJECTED, PAD_CAPTURE_IO_ERROR
} MobilePadCaptureState_t;

typedef enum MobilePadRecoveryMode
{
	PAD_RECOVERY_NONE, PAD_RECOVERY_BINDINGS, PAD_RECOVERY_RESTORE
} MobilePadRecoveryMode_t;

typedef enum MobilePadFamily
{
	PAD_FAMILY_AUTO, PAD_FAMILY_PLAYSTATION, PAD_FAMILY_XBOX, PAD_FAMILY_NINTENDO, PAD_FAMILY_GENERIC
} MobilePadFamily_t;

/* The host delivers all events on the engine thread. */
void MobilePad_Connect(int id, const char* name);
void MobilePad_Disconnect(int id);
void MobilePad_Button(int id, int button, int down);
void MobilePad_Axis(int id, int axis, int value);
void MobilePad_SetScope(uint32_t screen);
void MobilePad_CancelPending(void);
void MobilePad_Touch(void);
void MobilePad_Suspend(void);
void MobilePad_Tick(void);
/* NULL means no connected controller. The returned name may be empty. */
const char* MobilePad_StoryHapticTarget(void);
int MobilePad_IsActive(void);
int MobilePad_ConfirmHeld(void);
int MobilePad_ActionHeld(MobilePadAction_t action);
int MobilePad_VibrationEnabled(void);
int MobilePad_NextRect(const MobileViewport_t* items, int count, int focus, MobilePadAction_t direction);

/* Read once for the active save profile. Bindings become live only after
 * validation and persistence. Binding a button owned by another action
 * swaps their assignments. */
void MobilePad_LoadPrefs(void);
int MobilePad_IsBindable(int button);
int MobilePad_GetBinding(MobilePadAction_t action);
MobilePadBindResult_t MobilePad_Bind(MobilePadAction_t action, int button);
MobilePadBindResult_t MobilePad_RestoreDefaults(void);
MobilePadFamily_t MobilePad_GetFamily(void);
MobilePadFamily_t MobilePad_DetectedFamily(void);
MobilePadFamily_t MobilePad_EffectiveFamily(void);
MobilePadBindResult_t MobilePad_SetFamily(MobilePadFamily_t family);
const char* MobilePad_ButtonLabel(int button);

/* Capture locks to one controller. The terminal state remains available
 * until acknowledged, or until the next successful BeginCapture. */
int MobilePad_BeginCapture(MobilePadAction_t action);
MobilePadCaptureState_t MobilePad_CaptureState(void);
MobilePadCaptureState_t MobilePad_TakeCaptureResult(void);
void MobilePad_CancelCapture(void);
void MobilePad_SetRecoveryMode(MobilePadRecoveryMode_t mode);

/* Route the semantic action into the existing game or menu owner. */
void MobilePad_Dispatch(uint32_t scope, MobilePadAction_t action, int down);
void MobilePad_ClearFocus(void);

#endif
