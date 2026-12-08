/* SPDX-License-Identifier: GPL-2.0-only */
package org.subahibi.mobile;

import java.io.EOFException;
import java.io.FileInputStream;
import java.io.FilterInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.channels.SeekableByteChannel;
import java.nio.charset.Charset;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * Inspects ZIP central directory metadata before extraction. Android's ZipEntry API does not
 * expose external attributes. Reading them here detects links and special files even when
 * they would be ignored by the game resource allowlist. Each selected entry is then opened
 * at its recorded local header with ZipInputStream, using the provider's original descriptor.
 */
final class GameZip {
    static final Charset LEGACY_ENCODING = Charset.forName("CP437");
    private static final long UINT_MAX = 0xffff_ffffL;
    private static final int END_BYTES = 22;
    private record Directory(long offset, long size, long count) {}
    record CentralEntry(String path, long size, long crc, boolean directory, long offset, int method) {}
    private record Zip64(long size, long offset) {}

    private GameZip() {}

    static IOException invalid() { return new IOException("The selected ZIP is incomplete or unsupported."); }

    static List<CentralEntry> read(SeekableByteChannel file) throws IOException {
        Directory directory = locateDirectory(file);
        if (directory.count <= 0 || directory.count > GameInstallPlan.FILE_LIMIT) {
            throw new IOException("The ZIP contains too many entries or has no files.");
        }
        List<CentralEntry> entries = new ArrayList<>((int) directory.count);
        long end = directory.offset + directory.size;
        file.position(directory.offset);
        for (int i = 0; i < directory.count; i++) {
            if (end - file.position() < 46) throw invalid();
            ByteBuffer header = read(file, 46);
            if (header.getInt() != 0x02014b50 || u16(header, 34) != 0) throw invalid();
            int flags = u16(header, 8);
            if ((flags & 0x41) != 0) throw new IOException("Choose a ZIP without password protection.");
            int nameBytes = u16(header, 28), extraBytes = u16(header, 30), comment = u16(header, 32);
            if (nameBytes == 0 || nameBytes > 4096 || end - file.position() < nameBytes + extraBytes + comment) {
                throw invalid();
            }
            Charset names = (flags & 0x800) != 0 ? StandardCharsets.UTF_8 : LEGACY_ENCODING;
            String name = names.newDecoder().decode(read(file, nameBytes)).toString();
            boolean isDirectory = name.endsWith("/");
            long attributes = u32(header, 38);
            int mode = (int) (attributes >>> 16) & 0xf000;
            if ((attributes & 0x400) != 0 || (mode != 0 && mode != 0x8000 && mode != 0x4000)) {
                throw new IOException("A game ZIP cannot contain links or special files.");
            }
            if ((mode == 0x4000 || (attributes & 0x10) != 0) && !isDirectory) throw invalid();
            long size = u32(header, 24), compressed = u32(header, 20), offset = u32(header, 42);
            if (size == UINT_MAX || compressed == UINT_MAX || offset == UINT_MAX) {
                Zip64 values = zip64Extra(read(file, extraBytes), size, compressed, offset);
                size = values.size;
                offset = values.offset;
            } else file.position(file.position() + extraBytes);
            file.position(file.position() + comment);
            if (offset < 0 || offset > directory.offset - 30) throw invalid();
            entries.add(new CentralEntry(name, size, u32(header, 16), isDirectory, offset, u16(header, 10)));
        }
        if (file.position() != end) throw invalid();
        return entries;
    }

    private static Directory locateDirectory(SeekableByteChannel file) throws IOException {
        long bytes = file.size();
        int scan = (int) Math.min(bytes, END_BYTES + 65535);
        file.position(bytes - scan);
        ByteBuffer tail = read(file, scan);
        for (int i = scan - END_BYTES; i >= 0; i--) {
            if (tail.getInt(i) != 0x06054b50 || i + END_BYTES + u16(tail, i + 20) != scan) continue;
            if (u16(tail, i + 4) != 0 || u16(tail, i + 6) != 0 || u16(tail, i + 8) != u16(tail, i + 10)) {
                throw invalid();
            }
            long count = u16(tail, i + 10), size = u32(tail, i + 12), offset = u32(tail, i + 16);
            long footer = bytes - scan + i;
            if (count == 65535 || size == UINT_MAX || offset == UINT_MAX) return locateZip64(file, footer);
            return checkedDirectory(offset, size, count, footer);
        }
        throw invalid();
    }

    private static Directory locateZip64(SeekableByteChannel file, long footer) throws IOException {
        if (footer < 20) throw invalid();
        file.position(footer - 20);
        ByteBuffer locator = read(file, 20);
        long offset = locator.getLong(8);
        if (locator.getInt(0) != 0x07064b50 || locator.getInt(4) != 0 || locator.getInt(16) != 1
                || offset < 0 || offset > footer - 20 - 56) throw invalid();
        file.position(offset);
        ByteBuffer end = read(file, 56);
        if (end.getInt(0) != 0x06064b50 || end.getLong(4) < 44
                || end.getInt(16) != 0 || end.getInt(20) != 0 || end.getLong(24) != end.getLong(32)) {
            throw invalid();
        }
        return checkedDirectory(end.getLong(48), end.getLong(40), end.getLong(32), offset);
    }

    private static Zip64 zip64Extra(ByteBuffer extra, long size, long compressed, long offset) throws IOException {
        int fields = (size == UINT_MAX ? 1 : 0) + (compressed == UINT_MAX ? 1 : 0) + (offset == UINT_MAX ? 1 : 0);
        while (extra.remaining() >= 4) {
            int type = extra.getShort() & 0xffff, bytes = extra.getShort() & 0xffff;
            if (bytes > extra.remaining()) break;
            if (type == 1 && bytes >= fields * 8) {
                if (size == UINT_MAX) size = extra.getLong();
                if (compressed == UINT_MAX) extra.getLong();
                if (offset == UINT_MAX) offset = extra.getLong();
                return new Zip64(size, offset);
            }
            extra.position(extra.position() + bytes);
        }
        throw invalid();
    }

    static ZipInputStream openEntry(FileInputStream archive, CentralEntry expected) throws IOException {
        archive.getChannel().position(expected.offset);
        InputStream entryInput = new FilterInputStream(archive) {
            @Override public void close() { /* The caller owns the original descriptor. */ }
        };
        ZipInputStream zip = new ZipInputStream(entryInput, LEGACY_ENCODING);
        try {
            ZipEntry entry = zip.getNextEntry();
            if (entry == null || !expected.path.equals(entry.getName()) || expected.method != entry.getMethod()
                    || entry.getSize() >= 0 && entry.getSize() != expected.size
                    || entry.getCrc() >= 0 && entry.getCrc() != expected.crc) {
                throw invalid();
            }
            return zip;
        } catch (IOException | RuntimeException error) {
            zip.close();
            throw error;
        }
    }

    private static Directory checkedDirectory(long offset, long size, long count, long footer) throws IOException {
        if (offset < 0 || size < 0 || offset > footer || size > footer - offset) throw invalid();
        return new Directory(offset, size, count);
    }

    private static ByteBuffer read(SeekableByteChannel file, int size) throws IOException {
        ByteBuffer bytes = ByteBuffer.allocate(size).order(ByteOrder.LITTLE_ENDIAN);
        while (bytes.hasRemaining()) {
            if (file.read(bytes) < 0) throw new EOFException("The selected ZIP is incomplete or unsupported.");
        }
        bytes.flip();
        return bytes;
    }

    private static int u16(ByteBuffer bytes, int offset) { return bytes.getShort(offset) & 0xffff; }
    private static long u32(ByteBuffer bytes, int offset) { return bytes.getInt(offset) & UINT_MAX; }
}
