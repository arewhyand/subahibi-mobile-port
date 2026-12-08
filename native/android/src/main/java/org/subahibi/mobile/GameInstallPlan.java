/* SPDX-License-Identifier: GPL-2.0-only */
package org.subahibi.mobile;

import java.io.IOException;
import java.text.Normalizer;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

/** The staged files and original input indices common to ZIP and browser imports. */
final class GameInstallPlan {
    static final int FILE_LIMIT = 20_000;
    static final long BYTE_LIMIT = 48L * 1024 * 1024 * 1024;
    private static final List<String> BOOT = Arrays.asList("system.arc", "sysprg.arc", "sysgrp.arc", "data01000.arc");

    record Input(int index, String path, long size, boolean directory) {}
    record Item(int index, String path, long size) {}
    record Plan(String edition, List<Item> files, long bytes, int skippedSaves) {}

    private GameInstallPlan() {}

    static Plan inspect(List<Input> inputs) throws IOException {
        if (inputs.isEmpty() || inputs.size() > FILE_LIMIT) {
            throw new IOException("Choose files for one Subahibi installation.");
        }

        Map<String, String> spellings = new HashMap<>();
        Set<String> filePaths = new HashSet<>();
        Set<String> directoryPaths = new HashSet<>();
        Set<String> explicitPaths = new HashSet<>();
        Set<String> possibleRoots = new HashSet<>();
        long expanded = 0;
        for (Input input : inputs) {
            String[] parts = pathParts(input.path);
            StringBuilder path = new StringBuilder();
            for (int i = 0; i < parts.length; i++) {
                if (i > 0) path.append('/');
                path.append(parts[i]);
                String found = path.toString();
                String key = pathKey(found);
                String old = spellings.putIfAbsent(key, found);
                if (old != null && !old.equals(found)) {
                    throw new IOException("Game files contain conflicting names.");
                }
                boolean last = i + 1 == parts.length;
                if (last && !explicitPaths.add(key)) {
                    throw new IOException("Game files contain conflicting names.");
                }
                boolean isFile = last && !input.directory;
                if (isFile ? directoryPaths.contains(key) : filePaths.contains(key)) {
                    throw new IOException("Game files contain conflicting names.");
                }
                if (isFile) filePaths.add(key);
                else directoryPaths.add(key);
            }
            if (input.size < 0 || input.size > BYTE_LIMIT - expanded || (input.directory && input.size != 0)) {
                throw new IOException("The selected game files are too large.");
            }
            expanded += input.size;
            if (!input.directory && parts[parts.length - 1].equalsIgnoreCase("system.arc") && !hidden(parts)) {
                String original = path.toString();
                possibleRoots.add(original.substring(0, original.length() - "system.arc".length()));
            }
        }

        String root = null;
        for (String candidate : possibleRoots) {
            if (!BOOT.stream().allMatch(name -> filePaths.contains(pathKey(candidate + name)))) continue;
            if (root != null) throw new IOException("More than one installation was found. Choose an edition folder.");
            root = candidate;
        }
        if (root == null) throw new IOException("Choose a folder or ZIP containing system.arc and the other game archives.");

        List<Item> files = new ArrayList<>();
        Set<String> outputs = new HashSet<>();
        long total = 0;
        for (Input input : inputs) {
            if (input.directory || !input.path.startsWith(root)) continue;
            String output = resourcePath(input.path.substring(root.length()));
            if (output == null) continue;
            if (!outputs.add(pathKey(output))) throw new IOException("Game files contain conflicting names.");
            files.add(new Item(input.index, output, input.size));
            total += input.size; // The expanded-size check includes ignored entries and prevents overflow.
        }
        String edition = editionFor(outputs);
        int skippedSaves = 0;
        if (outputs.contains("data02920.arc")) {
            for (Input input : inputs) {
                if (input.directory || !input.path.startsWith(root)) continue;
                String output = SaveTransfers.includedFvhdSavePath(input.path.substring(root.length()));
                if (output == null) continue;
                if (!outputs.add(pathKey(output))) throw new IOException("Game files contain conflicting names.");
                if (input.size == 0 || input.size > SaveTransfers.MAX_IMPORT_BYTES) {
                    skippedSaves++;
                    continue;
                }
                files.add(new Item(input.index, output, input.size));
                total += input.size;
            }
        }
        return new Plan(edition, Collections.unmodifiableList(files), total, skippedSaves);
    }

    // Preliminary classification for the source list. GameImport.inspect fingerprints
    // the bootstrap and archives after transfer and determines the authoritative edition.
    private static String editionFor(Set<String> paths) {
        boolean translated = paths.contains("ipl._bp") || paths.stream()
                .anyMatch(path -> path.startsWith("script/cvtd/") || path.startsWith("graphic/cvtd/"));
        if (paths.contains("data02920.arc") || translated) {
            return translated ? "English Full Voice HD" : "Japanese Full Voice HD";
        }
        return paths.contains("data99000.arc") || paths.contains("data02992.arc")
                ? "English Steam with Full Content Patch" : "English Steam";
    }

    private static String[] pathParts(String path) throws IOException {
        if (path == null || path.length() > 1024) throw new IOException("A game file has an unsupported path.");
        String[] parts = path.split("/", -1);
        if (parts.length > 16) throw new IOException("A game file has an unsupported path.");
        for (String part : parts) {
            if (part.isEmpty() || part.length() > 255 || part.equals(".") || part.equals("..")
                    || part.endsWith(".") || part.endsWith(" ") || part.codePoints().anyMatch(
                    ch -> Character.isISOControl(ch) || "\\<>:\"|?*".indexOf(ch) >= 0)) {
                throw new IOException("A game file has an unsupported path.");
            }
        }
        return parts;
    }

    private static String pathKey(String path) {
        return Normalizer.normalize(path, Normalizer.Form.NFC).toLowerCase(Locale.ROOT);
    }

    private static boolean hidden(String[] parts) {
        for (String part : parts) {
            if (part.startsWith(".") || part.equalsIgnoreCase("__MACOSX")) return true;
        }
        return false;
    }

    private static String resourcePath(String relative) {
        String[] parts = relative.split("/");
        if (hidden(parts)) return null;
        String name = parts[parts.length - 1].toLowerCase(Locale.ROOT);
        if (parts.length == 1 && (name.matches("[a-z0-9]+\\.arc") || name.equals("ipl._bp") || name.equals("extra"))) {
            return name;
        }
        if (parts.length == 1 || (parts.length == 2 && parts[0].equalsIgnoreCase("fonts"))) {
            return switch (name) {
                case "msgothic.ttc" -> "msgothic.ttc";
                case "ms-gothic.ttf" -> "MS-Gothic.ttf";
                case "consola.ttf", "consolas.ttf" -> "consola.ttf";
                default -> null;
            };
        }
        if (parts.length == 3 && parts[1].equalsIgnoreCase("CVTD") && parts[2].matches("[\\p{L}\\p{N}._ -]+")) {
            if (parts[0].equalsIgnoreCase("Script")) return "Script/CVTD/" + parts[2];
            if (parts[0].equalsIgnoreCase("Graphic")) return "Graphic/CVTD/" + parts[2];
        }
        return null;
    }
}
