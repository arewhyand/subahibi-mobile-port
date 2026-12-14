/* SPDX-License-Identifier: GPL-2.0-only */
package org.subahibi.mobile;

import android.content.Context;
import android.net.Uri;
import android.system.ErrnoException;
import android.system.Os;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;

final class SetupFonts {
    private static final long MAX_BYTES = 64 * 1024 * 1024;

    enum Role {
        DIALOGUE("dialogue.font", "Dialogue font"),
        SAVE_DATES("save-dates.font", "Save dates font");

        final String filename;
        final String label;

        Role(String filename, String label) {
            this.filename = filename;
            this.label = label;
        }
    }

    private SetupFonts() {}

    private static File folder(Context context) {
        return new File(context.getFilesDir(), "SetupFonts");
    }

    private static File writableFolder(Context context) throws IOException {
        File folder = folder(context);
        if (!folder.isDirectory() && !folder.mkdirs()) throw new IOException("Font storage is unavailable.");
        return folder;
    }

    static boolean hasSelected(Context context, Role role) {
        return new File(folder(context), role.filename).isFile();
    }

    static boolean usesDeviceFonts(Context context) {
        return new File(folder(context), "device-fonts").isFile();
    }

    static void importFont(Context context, Uri uri, Role role) throws IOException {
        File folder = writableFolder(context);
        File pending = File.createTempFile("font-", ".tmp", folder);
        try {
            try (InputStream input = context.getContentResolver().openInputStream(uri);
                 FileOutputStream output = new FileOutputStream(pending)) {
                if (input == null) throw new IOException("The selected font could not be opened.");
                byte[] header = new byte[4];
                int filled = 0;
                while (filled < header.length) {
                    int count = input.read(header, filled, header.length - filled);
                    if (count < 0) break;
                    filled += count;
                }
                if (filled != 4 || !fontHeader(header)) throw incompatible();
                output.write(header);
                byte[] buffer = new byte[64 * 1024];
                long size = header.length;
                int count;
                while ((count = input.read(buffer)) != -1) {
                    size += count;
                    if (size > MAX_BYTES) throw new IOException("Choose a font file under 64 MB.");
                    output.write(buffer, 0, count);
                }
                output.getFD().sync();
            }
            if (!GameImport.canReadFont(pending.getPath(), role == Role.SAVE_DATES)) throw incompatible();
            try {
                Os.rename(pending.getPath(), new File(folder, role.filename).getPath());
            } catch (ErrnoException error) {
                throw new IOException("The font could not be saved.", error);
            }
        } finally {
            pending.delete();
        }
    }

    private static boolean fontHeader(byte[] header) {
        int signature = (header[0] & 255) << 24 | (header[1] & 255) << 16
                | (header[2] & 255) << 8 | (header[3] & 255);
        return signature == 0x00010000 || signature == 0x4F54544F || signature == 0x74746366
                || signature == 0x74727565;
    }

    private static IOException incompatible() {
        return new IOException("Choose a readable TrueType, OpenType, or TrueType Collection font.");
    }

    static void reset(Context context, boolean useDeviceFonts) throws IOException {
        File folder = writableFolder(context);
        for (Role role : Role.values()) {
            File font = new File(folder, role.filename);
            if (font.exists() && !font.delete()) throw new IOException("The imported font could not be removed.");
        }
        File device = new File(folder, "device-fonts");
        if (useDeviceFonts) device.createNewFile();
        else if (device.exists() && !device.delete()) throw new IOException("The font preference could not be reset.");
    }
}
