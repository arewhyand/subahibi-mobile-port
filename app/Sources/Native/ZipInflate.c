/* SPDX-License-Identifier: GPL-2.0-only */
#include "ZipInflate.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <zlib.h>

enum { BUFFER = 128 * 1024 };

static int StorageError(void)
{
    return errno == ENOSPC || errno == EDQUOT ? SUBAHIBI_ZIP_SPACE : SUBAHIBI_ZIP_IO;
}

/* Decode exactly the byte range described by the verified central directory.
 * Validate the expanded byte count and CRC before the staged file is usable. */
int Subahibi_ExtractZIPEntry(const char *source, uint64_t offset, uint64_t compressed,
                             const char *destination, uint64_t size, uint32_t checksum, int method,
                             int (*progress)(void *, uint64_t), void *context)
{
    if (offset > INT64_MAX || (method != 0 && method != 8) || (!method && compressed != size))
        return SUBAHIBI_ZIP_INVALID;
    FILE *input = fopen(source, "rb");
    if (!input)
        return SUBAHIBI_ZIP_SOURCE;
    FILE *output = NULL;
    int result = SUBAHIBI_ZIP_SOURCE;
    int initialized = 0;
    unsigned char *buffer = NULL;
    z_stream stream = {0};
    if (fseeko(input, (off_t)offset, SEEK_SET) != 0)
        goto done;
    result = SUBAHIBI_ZIP_IO;
    buffer = malloc(2 * BUFFER);
    if (!buffer)
        goto done;
    int fd = open(destination, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        result = StorageError();
        goto done;
    }
    output = fdopen(fd, "wb");
    if (!output) {
        close(fd);
        unlink(destination);
        goto done;
    }
    if (method == 8) {
        if (inflateInit2(&stream, -MAX_WBITS) != Z_OK)
            goto done;
        initialized = 1;
    }

    unsigned char *decoded = method ? buffer + BUFFER : buffer;
    uint64_t written = 0;
    uLong crc = crc32(0L, Z_NULL, 0);
    int ended = 0;
    do {
        if (progress(context, written)) {
            result = SUBAHIBI_ZIP_CANCELLED;
            goto done;
        }
        uInt length = 0;
        if (!stream.avail_in && compressed) {
            length = compressed > BUFFER ? BUFFER : (uInt)compressed;
            if (fread(buffer, 1, length, input) != length) {
                result = SUBAHIBI_ZIP_SOURCE;
                goto done;
            }
            compressed -= length;
            if (method) {
                stream.next_in = buffer;
                stream.avail_in = length;
            }
        }
        if (method) {
            stream.next_out = decoded;
            stream.avail_out = BUFFER;
            int status = inflate(&stream, Z_NO_FLUSH);
            if (status != Z_OK && status != Z_STREAM_END) {
                result = SUBAHIBI_ZIP_INVALID;
                goto done;
            }
            length = BUFFER - stream.avail_out;
            ended = status == Z_STREAM_END;
        } else {
            ended = compressed == 0;
        }
        if (length > size - written) {
            result = SUBAHIBI_ZIP_INVALID;
            goto done;
        }
        if (fwrite(decoded, 1, length, output) != length) {
            result = StorageError();
            goto done;
        }
        crc = crc32(crc, decoded, length);
        written += length;
    } while (!ended);

    if (compressed || stream.avail_in || written != size || crc != checksum) {
        result = SUBAHIBI_ZIP_INVALID;
        goto done;
    }
    if (progress(context, written)) {
        result = SUBAHIBI_ZIP_CANCELLED;
        goto done;
    }
    result = fflush(output) == 0 && fsync(fileno(output)) == 0 ? SUBAHIBI_ZIP_OK : StorageError();

done:
    if (initialized)
        inflateEnd(&stream);
    if (output) {
        if (fclose(output) != 0 && result == SUBAHIBI_ZIP_OK)
            result = StorageError();
        if (result != SUBAHIBI_ZIP_OK)
            unlink(destination);
    }
    free(buffer);
    fclose(input);
    return result;
}
