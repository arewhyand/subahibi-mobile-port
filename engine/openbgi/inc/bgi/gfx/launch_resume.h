/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BGI_LAUNCH_RESUME_H_
#define BGI_LAUNCH_RESUME_H_

#include <stdint.h>

struct ButtonPanel;

void LaunchResume_Reset(int enabled);
void LaunchResume_Title(struct ButtonPanel* panel, int steam);
void LaunchResume_LoadPanel(struct ButtonPanel* panel);
int LaunchResume_ConfirmLoad(uint32_t action, int fromLoadMenu);

#endif
