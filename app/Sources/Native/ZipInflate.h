/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef SUBAHIBI_ZIP_INFLATE_H
#define SUBAHIBI_ZIP_INFLATE_H

#include <stdint.h>

enum {
    SUBAHIBI_ZIP_OK = 0,
    SUBAHIBI_ZIP_INVALID = 1,
    SUBAHIBI_ZIP_IO = 2,
    SUBAHIBI_ZIP_CANCELLED = 3,
    SUBAHIBI_ZIP_SPACE = 4,
    SUBAHIBI_ZIP_SOURCE = 5,
};

int Subahibi_ExtractZIPEntry(const char *source, uint64_t offset, uint64_t compressed,
                             const char *destination, uint64_t size, uint32_t checksum, int method,
                             int (*progress)(void *, uint64_t), void *context);

#endif
