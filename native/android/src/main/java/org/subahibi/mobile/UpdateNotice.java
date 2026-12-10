/* SPDX-License-Identifier: GPL-2.0-only */
package org.subahibi.mobile;

import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.net.Uri;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.URL;
import java.util.Locale;
import javax.net.ssl.HttpsURLConnection;

final class UpdateNotice {
    private static final String PAGE = "https://github.com/arewhyand/subahibi-mobile-port/releases/tag/";
    private static final String ENDPOINT = "https://api.github.com/repos/arewhyand/subahibi-mobile-port/releases/latest";
    private static final int MAX_RESPONSE = 256 * 1024;
    private final PlayerActivity activity;
    private final SharedPreferences preferences;
    private boolean checked;
    private Release pending;

    private static native int nativeLatestBuild(String current, String tag, String asset);
    private static native int nativePublicBuild();

    private static final class Release {
        final String tag, notes, installed;
        final int build;

        Release(String tag, String notes, String installed, int build) {
            this.tag = tag;
            this.notes = notes;
            this.installed = installed;
            this.build = build;
        }
    }

    UpdateNotice(PlayerActivity activity) {
        this.activity = activity;
        preferences = activity.getSharedPreferences("release-notices", PlayerActivity.MODE_PRIVATE);
    }

    void onPresentation(int chapter) {
        // The exact base identity is the inert screen used by transitions.
        if ((chapter & 0xf0000000) != 0x50000000 || chapter == 0x50000000 ||
                !activity.hasWindowFocus() || activity.isFinishing() || activity.isDestroyed()) return;
        if (!checked) {
            checked = true;
            final String installed;
            try {
                installed = activity.getPackageManager().getPackageInfo(activity.getPackageName(), 0).versionName;
            } catch (PackageManager.NameNotFoundException ignored) {
                return;
            }
            if (installed == null) return;
            new Thread(() -> {
                Release release = fetch(installed);
                if (release != null) activity.runOnUiThread(() -> pending = release);
            }, "release-check").start();
        }
        if (pending != null) {
            Release release = pending;
            pending = null;
            String key = release.tag + "#" + release.build;
            if (!key.equals(preferences.getString("ignored", ""))) show(release, key);
        }
    }

    private static Release fetch(String installed) {
        HttpsURLConnection connection = null;
        try {
            connection = (HttpsURLConnection) new URL(ENDPOINT).openConnection();
            connection.setConnectTimeout(5000);
            connection.setReadTimeout(5000);
            connection.setInstanceFollowRedirects(false);
            connection.setRequestProperty("Accept", "application/vnd.github+json");
            if (connection.getResponseCode() != 200) return null;
            JSONObject release;
            try (InputStream input = connection.getInputStream()) {
                ByteArrayOutputStream body = new ByteArrayOutputStream();
                byte[] chunk = new byte[4096];
                int length;
                while ((length = input.read(chunk)) != -1) {
                    if (body.size() + length > MAX_RESPONSE) return null;
                    body.write(chunk, 0, length);
                }
                release = new JSONObject(body.toString("UTF-8"));
            }
            if (release.optBoolean("draft") || release.optBoolean("prerelease")) return null;
            String tag = release.getString("tag_name");
            JSONArray assets = release.getJSONArray("assets");
            int build = 0;
            for (int i = 0; i < assets.length(); ++i) {
                JSONObject asset = assets.getJSONObject(i);
                if ("uploaded".equals(asset.optString("state")))
                    build = Math.max(build, nativeLatestBuild(installed, tag, asset.getString("name")));
            }
            String notes = release.isNull("body") ? "" : release.optString("body").trim();
            return build > 0 ? new Release(tag, notes, installed, build) : null;
        } catch (IOException | JSONException ignored) {
            return null;
        } finally {
            if (connection != null) connection.disconnect();
        }
    }

    private void show(Release release, String key) {
        boolean japanese = "ja".equals(Locale.getDefault().getLanguage());
        String version = release.tag.split("-")[0].replaceFirst("^v", "");
        String message = (japanese ? "現在のバージョン " : "Installed version ") + release.installed +
                " · Build " + nativePublicBuild() + "\n" +
                (japanese ? "最新バージョン " : "Available version ") + version + " · Build " + release.build;
        if (!release.notes.isEmpty()) {
            String notes = release.notes;
            int count = notes.codePointCount(0, notes.length());
            if (count > 900) notes = notes.substring(0, notes.offsetByCodePoints(0, 900)).trim() + "…";
            message += "\n\n" + (japanese ? "更新内容" : "What’s new") + "\n" + notes;
        }
        new AlertDialog.Builder(activity)
                .setTitle(japanese ? "アップデートがあります" : "Update available")
                .setMessage(message)
                .setPositiveButton(japanese ? "リリースを見る" : "View Release", (dialog, button) -> {
                    try {
                        activity.startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(PAGE + release.tag)));
                    } catch (ActivityNotFoundException ignored) { }
                })
                .setNegativeButton(japanese ? "閉じる" : "Close", null)
                .setNeutralButton(japanese ? "この更新を再表示しない" : "Don't remind me again",
                        (dialog, button) -> preferences.edit().putString("ignored", key).apply())
                .show();
    }
}
