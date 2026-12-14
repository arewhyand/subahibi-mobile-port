/* SPDX-License-Identifier: GPL-2.0-only */
package org.subahibi.mobile;

import android.app.Activity;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.provider.OpenableColumns;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Comparator;
import java.util.List;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import java.util.stream.Collectors;
import java.util.stream.Stream;

/** Handles file access for the engine's Save Transfers page. */
final class SaveTransfers {
    static final int DOCUMENT_REQUEST = 251;
    private static final int LIST_SLOTS = 1, PICK_SLOT = 2, PICK_PROGRESS = 3, EXPORT_SLOT = 4,
            EXPORT_PROGRESS = 5, EXPORT_RECOVERY = 6, ERASE = 7, COMMIT_SLOT = 8,
            COMMIT_PROGRESS = 9, CANCEL_IMPORT = 10, LIST_IMPORT_SLOTS = 11, OVERWRITE_SLOT = 12;
    private static final int VALIDATE = 0, IMPORT = 1, REPLACE_PROGRESS = 2, IMPORT_INCLUDED_FVHD = 3, REPLACE_SLOT = 4;
    static final long MAX_IMPORT_BYTES = 64 * 1024 * 1024;
    private static final String FVHD_SLOT_PREFIX = "SubarashikihibiHD";
    private static final String DATABASE = "BGI.gdb", RECOVERY = "BGI.gdb.before-import";
    private static final String[] PROFILES = {"fvhd-en", "fvhd-ja", "steam-en", "steam-full-en"};
    private static final String[] LABELS = {
        "English Full Voice HD", "Japanese Full Voice HD", "English Steam", "English Steam with Full Content Patch"
    };
    private static final Pattern SLOT = Pattern.compile(
            "Subarashikihibi(HD|ENG)([0-9]{3})\\.sud", Pattern.CASE_INSENSITIVE);
    private static final Pattern PREVIEW = Pattern.compile(
            "preview-(?:fvhd-en(?:-keyconfig|-bonus-reading|-route-choice|-completed|-first-chapter|-fresh|-reading)?|"
            + "fvhd-ja|steam(?:-full)?-en(?:-reading|-extras|-route|-keyconfig)?)");

    private static native int[] nativeTakeRequest();
    private static native String[] nativeProfileInfo();
    private static native void nativeSetSlots(int[] slots);
    private static native void nativeImportReady(String name);
    private static native void nativeSlotImported(int slot);
    private static native void nativeFinish(String status);
    private static native int nativeTransfer(int action, String folder, String profile, String source, String name, int slot);
    private static native int nativeExportSlot(String folder, String profile, String source, String destination);
    private static native boolean nativeClaimOfflineTransfer();
    private static native void nativeReleaseOfflineTransfer();

    private final PlayerActivity player;
    private Picker picker;
    private PendingImport stagedImport;
    private boolean closed;

    // The exported launcher can resume only an operation explicitly approved in
    // the engine. No intent extras can create or modify an offline operation.
    private static OfflineWork pendingOffline;

    SaveTransfers(PlayerActivity player) { this.player = player; }

    private record Picker(int command, Scope scope, String profile, File exportSource) {}
    private record PendingImport(String profile, String name, File source, boolean progress) {}

    private record Scope(File filesDir, String activeProfile, String previewAlias) {
        String profile(int index) throws IOException {
            if (index == 0) return activeProfile;
            if (previewAlias != null || index < 1 || index > PROFILES.length) {
                throw new IOException("Invalid save profile.");
            }
            return PROFILES[index - 1];
        }

        File folder(String profile) throws IOException {
            File root = new File(filesDir, previewAlias == null ? profile : previewAlias);
            if (profileIndex(profile) < 0 || (previewAlias != null && !activeProfile.equals(profile))
                    || Files.isSymbolicLink(root.toPath()) || Files.isSymbolicLink(new File(root, "UserData").toPath())) {
                throw new IOException("The save profile could not be verified.");
            }
            return root;
        }

        String writableFolder(String profile) throws IOException {
            Path directory = folder(profile).toPath();
            Files.createDirectories(directory);
            return directory.toString();
        }
    }

    private Scope scope() throws IOException {
        String[] current = nativeProfileInfo();
        if (current == null || profileIndex(current[0]) < 0) throw new IOException("The save profile is unavailable.");
        String alias = current[2].isEmpty() ? null : current[1];
        if (alias != null && (!PREVIEW.matcher(alias).matches() || !(alias.equals("preview-" + current[0])
                || alias.startsWith("preview-" + current[0] + "-")))) {
            throw new IOException("The preview profile could not be verified.");
        }
        return new Scope(player.getFilesDir(), current[0], alias);
    }

    void poll() {
        if (closed) return;
        int[] request = nativeTakeRequest();
        if (request == null) return;
        try {
            Scope scope = scope();
            String profile = scope.profile(request[1]);
            switch (request[0]) {
                case LIST_SLOTS:
                case LIST_IMPORT_SLOTS:
                    worker(() -> {
                        int[] slots = slots(scope, profile);
                        player.runOnUiThread(() -> {
                            if (!closed) nativeSetSlots(slots);
                        });
                    });
                    break;
                case PICK_SLOT:
                case PICK_PROGRESS:
                    discardImport();
                    openPicker(new Picker(request[0], scope, profile, null),
                            new Intent(Intent.ACTION_OPEN_DOCUMENT).setType("*/*"));
                    break;
                case EXPORT_SLOT:
                    export(scope, profile, slotFile(scope, profile, request[2]), false);
                    break;
                case EXPORT_PROGRESS:
                case EXPORT_RECOVERY:
                    boolean recovery = request[0] == EXPORT_RECOVERY;
                    export(scope, profile, new File(scope.folder(profile), recovery ? RECOVERY : DATABASE), recovery);
                    break;
                case ERASE:
                    beginOffline(new OfflineWork(scope, null));
                    break;
                case COMMIT_SLOT:
                case OVERWRITE_SLOT:
                case COMMIT_PROGRESS:
                    commit(scope, profile, request[0], request[2]);
                    break;
                case CANCEL_IMPORT:
                    discardImport();
                    nativeFinish(null);
                    break;
                default:
                    nativeFinish("Unknown transfer action.");
                    break;
            }
        } catch (Exception error) {
            nativeFinish(errorMessage(error));
        }
    }

    private void openPicker(Picker next, Intent intent) {
        picker = next;
        try {
            player.startActivityForResult(intent.addCategory(Intent.CATEGORY_OPENABLE), DOCUMENT_REQUEST);
        } catch (RuntimeException error) {
            picker = null;
            nativeFinish("Android Files could not be opened.");
        }
    }

    private void export(Scope scope, String profile, File file, boolean recovery) throws IOException {
        if (!Files.isRegularFile(file.toPath(), LinkOption.NOFOLLOW_LINKS)) {
            throw new IOException(recovery ? "No recovery copy to export."
                    : (DATABASE.equals(file.getName()) ? "No global progress to export." : "That save is unavailable."));
        }
        openPicker(new Picker(EXPORT_SLOT, scope, profile, file), new Intent(Intent.ACTION_CREATE_DOCUMENT)
                .setType("application/octet-stream").putExtra(Intent.EXTRA_TITLE, recovery ? DATABASE : file.getName()));
    }

    void onDocumentResult(int result, Intent data) {
        Picker selected = picker;
        picker = null;
        if (selected == null || closed) return;
        if (result != Activity.RESULT_OK || data == null || data.getData() == null) {
            nativeFinish(null);
            return;
        }
        Uri uri = data.getData();
        if (selected.exportSource() != null) worker(() -> writeExport(selected, uri));
        else worker(() -> stageImport(selected, uri));
    }

    private String displayName(Uri uri) throws IOException {
        try (Cursor rows = player.getContentResolver().query(uri, new String[] { OpenableColumns.DISPLAY_NAME },
                null, null, null)) {
            if (rows != null && rows.moveToFirst() && !rows.isNull(0)) return rows.getString(0);
        }
        throw new IOException("The selected file has no filename.");
    }

    private void stageImport(Picker selected, Uri uri) throws IOException {
        boolean progress = selected.command() == PICK_PROGRESS;
        String name = displayName(uri);
        if (progress ? !DATABASE.equalsIgnoreCase(name) : !name.toLowerCase(Locale.ROOT).endsWith(".sud")) {
            throw new IOException(progress ? "Choose a file named BGI.gdb." : "Choose a .sud save for this edition.");
        }
        File candidate = File.createTempFile("save-transfer-", ".tmp", player.getCacheDir());
        boolean accepted = false;
        try {
            try (InputStream in = player.getContentResolver().openInputStream(uri);
                 OutputStream out = Files.newOutputStream(candidate.toPath())) {
                if (in == null) throw new IOException("The selected file could not be opened.");
                copy(in, out, MAX_IMPORT_BYTES);
            }
            if (nativeTransfer(VALIDATE, selected.scope().folder(selected.profile()).getAbsolutePath(),
                    selected.profile(), candidate.getAbsolutePath(), name, -1) != 1) {
                throw new IOException("The file is invalid or incompatible with " + label(selected.profile()) + ".");
            }
            player.runOnUiThread(() -> {
                if (closed) candidate.delete();
                else {
                    stagedImport = new PendingImport(selected.profile(), name, candidate, progress);
                    nativeImportReady(name);
                }
            });
            accepted = true;
        } finally {
            if (!accepted) candidate.delete();
        }
    }

    private void commit(Scope scope, String profile, int action, int slot) throws IOException {
        boolean progress = action == COMMIT_PROGRESS;
        PendingImport selected = stagedImport;
        if (selected == null || !selected.profile().equals(profile) || selected.progress() != progress) {
            discardImport();
            throw new IOException("Select the file again before importing.");
        }
        stagedImport = null;
        if (progress) {
            beginOffline(new OfflineWork(scope, selected));
            return;
        }
        worker(() -> {
            boolean keepCandidate = false;
            try {
                int result = nativeTransfer(action == OVERWRITE_SLOT ? REPLACE_SLOT : IMPORT, scope.writableFolder(profile), profile,
                        selected.source().getAbsolutePath(), selected.name(), slot);
                if (result == -1) {
                    int[] occupied = slots(scope, profile);
                    player.runOnUiThread(() -> {
                        if (closed) selected.source().delete();
                        else {
                            stagedImport = selected;
                            nativeSetSlots(occupied);
                        }
                    });
                    keepCandidate = true;
                } else if (result == 1) {
                    player.runOnUiThread(() -> {
                        if (!closed) nativeSlotImported(slot);
                    });
                } else {
                    throw new IOException("Import failed. Existing slots are intact.");
                }
            } finally {
                if (!keepCandidate) selected.source().delete();
            }
        });
    }

    private void writeExport(Picker selected, Uri uri) throws IOException {
        File file = selected.exportSource();
        Path input = file.toPath();
        Path staging = null;
        try {
            if (slotNumber(selected.profile(), file.getName()) >= 0) {
                staging = Files.createTempDirectory(player.getCacheDir().toPath(), "save-export-");
                input = staging.resolve(file.getName());
                if (nativeExportSlot(selected.scope().folder(selected.profile()).getAbsolutePath(),
                        selected.profile(), file.getAbsolutePath(), staging.toString()) != 1) {
                    throw new IOException("The numbered save could not be exported.");
                }
            }
            try (InputStream in = Files.newInputStream(input, LinkOption.NOFOLLOW_LINKS);
                 OutputStream out = player.getContentResolver().openOutputStream(uri, "w")) {
                if (out == null) throw new IOException("The destination could not be opened.");
                copy(in, out, Long.MAX_VALUE);
            }
        } finally {
            if (staging != null) {
                Files.deleteIfExists(input);
                Files.deleteIfExists(staging);
            }
        }
        report(RECOVERY.equals(file.getName()) ? "Exported the recovery copy as BGI.gdb."
                : "Exported " + file.getName() + ".");
    }

    private static int[] slots(Scope scope, String profile) throws IOException {
        File[] files = slotFiles(scope, profile);
        if (files == null) return new int[0];
        return Arrays.stream(files).mapToInt(file -> slotNumber(profile, file.getName())).distinct().sorted().toArray();
    }

    private static File slotFile(Scope scope, String profile, int index) throws IOException {
        File[] files = slotFiles(scope, profile);
        if (files != null) {
            for (File file : files) {
                if (slotNumber(profile, file.getName()) == index) return file;
            }
        }
        throw new IOException("That save is unavailable.");
    }

    private static File[] slotFiles(Scope scope, String profile) throws IOException {
        return new File(scope.folder(profile), "UserData").listFiles(file -> slotNumber(profile, file.getName()) >= 0
                && Files.isRegularFile(file.toPath(), LinkOption.NOFOLLOW_LINKS));
    }

    private static int slotNumber(String profile, String name) {
        Matcher match = SLOT.matcher(name);
        return match.matches() && (profile.startsWith("steam-") ? "ENG" : "HD").equalsIgnoreCase(match.group(1))
                ? Integer.parseInt(match.group(2)) : -1;
    }

    /** Only the installed edition can supply its original Windows FVHD files during Game Setup. */
    static String includedFvhdSavePath(String path) {
        if (DATABASE.equalsIgnoreCase(path) || ("UserData/" + DATABASE).equalsIgnoreCase(path)) return DATABASE;
        String[] components = path.split("/", -1);
        if (components.length != 2 || !components[0].equalsIgnoreCase("UserData")) return null;
        Matcher match = SLOT.matcher(components[1]);
        if (!match.matches() || !match.group(1).equalsIgnoreCase("HD")) return null;
        return "UserData/" + FVHD_SLOT_PREFIX + match.group(2) + ".sud";
    }

    record IncludedImport(int imported, int skipped) {
        static final IncludedImport EMPTY = new IncludedImport(0, 0);
    }

    /**
     * The source profile comes from the enclosing installation after archive validation.
     * The Windows filenames do not independently distinguish English from Japanese FVHD.
     * Installation never invokes the replace-progress action and refuses occupied files.
     */
    static IncludedImport importIncludedFvhd(File filesDir, boolean english, File staged, int skipped) {
        File[] candidates = staged.listFiles();
        if (candidates == null || candidates.length == 0) return new IncludedImport(0, skipped);
        if (filesDir == null || !nativeClaimOfflineTransfer()) return new IncludedImport(0, skipped + candidates.length);
        int imported = 0;
        try {
            String profile = english ? "fvhd-en" : "fvhd-ja";
            Scope scope = new Scope(filesDir, profile, null);
            String folder = scope.writableFolder(profile);
            for (File candidate : candidates) {
                if (nativeTransfer(IMPORT_INCLUDED_FVHD, folder, profile, candidate.getAbsolutePath(), candidate.getName(), -1) == 1) {
                    imported++;
                }
            }
        } catch (IOException | SecurityException ignored) {
            // The validated game is already available. The player can retry these files in Save Transfers.
        } finally {
            nativeReleaseOfflineTransfer();
        }
        return new IncludedImport(imported, skipped + candidates.length - imported);
    }

    private void beginOffline(OfflineWork work) throws IOException {
        if (pendingOffline != null) {
            if (work.replacement() != null) work.replacement().source().delete();
            throw new IOException("Another save transfer is still running.");
        }
        pendingOffline = work;
        player.closeForSaveTransfer();
    }

    static OfflineWork takeOfflineWork() {
        OfflineWork work = pendingOffline;
        pendingOffline = null;
        return work;
    }

    record OfflineWork(Scope scope, PendingImport replacement) {
        String run() {
            boolean claimed = false;
            try {
                for (int attempt = 0; attempt < 100 && !(claimed = nativeClaimOfflineTransfer()); ++attempt) {
                    Thread.sleep(50);
                }
                if (!claimed) return "Close the running game and try the transfer again.";
                if (replacement == null) {
                    eraseProfiles(scope);
                    return "Saves, progress and settings erased.";
                }
                String profile = replacement.profile();
                boolean existing = Files.isRegularFile(new File(scope.folder(profile), DATABASE).toPath(),
                        LinkOption.NOFOLLOW_LINKS);
                if (nativeTransfer(REPLACE_PROGRESS, scope.writableFolder(profile), profile,
                        replacement.source().getAbsolutePath(), DATABASE, -1) != 1) {
                    return "Global progress could not be replaced.";
                }
                return "Imported global progress for " + label(profile) + "."
                        + (existing ? " Previous progress was kept as a recovery copy." : "");
            } catch (Exception error) {
                return errorMessage(error);
            } finally {
                if (replacement != null) replacement.source().delete();
                if (claimed) nativeReleaseOfflineTransfer();
            }
        }
    }

    private static void eraseProfiles(Scope scope) throws IOException {
        Path root = scope.filesDir().toPath();
        File[] aliases = scope.filesDir().listFiles((dir, name) -> scope.previewAlias() == null
                ? profileIndex(name) >= 0 : PREVIEW.matcher(name).matches());
        if (aliases == null) throw new IOException("The save profiles could not be listed.");
        if (aliases.length == 0) return;
        Path quarantine = Files.createTempDirectory(root, scope.previewAlias() == null ? ".erase-profiles-" : ".erase-preview-");
        List<Path> moved = new ArrayList<>();
        try {
            for (File alias : aliases) {
                Path profile = alias.toPath();
                if (!Files.isDirectory(profile, LinkOption.NOFOLLOW_LINKS)) {
                    throw new IOException("A save profile could not be verified.");
                }
                Path staged = quarantine.resolve(profile.getFileName());
                Files.move(profile, staged, StandardCopyOption.ATOMIC_MOVE);
                moved.add(staged);
            }
        } catch (IOException failure) {
            for (Path staged : moved) {
                try { Files.move(staged, root.resolve(staged.getFileName()), StandardCopyOption.ATOMIC_MOVE); }
                catch (IOException restore) { failure.addSuppressed(restore); }
            }
            if (failure.getSuppressed().length == 0) Files.deleteIfExists(quarantine);
            throw new IOException(failure.getSuppressed().length == 0 ? "Erase failed. Profiles were restored."
                    : "Erase was interrupted. Some data remains in app recovery storage.", failure);
        }
        List<Path> entries;
        try (Stream<Path> paths = Files.walk(quarantine)) {
            entries = paths.sorted(Comparator.reverseOrder()).collect(Collectors.toList());
        }
        for (Path entry : entries) Files.delete(entry);
    }

    void close() {
        closed = true;
        discardImport();
    }

    private void discardImport() {
        if (stagedImport != null) stagedImport.source().delete();
        stagedImport = null;
    }

    private interface Work { void run() throws Exception; }

    private void worker(Work task) {
        new Thread(() -> {
            try { task.run(); }
            catch (Exception error) { report(errorMessage(error)); }
        }, "save-transfer").start();
    }

    private void report(String status) {
        player.runOnUiThread(() -> {
            if (!closed) nativeFinish(status);
        });
    }

    private static int profileIndex(String profile) { return Arrays.asList(PROFILES).indexOf(profile); }
    private static String label(String profile) { return LABELS[profileIndex(profile)]; }

    private static String errorMessage(Exception error) {
        return error.getMessage() == null ? "The transfer failed." : error.getMessage();
    }

    private static void copy(InputStream in, OutputStream out, long limit) throws IOException {
        byte[] buffer = new byte[32 * 1024];
        long written = 0;
        for (int count; (count = in.read(buffer)) != -1;) {
            written += count;
            if (written > limit) throw new IOException("The selected file is too large.");
            out.write(buffer, 0, count);
        }
    }
}
