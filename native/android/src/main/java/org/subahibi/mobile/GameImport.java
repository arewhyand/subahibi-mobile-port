/* SPDX-License-Identifier: GPL-2.0-only */
package org.subahibi.mobile;

import android.content.ContentResolver;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.net.Uri;
import android.os.CancellationSignal;
import android.os.OperationCanceledException;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;

import java.io.DataInputStream;
import java.io.EOFException;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.zip.CRC32;


final class GameImport {
    static final int UNRECOGNIZED = -1;
    static final int FVHD = 0;
    static final int STEAM_CLEAN = 1;
    static final int STEAM_FULL = 2;
    static final int STEAM_INCOMPLETE = 3;

    static {
        System.loadLibrary("SDL2");
        System.loadLibrary("main");
    }

    static native int inspectSteam(String folder);
    static native String japaneseSetupText(String value);
    static native boolean canReadFont(String file, boolean saveDates);
    private static native String fvhdArchiveName(int index);
    private static native int[] readSetupArt(String folder, int width, int height, boolean logo, boolean steam);

    record SetupArt(Bitmap background, Bitmap logo) {}

    static SetupArt loadSetupArt(File folder, boolean steam) {
        if (folder == null) return new SetupArt(null, null);
        return new SetupArt(readBitmap(folder, 1280, 960, false, steam),
                readBitmap(folder, 1000, 350, true, steam));
    }

    private static Bitmap readBitmap(File folder, int width, int height, boolean logo, boolean steam) {
        int[] pixels = readSetupArt(folder.getAbsolutePath(), width, height, logo, steam);
        return pixels == null ? null : Bitmap.createBitmap(pixels, width, height, Bitmap.Config.ARGB_8888);
    }

    record Installation(String edition, boolean english, String problem, List<String> missingBonus) {
        boolean ready() { return problem == null; }
    }

    private record Entry(Uri uri, String name, boolean directory, long size) {}
    private record Resource(Entry entry, String path) {}
    private record Resources(List<Resource> files, int skippedSaves) {}

    private static final List<String> BOOT_ARCHIVES = Arrays.asList("system.arc", "sysprg.arc", "sysgrp.arc", "data01000.arc");
    private static final String SCENARIO_SIGNATURE = "BurikoCompiledSc";
    private static final String GRAPHIC_SIGNATURE = "CompressedBG___";
    private static final String[] BONUS_GRAPHICS = {"8-1_extra_01-1", "8-1_extra_01-2"};
    private static final AtomicBoolean importing = new AtomicBoolean();
    private static final AtomicBoolean cancelImport = new AtomicBoolean();
    private static volatile CancellationSignal openingZip;
    record ImportProgress(long copied, long total, boolean validating) {}
    private static volatile ImportProgress progress = new ImportProgress(0, -1, false);

    static Installation inspect(File folder) {
        if (folder == null || !folder.isDirectory()) {
            return unavailable("Choose the installation folder that contains system.arc.");
        }
        List<File> required = new ArrayList<>();
        for (String name : BOOT_ARCHIVES) required.add(find(folder, name));
        String problem = archiveProblem(required);
        if (problem != null) return unavailable(problem);

        int steam = inspectSteam(folder.getAbsolutePath());
        switch (steam) {
            case UNRECOGNIZED: return unavailable("This Subahibi installation could not be identified.");
            case STEAM_INCOMPLETE:
                return unavailable("The Steam installation or Full Content Patch is incomplete. Choose one complete installation folder.");
            case STEAM_CLEAN: return new Installation("English Steam", true, null, Collections.emptyList());
            case STEAM_FULL: return new Installation("English Steam with Full Content Patch", true, null, Collections.emptyList());
            case FVHD: break;
            default: return unavailable("This Subahibi installation could not be identified.");
        }

        File scripts = find(find(folder, "Script"), "CVTD");
        File graphics = find(find(folder, "Graphic"), "CVTD");
        File bootstrap = find(folder, "ipl._bp");
        boolean englishBootstrap = usesOverrides(bootstrap);
        boolean englishFiles = englishBootstrap || scripts.isDirectory() || graphics.isDirectory();
        if (englishFiles && !englishBootstrap) return unavailable("Add the English FVHD ipl._bp file beside system.arc.");
        if (!englishFiles && (bootstrap.exists() || find(folder, "extra").exists())) {
            return unavailable("This Japanese installation contains an unrecognized loose patch. Choose the original archive folder.");
        }
        List<String> missing = new ArrayList<>();
        if (englishFiles && !startsWith(find(scripts, "1-2_0000"), SCENARIO_SIGNATURE)) missing.add("Script/CVTD/1-2_0000");
        if (englishFiles && !startsWith(find(graphics, "SGTitle000000"), GRAPHIC_SIGNATURE)) missing.add("Graphic/CVTD/SGTitle000000");
        if (!missing.isEmpty()) return unavailable("Add the missing or unreadable English files. " + String.join(", ", missing));

        required.clear();
        for (int i = 0; ; i++) {
            String name = fvhdArchiveName(i);
            if (name == null) break;
            required.add(find(folder, name));
        }
        problem = archiveProblem(required);
        if (problem != null) return unavailable(problem);

        if (!englishFiles) return new Installation("Japanese Full Voice HD", false, null, Collections.emptyList());
        if (!startsWith(find(folder, "extra"), SCENARIO_SIGNATURE)) missing.add("extra");
        for (String name : BONUS_GRAPHICS) {
            if (!startsWith(find(graphics, name), GRAPHIC_SIGNATURE)) missing.add("Graphic/CVTD/" + name);
        }
        return new Installation("English Full Voice HD", true, null, Collections.unmodifiableList(missing));
    }

    private static Installation unavailable(String problem) {
        return new Installation(null, false, problem, Collections.emptyList());
    }

    private static String archiveProblem(List<File> required) {
        List<String> missing = new ArrayList<>();
        for (File file : required) {
            if (!file.isFile() || file.length() == 0) missing.add(file.getName());
        }
        if (!missing.isEmpty()) return "Add the missing or empty archives. " + String.join(", ", missing);
        for (File file : required) {
            try {
                validateArchive(file);
            } catch (IOException error) {
                return error.getMessage() == null ? "Could not read game archive " + file.getName() + "." : error.getMessage();
            }
        }
        return null;
    }

    private static File find(File folder, String name) {
        File exact = new File(folder, name);
        if (exact.exists()) return exact;
        File[] matches = folder.listFiles(file -> file.getName().equalsIgnoreCase(name));
        return matches != null && matches.length > 0 ? matches[0] : exact;
    }

    private static boolean startsWith(File file, String signature) {
        byte[] prefix = new byte[signature.length()];
        try (DataInputStream input = new DataInputStream(new FileInputStream(file))) {
            input.readFully(prefix);
            return signature.equals(new String(prefix, StandardCharsets.US_ASCII));
        } catch (IOException ignored) {
            return false;
        }
    }

    private static boolean usesOverrides(File file) {
        long size = file.length();
        if (size <= 16 || size > 1024 * 1024) return false;
        byte[] bytes = new byte[(int) size];
        try (DataInputStream input = new DataInputStream(new FileInputStream(file))) {
            input.readFully(bytes);
            ByteBuffer header = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN);
            int offset = header.getInt();
            int codeSize = header.getInt();
            return offset == 16 && codeSize > 0 && codeSize <= size - offset
                    && new String(bytes, StandardCharsets.US_ASCII).contains("CVTD");
        } catch (IOException ignored) {
            return false;
        }
    }

    private static List<Entry> children(ContentResolver resolver, Uri tree, String parent)
            throws IOException {
        Uri uri = DocumentsContract.buildChildDocumentsUriUsingTree(tree, parent);
        String[] columns = {Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME,
                Document.COLUMN_MIME_TYPE, Document.COLUMN_SIZE};
        List<Entry> entries = new ArrayList<>();
        try (Cursor cursor = resolver.query(uri, columns, null, null, null)) {
            if (cursor == null) {
                throw new IOException("The file provider could not list the folder.");
            }
            while (cursor.moveToNext()) {
                String name = cursor.getString(1);
                if (name == null || !name.matches("[\\p{L}\\p{N}._ -]+") || name.equals(".")
                        || name.equals("..")) {
                    continue;
                }
                Uri child = DocumentsContract.buildDocumentUriUsingTree(tree, cursor.getString(0));
                entries.add(new Entry(child, name, Document.MIME_TYPE_DIR.equals(cursor.getString(2)),
                        cursor.isNull(3) ? -1 : cursor.getLong(3)));
            }
        }
        return entries;
    }

    private static boolean hasBootArchives(List<Entry> entries) {
        return BOOT_ARCHIVES.stream().allMatch(required -> entries.stream().anyMatch(
                entry -> !entry.directory && entry.name.equalsIgnoreCase(required)));
    }

    private static Resources resources(ContentResolver resolver, Uri tree) throws IOException {
        List<Entry> entries = children(resolver, tree, DocumentsContract.getTreeDocumentId(tree));
        if (!hasBootArchives(entries)) {
            List<Entry> nested = null;
            for (Entry folder : entries) {
                checkCancelled();
                if (!folder.directory) continue;
                List<Entry> candidate = children(resolver, tree, DocumentsContract.getDocumentId(folder.uri));
                if (!hasBootArchives(candidate)) continue;
                if (nested != null) throw new IOException("More than one installation was found. Choose an edition folder.");
                nested = candidate;
            }
            if (nested != null) entries = nested;
        }
        List<Resource> result = new ArrayList<>();
        for (Entry entry : entries) {
            checkCancelled();
            String name = entry.name.toLowerCase(Locale.ROOT);
            if (!entry.directory && (name.matches("[a-z0-9]+\\.arc")
                    || name.equals("ipl._bp") || name.equals("extra"))) {
                result.add(new Resource(entry, name));
            } else if (entry.directory && (name.equals("script") || name.equals("graphic"))) {
                String prefix = name.equals("script") ? "Script" : "Graphic";
                for (Entry converted : children(resolver, tree, DocumentsContract.getDocumentId(entry.uri))) {
                    if (!converted.directory || !converted.name.equalsIgnoreCase("CVTD")) {
                        continue;
                    }
                    for (Entry loose : children(resolver, tree, DocumentsContract.getDocumentId(converted.uri))) {
                        if (!loose.directory) {
                            result.add(new Resource(loose, prefix + "/CVTD/" + loose.name));
                        }
                    }
                }
            }
        }
        List<Entry> fonts = new ArrayList<>(entries);
        for (Entry folder : entries) {
            if (folder.directory && folder.name.equalsIgnoreCase("fonts")) {
                fonts.addAll(children(resolver, tree, DocumentsContract.getDocumentId(folder.uri)));
            }
        }
        addFont(fonts, result, "msgothic.ttc");
        addFont(fonts, result, "MS-Gothic.ttf");
        addFont(fonts, result, "consola.ttf", "Consolas.ttf");

        int skippedSaves = 0;
        if (result.stream().anyMatch(file -> file.path.equals("data02920.arc"))) {
            List<Resource> saves = new ArrayList<>();
            for (Entry entry : entries) {
                checkCancelled();
                if (!entry.directory) {
                    addIncludedSave(saves, entry, entry.name);
                } else if (entry.name.equalsIgnoreCase("UserData")) {
                    for (Entry child : children(resolver, tree, DocumentsContract.getDocumentId(entry.uri))) {
                        if (!child.directory) addIncludedSave(saves, child, "UserData/" + child.name);
                    }
                }
            }
            Set<String> unique = new HashSet<>(), duplicates = new HashSet<>();
            for (Resource save : saves) {
                if (!unique.add(save.path)) duplicates.add(save.path);
            }
            for (Resource save : saves) {
                if (duplicates.contains(save.path) || save.entry.size == 0
                        || save.entry.size > SaveTransfers.MAX_IMPORT_BYTES) {
                    skippedSaves++;
                } else {
                    result.add(save);
                }
            }
        }
        return new Resources(result, skippedSaves);
    }

    private static void addIncludedSave(List<Resource> saves, Entry entry, String relativePath) {
        String path = SaveTransfers.includedFvhdSavePath(relativePath);
        if (path != null) saves.add(new Resource(entry, path));
    }

    private static void addFont(List<Entry> files, List<Resource> resources, String name, String... aliases) {
        for (Entry entry : files) {
            if (entry.directory || entry.size == 0) continue;
            if (entry.name.equalsIgnoreCase(name)
                    || java.util.Arrays.stream(aliases).anyMatch(entry.name::equalsIgnoreCase)) {
                resources.add(new Resource(entry, name));
                return;
            }
        }
    }

    static boolean isImporting() {
        return importing.get();
    }

    static ImportProgress importProgress() { return progress; }
    static void cancelCopy() {
        if (!importing.get()) return;
        cancelImport.set(true);
        CancellationSignal opening = openingZip;
        if (opening != null) opening.cancel();
    }

    static void checkCancelled() throws java.io.InterruptedIOException {
        if (cancelImport.get() || Thread.currentThread().isInterrupted()) {
            throw new java.io.InterruptedIOException("Copy cancelled.");
        }
    }

    interface InstallWork {
        SaveTransfers.IncludedImport run() throws IOException;
    }

    static SaveTransfers.IncludedImport install(InstallWork work) throws IOException {
        synchronized (GameImport.class) {
            if (importing.get()) throw new IOException("An import is already in progress.");
            cancelImport.set(false);
            progress = new ImportProgress(0, -1, false);
            importing.set(true);
        }
        try {
            return work.run();
        } finally {
            importing.set(false);
        }
    }

    static SaveTransfers.IncludedImport copy(ContentResolver resolver, Uri source, File target, File filesDir)
            throws IOException {
        return install(() -> copyInstallation(resolver, source, target, filesDir));
    }

    static SaveTransfers.IncludedImport copyZip(ContentResolver resolver, Uri source, File target, File filesDir)
            throws IOException {
        return install(() -> {
            CancellationSignal signal = new CancellationSignal();
            openingZip = signal;
            ParcelFileDescriptor opened;
            try {
                checkCancelled();
                opened = resolver.openFileDescriptor(source, "r", signal);
            } catch (OperationCanceledException error) {
                throw new java.io.InterruptedIOException("Copy cancelled.");
            } finally {
                openingZip = null;
            }
            if (opened == null) throw new IOException("Download the ZIP to your device and select the local copy.");
            try (ParcelFileDescriptor descriptor = opened) {
                try (FileInputStream archive = new ParcelFileDescriptor.AutoCloseInputStream(descriptor)) {
                    try {
                        // Cloud providers may return an unseekable pipe in place of a local archive.
                        archive.getChannel().position(0);
                    } catch (IOException error) {
                        throw new IOException("Download the ZIP to your device and select the local copy.", error);
                    }
                    List<GameZip.CentralEntry> entries = GameZip.read(archive.getChannel());
                    List<GameInstallPlan.Input> inputs = new ArrayList<>();
                    for (int i = 0; i < entries.size(); i++) {
                        GameZip.CentralEntry entry = entries.get(i);
                        String path = entry.path();
                        if (entry.directory()) path = path.substring(0, path.length() - 1);
                        inputs.add(new GameInstallPlan.Input(i, path, entry.size(), entry.directory()));
                    }
                    GameInstallPlan.Plan plan = GameInstallPlan.inspect(inputs);
                    try (Stage stage = new Stage(target, plan.bytes(), plan.bytes(), true, plan.skippedSaves())) {
                        for (GameInstallPlan.Item item : plan.files()) {
                            checkCancelled();
                            GameZip.CentralEntry meta = entries.get(item.index());
                            try (InputStream input = GameZip.openEntry(archive, meta)) {
                                stage.write(item.path(), input, item.size(), 0, true, meta.crc());
                            }
                        }
                        return stage.finish(filesDir);
                    }
                }
            }
        });
    }

    private static boolean optionalResource(String path) {
        if (path.equals("extra") || path.endsWith(".ttc") || path.endsWith(".ttf")) return true;
        for (String name : BONUS_GRAPHICS) {
            if (path.equalsIgnoreCase("Graphic/CVTD/" + name)) return true;
        }
        return false;
    }

    private static SaveTransfers.IncludedImport copyInstallation(ContentResolver resolver, Uri source, File target,
                                                                   File filesDir) throws IOException {
        if (target == null) {
            throw new IOException("The installation folder is unavailable.");
        }
        Resources selected = resources(resolver, source);
        List<Resource> resources = selected.files;
        List<String> missing = new ArrayList<>();
        for (String required : BOOT_ARCHIVES) {
            if (resources.stream().noneMatch(file -> file.path.equals(required))) missing.add(required);
        }
        if (!missing.isEmpty()) throw new IOException("The selected folder is missing " + String.join(", ", missing) + ".");
        long total = resources.stream().mapToLong(file -> Math.max(0, file.entry.size)).sum();
        long reportedTotal = resources.stream().anyMatch(file -> file.entry.size < 0) ? -1 : total;
        try (Stage stage = new Stage(target, total, reportedTotal, false, selected.skippedSaves)) {
            for (Resource resource : resources) {
                checkCancelled();
                try (InputStream input = resolver.openInputStream(resource.entry.uri)) {
                    if (input == null) throw new IOException("Cannot open " + resource.path + ".");
                    stage.write(resource.path, input, resource.entry.size, 0, true, -1);
                } catch (IncludedSaveTooLarge error) {
                    // Only the folder provider can have an unknown size for an optional Windows save.
                    stage.skippedSaves++;
                }
            }
            return stage.finish(filesDir);
        }
    }

    private static final class IncludedSaveTooLarge extends IOException {
        IncludedSaveTooLarge() { super("The selected save file is too large."); }
    }

    /** An incoming installation is never exposed through the active Game path until validation succeeds. */
    static final class Stage implements AutoCloseable {
        private static final long WORKING_SPACE = 32L * 1024 * 1024;
        private final File target, staging, game, windowsSaves;
        private final long total;
        private int skippedSaves;
        private final byte[] buffer = new byte[256 * 1024];
        private long copied;

        Stage(File target, long knownSize, long reportedTotal, boolean reserveWorkingSpace, int skippedSaves)
                throws IOException {
            if (target == null || target.getParentFile() == null) {
                throw new IOException("The installation folder is unavailable.");
            }
            this.target = target;
            total = reportedTotal;
            this.skippedSaves = skippedSaves;
            File parent = target.getParentFile();
            long required = knownSize + (reserveWorkingSpace ? WORKING_SPACE : 0);
            if (parent.getUsableSpace() < required) {
                throw new IOException("There is insufficient storage for the installation.");
            }
            checkCancelled();
            staging = Files.createTempDirectory(parent.toPath(), "Game-staging-").toFile();
            game = new File(staging, "Game");
            windowsSaves = new File(staging, "WindowsSaves");
            progress = new ImportProgress(0, total, false);
        }

        void write(String path, InputStream input, long length, long offset,
                   boolean completeFile, long expectedCrc) throws IOException {
            checkCancelled();
            boolean save = SaveTransfers.includedFvhdSavePath(path) != null;
            File output = save ? new File(windowsSaves, new File(path).getName()) : new File(game, path);
            Files.createDirectories(output.getParentFile().toPath());
            if (offset == 0) Files.createFile(output.toPath());
            CRC32 crc = expectedCrc >= 0 ? new CRC32() : null;
            long bytes = 0;
            try (RandomAccessFile file = new RandomAccessFile(output, "rw")) {
                if (file.length() != offset) throw new IOException("The uploaded file position does not match.");
                file.seek(offset);
                while (length < 0 || bytes < length) {
                    checkCancelled();
                    int limit = length < 0 ? buffer.length : (int) Math.min(buffer.length, length - bytes);
                    int count = input.read(buffer, 0, limit);
                    if (count < 0) break;
                    if (count == 0) continue;
                    if (save && count > SaveTransfers.MAX_IMPORT_BYTES - offset - bytes) throw new IncludedSaveTooLarge();
                    if (count > GameInstallPlan.BYTE_LIMIT - copied - bytes) {
                        throw new IOException("The selected game files are too large.");
                    }
                    file.write(buffer, 0, count);
                    if (crc != null) crc.update(buffer, 0, count);
                    bytes += count;
                    if (copied + bytes - progress.copied >= 1024 * 1024) {
                        progress = new ImportProgress(copied + bytes, total, false);
                    }
                }
                if ((length >= 0 && bytes != length)
                        || (completeFile && input.read() != -1)
                        || (crc != null && crc.getValue() != expectedCrc)
                        || (completeFile && offset + bytes == 0 && !save && !optionalResource(path))) {
                    throw new IOException("Incomplete or damaged copy of " + path + ".");
                }
                file.getFD().sync();
            } catch (IOException error) {
                // Let a browser retry an interrupted chunk from the same verified offset.
                if (offset == 0) Files.deleteIfExists(output.toPath());
                else try (RandomAccessFile file = new RandomAccessFile(output, "rw")) {
                    file.setLength(offset);
                }
                progress = new ImportProgress(copied, total, false);
                throw error;
            }
            copied += bytes;
            progress = new ImportProgress(copied, total, false);
        }

        SaveTransfers.IncludedImport finish(File filesDir) throws IOException {
            if (total >= 0 && copied != total) throw new IOException("Some game files are still missing.");
            progress = new ImportProgress(copied, total, true);
            File[] archives = game.listFiles(file -> file.isFile() && file.getName().endsWith(".arc"));
            if (archives != null) for (File archive : archives) {
                checkCancelled();
                validateArchive(archive);
            }
            Installation installation = inspect(game);
            if (!installation.ready()) throw new IOException(installation.problem());
            checkCancelled();
            activate(game, target);
            File previous = previousInstallation(target);
            if (previous.exists()) clean(previous);
            if (installation.edition().endsWith("Full Voice HD")) {
                return SaveTransfers.importIncludedFvhd(filesDir, installation.english(), windowsSaves, skippedSaves);
            }
            return SaveTransfers.IncludedImport.EMPTY;
        }

        @Override
        public void close() {
            if (staging.exists()) clean(staging);
        }
    }

    private static File previousInstallation(File target) {
        return new File(target.getParentFile(), "Game-previous");
    }

    static synchronized void recoverInstallation(File target) {
        if (target != null && !target.exists()) {
            File previous = previousInstallation(target);
            if (previous.exists()) previous.renameTo(target);
        }
        if (target != null && !importing.get()) {
            File[] stale = target.getParentFile().listFiles((dir, name) -> name.matches("Game-staging-[0-9]+"));
            if (stale != null) for (File folder : stale) clean(folder);
        }
    }

    private static synchronized void activate(File staged, File target) throws IOException {
        recoverInstallation(target);
        File previous = previousInstallation(target);
        if (previous.exists()) {
            if (!target.exists()) {
                throw new IOException("Could not restore the previous installation.");
            }
            clean(previous);
            if (previous.exists()) throw new IOException("Could not retire the previous installation copy.");
        }
        if (target.exists() && !target.renameTo(previous)) {
            throw new IOException("Could not move the previous installation.");
        }
        if (!staged.renameTo(target)) {
            recoverInstallation(target);
            throw new IOException("Cannot activate the imported installation.");
        }
    }

    private static void validateArchive(File file) throws IOException {
        try (RandomAccessFile archive = new RandomAccessFile(file, "r")) {
            // Frontwing includes a zero-filled 10 MB marker in patch 2.0.
            if (file.getName().equals("data99000.arc") && archive.length() == 10_000_000) {
                byte[] zeroes = new byte[64 * 1024];
                boolean marker = true;
                while (archive.getFilePointer() < archive.length() && marker) {
                    int count = archive.read(zeroes);
                    for (int i = 0; i < count && marker; i++) {
                        marker = zeroes[i] == 0;
                    }
                }
                if (marker) return;
                archive.seek(0);
            }
            byte[] magic = new byte[12];
            archive.readFully(magic);
            if (!new String(magic, StandardCharsets.US_ASCII).equals("BURIKO ARC20")) {
                throw new IOException("Unsupported game archive " + file.getName() + ".");
            }
            long count = Integer.toUnsignedLong(Integer.reverseBytes(archive.readInt()));
            long dataStart = 16 + 128 * count;
            long length = archive.length();
            if (count == 0 || count > 65_536 || dataStart > length) {
                throw new IOException("Invalid index in " + file.getName() + ".");
            }
            byte[] records = new byte[(int) (count * 128)];
            archive.readFully(records);
            ByteBuffer index = ByteBuffer.wrap(records).order(ByteOrder.LITTLE_ENDIAN);
            for (int position = 96; position < records.length; position += 128) {
                long offset = Integer.toUnsignedLong(index.getInt(position));
                long size = Integer.toUnsignedLong(index.getInt(position + 4));
                if (dataStart + offset + size > length) {
                    throw new IOException("Truncated entry in " + file.getName() + ".");
                }
            }
        } catch (EOFException error) {
            throw new IOException("Incomplete game archive " + file.getName() + ".", error);
        }
    }

    private static void clean(File path) {
        File[] children = Files.isDirectory(path.toPath(), LinkOption.NOFOLLOW_LINKS) ? path.listFiles() : null;
        if (children != null) {
            for (File child : children) {
                clean(child);
            }
        }
        path.delete();
    }
}
