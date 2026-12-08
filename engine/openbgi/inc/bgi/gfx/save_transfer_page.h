/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BGI_SAVE_TRANSFER_PAGE_H_
#define BGI_SAVE_TRANSFER_PAGE_H_

enum { TRANSFER_BUTTONS = 8 };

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
	int count;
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

#endif
