/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BGI_SAVE_TRANSFER_PAGE_H_
#define BGI_SAVE_TRANSFER_PAGE_H_

enum { TRANSFER_BUTTONS = 8, SAVE_TRANSFER_MENU_WAIT_MS = 30000 };

typedef struct TransferLabel
{
	const char* en;
	const char* ja;
} TransferLabel_t;

typedef struct TransferButton
{
	TransferLabel_t text;
	int action;
} TransferButton_t;

typedef struct TransferPage
{
	TransferLabel_t heading, context, message;
	TransferButton_t buttons[TRANSFER_BUTTONS];
	int count, importAction;
	TransferButton_t footer[3];
	int footerCount;
} TransferPage_t;

void SaveTransferPage_Open(void);
void SaveTransferPage_Close(void);
int SaveTransferPage_Active(void);
int SaveTransferPage_Update(void);
void SaveTransferPage_Describe(TransferPage_t* page);
void SaveTransferPage_Activate(int action);
void SaveTransferPage_Back(void);

int SaveTransferLoad_ClosesConfig(void);
void SaveTransferLoad_Request(void);
int SaveTransferLoad_WantsOpen(void);
void SaveTransferLoad_Opening(void);
int SaveTransferLoad_Ready(void);
int SaveTransferLoad_Active(void);
int SaveTransferLoad_CanChoose(void);
int SaveTransferLoad_Occupied(int slot);
void SaveTransferLoad_Choose(int slot, int overwrite);
int SaveTransferLoad_TakeRefresh(void);
TransferLabel_t SaveTransferLoad_Status(void);
void SaveTransferLoad_Cancel(void);
void SaveTransferLoad_Back(void);
int SaveTransferLoad_WantsReturn(void);
void SaveTransferLoad_Returning(void);
int SaveTransferLoad_TakeReturn(void);

#endif
