/* SPDX-License-Identifier: GPL-2.0-only */
#include "bgi/gfx/save_transfer_page.h"
#include "bgi/save_transfer.h"
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

enum { SLOT_LIMIT = 1000, SLOTS_PER_PAGE = 6 };
enum { HOME = 1, PROFILES, SLOTS, IMPORT, ERASE_REVIEW, ERASE_CONFIRM, BUSY };
enum { GO_BACK = 100, CHOOSE_PROFILE, REVIEW_ERASE, CONFIRM_ERASE, SUBMIT_IMPORT, PREVIOUS_SLOTS, NEXT_SLOTS,
	SELECT_PROFILE = 200, SELECT_SLOT = 300 };
enum { REPLY_FINISHED = 1, REPLY_SLOTS, REPLY_IMPORT };

static const TransferLabel_t profiles[] = {
	{"Current profile", "現在のプロファイル"},
	{"FVHD (English)", "FVHD 英語"},
	{"FVHD (Japanese)", "FVHD 日本語"},
	{"Steam (English)", "Steam 英語"},
	{"Steam (Full Content Patch)", "Steam フルコンテンツパッチ"},
};
static const TransferLabel_t back = {"Back", "戻る"};
static atomic_uint gProfileInfo;
static atomic_int gRequest;
static int gRequestProfile, gRequestSlot;

static atomic_flag gReplyLock = ATOMIC_FLAG_INIT;
static struct
{
	int kind, count;
	int slots[SLOT_LIMIT];
	char text[256];
} gReply;

static struct
{
	int view, action, profile, page, count;
	unsigned profileInfo;
	int slots[SLOT_LIMIT];
	char status[256], context[128], detail[196], slotLabels[SLOTS_PER_PAGE][12], slotJapanese[SLOTS_PER_PAGE][24];
} gTransfer;

int SaveTransferUI_TakeRequest(int* profile, int* slot)
{
	int action = atomic_exchange(&gRequest, 0);
	if(action)
	{
		*profile = gRequestProfile;
		*slot = gRequestSlot;
	}
	return action;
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
void SaveTransferUI_Finish(const char* status) { ReplyText(REPLY_FINISHED, status); }

static void Request(int action, int slot)
{
	gRequestProfile = gTransfer.profile;
	gRequestSlot = slot;
	gTransfer.action = action;
	gTransfer.view = BUSY;
	gTransfer.status[0] = 0;
	atomic_store(&gRequest, action);
}

void SaveTransferPage_Open(void)
{
	gTransfer.view = HOME;
	gTransfer.profile = 0;
	gTransfer.status[0] = 0;
}

void SaveTransferPage_Close(void)
{
	if(gTransfer.view == IMPORT)
		Request(SAVE_TRANSFER_CANCEL_IMPORT, 0);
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
	if(kind && gTransfer.view == BUSY)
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
		else if(kind == REPLY_IMPORT && (gTransfer.action == SAVE_TRANSFER_PICK_SLOT ||
			gTransfer.action == SAVE_TRANSFER_PICK_PROGRESS))
		{
			snprintf(gTransfer.context, sizeof gTransfer.context, "%.127s", gReply.text);
			gTransfer.view = IMPORT;
		}
		else if(kind == REPLY_FINISHED)
			snprintf(gTransfer.status, sizeof gTransfer.status, "%s", gReply.text);
	}
	else if(kind == REPLY_IMPORT && !gTransfer.view)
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
			Button(page, SAVE_TRANSFER_PICK_SLOT, "Import PC Save", "PCセーブの読み込み");
			Button(page, SAVE_TRANSFER_PICK_PROGRESS, "Import PC Progress", "PC進行データの読み込み");
			Button(page, SAVE_TRANSFER_LIST_SLOTS, "Export Save", "セーブの書き出し");
			Button(page, SAVE_TRANSFER_EXPORT_PROGRESS, "Export Progress", "進行データの書き出し");
			Button(page, SAVE_TRANSFER_EXPORT_RECOVERY, "Export Recovery Copy", "復元データの書き出し");
			Button(page, REVIEW_ERASE, "Erase All Saves,\nProgress and Settings", "セーブ・進行状況・設定を\nすべて消去");
			if(*gTransfer.status)
				page->message = (TransferLabel_t){gTransfer.status, gTransfer.status};
			else
				page->message = (TransferLabel_t){"Windows save slots: numbered .sud files in UserData.\nChapter and Extras unlocks: BGI.gdb in the game folder.",
					"Windows版のセーブはUserData内の番号付き.sudです。\n章やおまけの解放状況はゲームフォルダー内のBGI.gdbです。"};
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
			page->heading = gTransfer.action == SAVE_TRANSFER_PICK_SLOT ?
				(TransferLabel_t){"Import PC Save", "PCセーブの読み込み"} :
				(TransferLabel_t){"Replace Progress", "進行データの置き換え"};
			TransferLabel_t profile = SelectedProfile();
			snprintf(gTransfer.detail, sizeof gTransfer.detail, "%s  /  %s", gTransfer.context, profile.en);
			page->context = (TransferLabel_t){gTransfer.detail, gTransfer.detail};
			page->message = gTransfer.action == SAVE_TRANSFER_PICK_SLOT ?
				(TransferLabel_t){"Confirm the source edition, language and patch match.\nThe save goes into its original slot if it is empty.",
					"作成元の版・言語・パッチを確認してください。\n元の番号の空きスロットに読み込みます。"} :
				(TransferLabel_t){"Confirm the source edition, language and patch match.\nThe game will close. Previous progress is kept as a recovery copy.",
					"作成元の版・言語・パッチを確認してください。\nゲームを終了し、以前の進行データは復元用に保存します。"};
			Footer(page, SUBMIT_IMPORT, (TransferLabel_t){"Import", "読み込む"});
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
			Request(gTransfer.action == SAVE_TRANSFER_PICK_SLOT ? SAVE_TRANSFER_COMMIT_SLOT :
				SAVE_TRANSFER_COMMIT_PROGRESS, 0);
			break;
		default:
			if(action >= SELECT_SLOT)
				Request(SAVE_TRANSFER_EXPORT_SLOT, action - SELECT_SLOT);
			else if(action > SELECT_PROFILE && action <= SELECT_PROFILE + 4)
			{
				int chosen = action - SELECT_PROFILE;
				gTransfer.profile = chosen == (int)(gTransfer.profileInfo >> 8) ? 0 : chosen;
				gTransfer.view = HOME;
				gTransfer.status[0] = 0;
			}
			else if(action >= SAVE_TRANSFER_LIST_SLOTS && action <= SAVE_TRANSFER_ERASE)
				Request(action, 0);
			break;
	}
}
