/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef BGI_UPDATE_NOTICE_H_
#define BGI_UPDATE_NOTICE_H_

/* The public release label is independent of platform signing build numbers. */
#define SUBAHIBI_PUBLIC_BUILD 2
#define SUBAHIBI_RELEASE_API "https://api.github.com/repos/arewhyand/subahibi-mobile-port/releases/latest"
#define SUBAHIBI_RELEASE_PAGE "https://github.com/arewhyand/subahibi-mobile-port/releases/tag/"

int UpdateNotice_Build(const char* installedVersion, const char* releaseTag, const char* assetName, int ios);

#endif
