/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BGI_SUBAHIBI_INSTALL_H
#define BGI_SUBAHIBI_INSTALL_H

#include <stdint.h>

typedef enum SubahibiSteamInstall
{
    SUBAHIBI_STEAM_UNRECOGNIZED,
    SUBAHIBI_STEAM_CLEAN,
    SUBAHIBI_STEAM_FULL,
    SUBAHIBI_STEAM_INCOMPLETE
} SubahibiSteamInstall_t;

/* Recognize the Steam 2269636 bootstrap and validate the installed archive set.
 * The folder is inspected read-only. An unrecognized bootstrap can belong to
 * another edition and must follow that edition's validation path. */
SubahibiSteamInstall_t Subahibi_InspectSteam(const char* folder);
const char* Subahibi_JapaneseSetupText(const char* text);
int Subahibi_HasKnownFvhdBootstrap(const char* folder);
/* Numbered archives required by both mobile importers for English FVHD. */
const char* Subahibi_FvhdArchiveName(unsigned int index);
const char* Subahibi_SteamSaveProfile(SubahibiSteamInstall_t installation);

/* Read the fresh-profile title plate without starting the game or consulting saves.
 * Writes opaque ARGB into the supplied surface if the installed art is readable. */
int Subahibi_SetupArtwork(const char* folder, uint32_t* pixels, int width, int height);
int Subahibi_SetupLogo(const char* folder, int steam, uint32_t* pixels, int width, int height);

#endif
