/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BGI_SAVE_TRANSFER_H_
#define BGI_SAVE_TRANSFER_H_

/* The shared Config page asks the host for Files and private storage operations. */
enum
{
	SAVE_TRANSFER_LIST_SLOTS = 1, SAVE_TRANSFER_PICK_SLOT, SAVE_TRANSFER_PICK_PROGRESS,
	SAVE_TRANSFER_EXPORT_SLOT, SAVE_TRANSFER_EXPORT_PROGRESS, SAVE_TRANSFER_EXPORT_RECOVERY,
	SAVE_TRANSFER_ERASE, SAVE_TRANSFER_COMMIT_SLOT, SAVE_TRANSFER_COMMIT_PROGRESS,
	SAVE_TRANSFER_CANCEL_IMPORT, SAVE_TRANSFER_LIST_IMPORT_SLOTS, SAVE_TRANSFER_OVERWRITE_SLOT
};
int SaveTransferUI_TakeRequest(int* profile, int* slot);
/* Bit zero is the running profile. Bits 1–4 are FVHD EN, FVHD JP, Steam and patched Steam. */
void SaveTransferUI_Configure(unsigned profileMask, int activeProfile);
void SaveTransferUI_SetSlots(const int* slots, int count);
void SaveTransferUI_ImportReady(const char* name);
void SaveTransferUI_SlotImported(int slot);
/* NULL means the picker was cancelled. */
void SaveTransferUI_Finish(const char* status);
#ifdef __ANDROID__
/* Leave the engine loop before installing progress or clearing profiles. */
void Sdl_RequestSaveTransferQuit(void);
#endif

/* Paths are host-native. Supported profile IDs are fvhd-en, fvhd-ja, steam-en
 * and steam-full-en. A raw PC file still needs matching source content. */
int SaveTransfer_Validate(const char* source, const char* profile, const char* name);

/* Return 1 on import, -1 when the destination exists, or 0 on error.
 * The caller owns the profile directory and must serialize imports. */
int SaveTransfer_Import(const char* root, const char* profile, const char* source, const char* name);

/* A confirmed replacement requires an existing regular slot file. Return -1 when the slot must be reviewed again. */
int SaveTransfer_ImportSlot(const char* root, const char* profile, const char* source, const char* name, int slot, int replace);

/* Stage a numbered export for the system picker in a private directory. */
int SaveTransfer_ExportSlot(const char* root, const char* profile, const char* source,
	const char* name, const char* exportDirectory);

/* Game Setup only seeds a matching FVHD profile. The Windows FVHD GDB
 * format distinguishes its progress from Steam's flat database. */
int SaveTransfer_ImportIncludedFvhd(const char* root, const char* profile, const char* source, const char* name);

/* Keep a pre-import copy and atomically replace BGI.gdb with a validated
 * file. Stop the running game before invoking this operation. */
int SaveTransfer_ReplaceProgress(const char* root, const char* profile, const char* source);

#endif
