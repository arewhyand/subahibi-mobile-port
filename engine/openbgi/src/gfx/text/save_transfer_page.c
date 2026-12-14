/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/gfx/save_transfer_page.h"
#include "bgi/save_transfer.h"
#include "bgi/os.h"
#include "bgi/sysobj/database.h"
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

enum { SLOT_LIMIT = 1000, SLOTS_PER_PAGE = 6 };
enum { HOME = 1, PROFILES, SLOTS, IMPORT, ERASE_REVIEW, ERASE_CONFIRM, BUSY };
enum { GO_BACK = 100, CHOOSE_PROFILE, REVIEW_ERASE, CONFIRM_ERASE, SUBMIT_IMPORT, PREVIOUS_SLOTS, NEXT_SLOTS,
	SELECT_PROFILE = 200, SELECT_SLOT = 300 };
enum { REPLY_FINISHED = 1, REPLY_SLOTS, REPLY_IMPORT, REPLY_SLOT_IMPORTED };

static const TransferLabel_t profiles[] = {
	{"Current profile", "現在のプロファイル"},
	{"FVHD (English)", "FVHD 英語"},
	{"FVHD (Japanese)", "FVHD 日本語"},
	{"Steam (English)", "Steam 英語"},
	{"Steam (Full Content Patch)", "Steam フルコンテンツパッチ"},
};
static const TransferLabel_t back = {"Back", "戻る"};
enum { LOAD_NONE, LOAD_CLOSE_CONFIG, LOAD_REQUEST, LOAD_OPENING, LOAD_PICK, LOAD_WRITE, LOAD_RESULT };
enum { RETURN_NONE, RETURN_REQUEST, RETURN_OPENING };
static void Request(int action, int slot);
static atomic_uint gProfileInfo;
static atomic_uint gRequest;

static atomic_flag gReplyLock = ATOMIC_FLAG_INIT;
static struct
{
	int kind, count, slot;
	int slots[SLOT_LIMIT];
	char text[256];
} gReply;

static struct
{
	int view, action, profile, page, count;
	unsigned profileInfo;
	int slots[SLOT_LIMIT];
	char status[256], context[128], detail[196], slotLabels[SLOTS_PER_PAGE][12], slotJapanese[SLOTS_PER_PAGE][24];
	char importedEnglish[80], importedJapanese[96];
	int load, slotConflict, refreshSlot, requireActiveProfile;
	int returnToTransfers;
	uint32_t loadStarted;
} gTransfer;

int SaveTransferUI_TakeRequest(int* profile, int* slot)
{
	unsigned request = atomic_exchange(&gRequest, 0);
	if(request)
	{
		*profile = (int)((request >> 8) & 0xff);
		*slot = (int)(request >> 16);
	}
	return (int)(request & 0xff);
}

void SaveTransferUI_Configure(unsigned profileMask, int activeProfile)
{
	unsigned active = activeProfile >= 1 && activeProfile <= 4 ? (unsigned)activeProfile : 0;
	atomic_store(&gProfileInfo, ((profileMask & 31u) | 1u) | active << 8);
}

static void LockReply(void)
{
	while(atomic_flag_test_and_set(&gReplyLock))
		;
}

static void UnlockReply(void)
{
	atomic_flag_clear(&gReplyLock);
}

void SaveTransferUI_SetSlots(const int* slots, int count)
{
	LockReply();
	gReply.count = 0;
	for(int i = 0; slots && i < count && gReply.count < SLOT_LIMIT; ++i)
		if(slots[i] >= 0 && slots[i] < SLOT_LIMIT)
			gReply.slots[gReply.count++] = slots[i];
	gReply.kind = REPLY_SLOTS;
	UnlockReply();
}

static void ReplyText(int kind, const char* text)
{
	LockReply();
	snprintf(gReply.text, sizeof gReply.text, "%s", text ? text : "");
	gReply.kind = kind;
	UnlockReply();
}

void SaveTransferUI_ImportReady(const char* name) { ReplyText(REPLY_IMPORT, name); }
void SaveTransferUI_SlotImported(int slot)
{
	LockReply();
	gReply.slot = slot;
	gReply.kind = REPLY_SLOT_IMPORTED;
	UnlockReply();
}
void SaveTransferUI_Finish(const char* status) { ReplyText(REPLY_FINISHED, status); }

static void Request(int action, int slot)
{
	/* Snapshot pending read flags on the engine thread before the Files
	 * worker takes the request. Inactive profiles use the database on disk. */
	if(!gTransfer.profile && (action == SAVE_TRANSFER_EXPORT_SLOT || action == SAVE_TRANSFER_EXPORT_PROGRESS))
		GlobalDB_Save();
	gTransfer.action = action;
	gTransfer.view = BUSY;
	gTransfer.status[0] = 0;
	/* Keep the profile and destination tied to the same host action. */
	unsigned request = (unsigned)action | ((unsigned)gTransfer.profile << 8) | ((unsigned)slot << 16);
	atomic_store(&gRequest, request);
}

void SaveTransferPage_Open(void)
{
	SaveTransferLoad_Cancel();
	gTransfer.view = HOME;
	gTransfer.profile = 0;
	gTransfer.requireActiveProfile = 0;
	gTransfer.status[0] = 0;
}

void SaveTransferPage_Close(void)
{
	if(gTransfer.view == IMPORT || gTransfer.load == LOAD_CLOSE_CONFIG ||
		(gTransfer.view == BUSY && gTransfer.action == SAVE_TRANSFER_LIST_IMPORT_SLOTS))
		SaveTransferLoad_Cancel();
	gTransfer.view = 0;
}

int SaveTransferPage_Active(void) { return gTransfer.view != 0; }

int SaveTransferPage_Update(void)
{
	unsigned info = atomic_load(&gProfileInfo);
	int changed = gTransfer.profileInfo != info && gTransfer.view != 0;
	gTransfer.profileInfo = info;
	LockReply();
	int kind = gReply.kind;
	gReply.kind = 0;
	if((gTransfer.load == LOAD_REQUEST || gTransfer.load == LOAD_OPENING) &&
		OS_TicksMs() - gTransfer.loadStarted > SAVE_TRANSFER_MENU_WAIT_MS)
		SaveTransferLoad_Cancel();
	if(gTransfer.returnToTransfers && OS_TicksMs() - gTransfer.loadStarted > SAVE_TRANSFER_MENU_WAIT_MS)
		gTransfer.returnToTransfers = RETURN_NONE;
	if(kind && gTransfer.load == LOAD_WRITE)
	{
		changed = 1;
		if(kind == REPLY_SLOTS)
		{
			gTransfer.count = gReply.count;
			memcpy(gTransfer.slots, gReply.slots, gReply.count * sizeof(int));
			gTransfer.slotConflict = 1;
			gTransfer.load = LOAD_PICK;
		}
		else
		{
			gTransfer.load = LOAD_RESULT;
			if(kind == REPLY_SLOT_IMPORTED)
			{
				gTransfer.refreshSlot = gReply.slot + 1;
				snprintf(gTransfer.importedEnglish, sizeof gTransfer.importedEnglish, "Imported into slot %03d.", gReply.slot + 1);
				snprintf(gTransfer.importedJapanese, sizeof gTransfer.importedJapanese, "スロット %03d に読み込みました。", gReply.slot + 1);
			}
			else
			{
				snprintf(gTransfer.status, sizeof gTransfer.status, "%s", gReply.text);
				gTransfer.importedEnglish[0] = gTransfer.importedJapanese[0] = 0;
			}
		}
	}
	else if(kind && gTransfer.view == BUSY)
	{
		changed = 1;
		gTransfer.view = HOME;
		if(kind == REPLY_SLOTS && gTransfer.action == SAVE_TRANSFER_LIST_SLOTS)
		{
			gTransfer.count = gReply.count;
			memcpy(gTransfer.slots, gReply.slots, gReply.count * sizeof(int));
			gTransfer.page = 0;
			gTransfer.view = SLOTS;
		}
		else if(kind == REPLY_SLOTS && gTransfer.action == SAVE_TRANSFER_LIST_IMPORT_SLOTS)
		{
			gTransfer.count = gReply.count;
			memcpy(gTransfer.slots, gReply.slots, gReply.count * sizeof(int));
			gTransfer.slotConflict = gTransfer.refreshSlot = 0;
			gTransfer.load = LOAD_CLOSE_CONFIG;
			gTransfer.view = BUSY;
		}
		else if(kind == REPLY_IMPORT && gTransfer.action == SAVE_TRANSFER_PICK_SLOT)
			Request(SAVE_TRANSFER_LIST_IMPORT_SLOTS, 0);
		else if(kind == REPLY_IMPORT && gTransfer.action == SAVE_TRANSFER_PICK_PROGRESS)
		{
			snprintf(gTransfer.context, sizeof gTransfer.context, "%.127s", gReply.text);
			gTransfer.view = IMPORT;
		}
		else if(kind == REPLY_FINISHED)
			snprintf(gTransfer.status, sizeof gTransfer.status, "%s", gReply.text);
	}
	else if(!gTransfer.view && (kind == REPLY_IMPORT ||
		(kind == REPLY_SLOTS && (gTransfer.action == SAVE_TRANSFER_COMMIT_SLOT ||
			gTransfer.action == SAVE_TRANSFER_OVERWRITE_SLOT))))
	{
		/* The window may have closed while the platform picker was active. */
		Request(SAVE_TRANSFER_CANCEL_IMPORT, 0);
		gTransfer.view = 0;
	}
	UnlockReply();
	return changed;
}

static void Button(TransferPage_t* page, int action, const char* en, const char* ja)
{
	page->buttons[page->count++] = (TransferButton_t){{en, ja}, action};
}

static void Footer(TransferPage_t* page, int action, TransferLabel_t label)
{
	page->footer[page->footerCount++] = (TransferButton_t){label, action};
}

static TransferLabel_t SelectedProfile(void)
{
	int id = gTransfer.profile ? gTransfer.profile : (int)(gTransfer.profileInfo >> 8);
	return profiles[id];
}

void SaveTransferPage_Describe(TransferPage_t* page)
{
	*page = (TransferPage_t){.heading = {"Save Transfers", "セーブデータ管理"}};
	if(gTransfer.view != BUSY)
		Footer(page, GO_BACK, back);
	switch(gTransfer.view)
	{
		case HOME:
			page->context = SelectedProfile();
			if((gTransfer.profileInfo & 31u) > 1)
				Button(page, CHOOSE_PROFILE, "Change Profile", "プロファイルの変更");
			Button(page, SAVE_TRANSFER_PICK_SLOT, "Import Save", "セーブの読み込み");
			Button(page, SAVE_TRANSFER_PICK_PROGRESS, "Import PC Progress", "PC進行データの読み込み");
			Button(page, SAVE_TRANSFER_LIST_SLOTS, "Export Save", "セーブの書き出し");
			Button(page, SAVE_TRANSFER_EXPORT_PROGRESS, "Export Progress", "進行データの書き出し");
			Button(page, SAVE_TRANSFER_EXPORT_RECOVERY, "Export Recovery Copy", "復元データの書き出し");
			Button(page, REVIEW_ERASE, "Erase All Saves,\nProgress and Settings", "セーブ・進行状況・設定を\nすべて消去");
			if(gTransfer.requireActiveProfile)
				page->message = (TransferLabel_t){"Open the matching game profile to import a save.",
					"対応するゲームプロファイルを起動してから読み込んでください。"};
			else if(*gTransfer.status)
				page->message = (TransferLabel_t){gTransfer.status, gTransfer.status};
			else
				page->message = (TransferLabel_t){"Use .sud saves from the matching edition, language and patch.\nExported saves include chapter progress. Unlocks are in BGI.gdb.",
					"同じ版・言語・パッチの.sudを使ってください。\n書き出したセーブには章の進行状況が含まれます。解放状況はBGI.gdbです。"};
			break;
		case PROFILES:
			page->heading = (TransferLabel_t){"Save Profile", "セーブプロファイル"};
			page->context = (TransferLabel_t){"Choose the edition, language and patch that created the save.", "作成元の版・言語・パッチを選択してください。"};
			for(int i = 1; i <= 4; ++i)
				if(gTransfer.profileInfo & (1u << i))
					Button(page, SELECT_PROFILE + i, profiles[i].en, profiles[i].ja);
			break;
		case SLOTS:
		{
			int first = gTransfer.page * SLOTS_PER_PAGE;
			page->heading = (TransferLabel_t){"Export Save", "セーブの書き出し"};
			page->context = SelectedProfile();
			if(!gTransfer.count)
				page->message = (TransferLabel_t){"This profile has no numbered saves.", "このプロファイルにセーブはありません。"};
			for(int i = 0; i < SLOTS_PER_PAGE && first + i < gTransfer.count; ++i)
			{
				int slot = gTransfer.slots[first + i];
				snprintf(gTransfer.slotLabels[i], sizeof gTransfer.slotLabels[i], "Slot %03d", slot + 1);
				snprintf(gTransfer.slotJapanese[i], sizeof gTransfer.slotJapanese[i], "スロット %03d", slot + 1);
				Button(page, SELECT_SLOT + slot, gTransfer.slotLabels[i], gTransfer.slotJapanese[i]);
			}
			if(first)
				Footer(page, PREVIOUS_SLOTS, (TransferLabel_t){"Previous", "前へ"});
			if(first + SLOTS_PER_PAGE < gTransfer.count)
				Footer(page, NEXT_SLOTS, (TransferLabel_t){"Next", "次へ"});
			break;
		}
		case IMPORT:
		{
			page->heading = (TransferLabel_t){"Replace Progress", "進行データの置き換え"};
			TransferLabel_t profile = SelectedProfile();
			snprintf(gTransfer.detail, sizeof gTransfer.detail, "%s  /  %s", gTransfer.context, profile.en);
			page->context = (TransferLabel_t){gTransfer.detail, gTransfer.detail};
			page->message = (TransferLabel_t){"Confirm the source edition, language and patch match.\nThe game will close. Previous progress is kept as a recovery copy.",
				"作成元の版・言語・パッチを確認してください。\nゲームを終了し、以前の進行データは復元用に保存します。"};
			Footer(page, SUBMIT_IMPORT, (TransferLabel_t){"Import", "読み込む"});
			page->importAction = SUBMIT_IMPORT;
			break;
		}
		case ERASE_REVIEW:
		case ERASE_CONFIRM:
			page->heading = (TransferLabel_t){"Erase All Data", "すべてのデータを消去"};
			page->message = (TransferLabel_t){"This permanently erases saves, unlocks and settings for every profile.\nThe game will close. Your installation files stay in place.",
				"すべてのプロファイルのセーブ・進行・設定を消去します。\nゲームを終了します。インストール済みのゲームは保持します。"};
			if(gTransfer.view == ERASE_CONFIRM)
			{
				/* A repeated tap on Continue must never confirm the erase. */
				Footer(page, SAVE_TRANSFER_ERASE, (TransferLabel_t){"Erase Permanently", "完全に消去"});
				return;
			}
			Footer(page, CONFIRM_ERASE, (TransferLabel_t){"Continue", "続ける"});
			break;
		case BUSY:
			page->context = SelectedProfile();
			page->message = (TransferLabel_t){"Working...", "処理中..."};
			return;
	}
}

void SaveTransferPage_Back(void)
{
	if(gTransfer.view == IMPORT)
		Request(SAVE_TRANSFER_CANCEL_IMPORT, 0);
	else if(gTransfer.view == HOME)
		SaveTransferPage_Close();
	else if(gTransfer.view && gTransfer.view != BUSY)
		gTransfer.view = HOME;
}

void SaveTransferPage_Activate(int action)
{
	if(gTransfer.view == BUSY || !action)
		return;
	switch(action)
	{
		case GO_BACK: SaveTransferPage_Back(); break;
		case CHOOSE_PROFILE: gTransfer.view = PROFILES; break;
		case REVIEW_ERASE: gTransfer.view = ERASE_REVIEW; break;
		case CONFIRM_ERASE: gTransfer.view = ERASE_CONFIRM; break;
		case PREVIOUS_SLOTS: --gTransfer.page; break;
		case NEXT_SLOTS: ++gTransfer.page; break;
		case SUBMIT_IMPORT:
			Request(SAVE_TRANSFER_COMMIT_PROGRESS, 0);
			break;
		default:
			if(action == SAVE_TRANSFER_PICK_SLOT && gTransfer.profile)
			{
				gTransfer.requireActiveProfile = 1;
			}
			else if(action >= SELECT_SLOT && gTransfer.view == SLOTS)
				Request(SAVE_TRANSFER_EXPORT_SLOT, action - SELECT_SLOT);
			else if(action > SELECT_PROFILE && action <= SELECT_PROFILE + 4)
			{
				int chosen = action - SELECT_PROFILE;
				gTransfer.profile = chosen == (int)(gTransfer.profileInfo >> 8) ? 0 : chosen;
				gTransfer.requireActiveProfile = 0;
				gTransfer.view = HOME;
				gTransfer.status[0] = 0;
			}
			else if(action >= SAVE_TRANSFER_LIST_SLOTS && action <= SAVE_TRANSFER_ERASE)
				Request(action, 0);
			break;
	}
}

int SaveTransferLoad_ClosesConfig(void) { return gTransfer.load == LOAD_CLOSE_CONFIG; }

void SaveTransferLoad_Request(void)
{
	gTransfer.load = LOAD_REQUEST;
	gTransfer.loadStarted = OS_TicksMs();
	gTransfer.view = 0;
}

int SaveTransferLoad_WantsOpen(void) { return gTransfer.load == LOAD_REQUEST; }
void SaveTransferLoad_Opening(void) { gTransfer.load = LOAD_OPENING; }
int SaveTransferLoad_Ready(void)
{
	if(gTransfer.load != LOAD_OPENING)
		return 0;
	gTransfer.load = LOAD_PICK;
	return 1;
}

int SaveTransferLoad_Active(void) { return gTransfer.load == LOAD_PICK || gTransfer.load == LOAD_WRITE; }
int SaveTransferLoad_CanChoose(void) { return gTransfer.load == LOAD_PICK; }

int SaveTransferLoad_Occupied(int slot)
{
	for(int i = 0; i < gTransfer.count; ++i)
		if(gTransfer.slots[i] == slot)
			return 1;
	return 0;
}

void SaveTransferLoad_Choose(int slot, int overwrite)
{
	if(!SaveTransferLoad_CanChoose() || SaveTransferLoad_Occupied(slot) != overwrite)
		return;
	gTransfer.load = LOAD_WRITE;
	Request(overwrite ? SAVE_TRANSFER_OVERWRITE_SLOT : SAVE_TRANSFER_COMMIT_SLOT, slot);
	gTransfer.view = 0;
}

int SaveTransferLoad_TakeRefresh(void)
{
	int slot = gTransfer.refreshSlot - 1;
	gTransfer.refreshSlot = 0;
	return slot;
}

TransferLabel_t SaveTransferLoad_Status(void)
{
	if(gTransfer.load == LOAD_PICK)
		return gTransfer.slotConflict ?
			(TransferLabel_t){"That slot changed. Select the destination again.", "スロットが変更されました。読み込み先を選び直してください。"} :
			(TransferLabel_t){"Importing a PC save. Choose a destination slot.", "PCセーブの読み込み先を選んでください。"};
	if(gTransfer.load == LOAD_WRITE)
		return (TransferLabel_t){"Importing save…", "セーブを読み込み中…"};
	if(gTransfer.load == LOAD_RESULT)
		return *gTransfer.importedEnglish ?
			(TransferLabel_t){gTransfer.importedEnglish, gTransfer.importedJapanese} :
			(TransferLabel_t){gTransfer.status, gTransfer.status};
	return (TransferLabel_t){0};
}

void SaveTransferLoad_Cancel(void)
{
	if(!gTransfer.load && gTransfer.view != IMPORT &&
		!(gTransfer.view == BUSY && gTransfer.action == SAVE_TRANSFER_LIST_IMPORT_SLOTS))
		return;
	int result = gTransfer.load == LOAD_RESULT;
	gTransfer.load = LOAD_NONE;
	gTransfer.refreshSlot = 0;
	if(!result)
	{
		int visible = gTransfer.view != 0;
		Request(SAVE_TRANSFER_CANCEL_IMPORT, 0);
		if(!visible)
			gTransfer.view = 0;
	}
}

void SaveTransferLoad_Back(void)
{
	if(!SaveTransferLoad_Status().en)
		return;
	SaveTransferLoad_Cancel();
	gTransfer.returnToTransfers = RETURN_REQUEST;
	gTransfer.loadStarted = OS_TicksMs();
}

int SaveTransferLoad_WantsReturn(void) { return gTransfer.returnToTransfers == RETURN_REQUEST; }
void SaveTransferLoad_Returning(void) { gTransfer.returnToTransfers = RETURN_OPENING; }

int SaveTransferLoad_TakeReturn(void)
{
	int returning = gTransfer.returnToTransfers == RETURN_OPENING;
	if(returning)
		gTransfer.returnToTransfers = RETURN_NONE;
	return returning;
}
