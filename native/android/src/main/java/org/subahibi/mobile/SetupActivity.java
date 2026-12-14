/* SPDX-License-Identifier: GPL-2.0-only */
package org.subahibi.mobile;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.content.UriPermission;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.res.ColorStateList;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.graphics.Insets;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.DocumentsContract;
import android.text.format.Formatter;
import android.view.DisplayCutout;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.function.Consumer;

/**
 * Game Setup. Imports a read-only copy of the player's installation into app storage, reports the
 * inspected edition and content, and starts the game. The preview harness taps the exact "Start" and
 * "Replace game folder" labels, so both stay on screen without scrolling and open their targets directly.
 */
public final class SetupActivity extends Activity {
    static final String EXTRA_SHOW_SETUP = "org.subahibi.mobile.SHOW_SETUP";
    private static final int PICK_GAME = 1;
    private static final int PICK_DIALOGUE_FONT = 2, PICK_SAVE_DATES_FONT = 3, PICK_GAME_ZIP = 4;
    private static final String STATE_FEEDBACK = "importFeedback";
    private static final String STATE_SOURCE = "importSource";
    private static final String STATE_RETRY = "importRetry";
    private static final String STATE_ZIP = "importZip";

    /** Inspected state of the app's game copy, gathered off the UI thread. */
    private record Snapshot(boolean folderExists, GameImport.Installation installation,
                            long installedBytes, long freeBytes, String dialogueFont, String savesFont) {
        boolean ready() { return installation.ready(); }
    }

    /** Colours follow the active edition: Steam's muted blue-gray, FVHD's warm ink on white. */
    private record Palette(int background, int text, int secondary, int accent, int fill, int pressedText,
                           float radius) {
        static final Palette NEUTRAL = new Palette(0xFF101723, 0xFFF5F2ED, 0xFFCCD4E0, 0xFF9AAFCB,
                0xEE182332, 0xFF101723, 5f);
        static final Palette STEAM = new Palette(0xFF0C1925, 0xFFEEF5FA, 0xFFC5D8E4, 0xFF9ACCDD,
                0xE8172E3E, 0xFF0B1B26, 5f);
        static final Palette FVHD = new Palette(0xFF211C2B, 0xFFF9F1EA, 0xFFE3D0CD, 0xFFE0BBB2,
                0xE8322638, 0xFF241C2B, 8f);

        static Palette of(GameImport.Installation installation) {
            String edition = installation == null ? null : installation.edition();
            if (edition == null) return NEUTRAL;
            return edition.contains("Steam") ? STEAM : FVHD;
        }
    }

    private final ExecutorService worker = Executors.newSingleThreadExecutor(runnable -> daemon(runnable, "game-setup-inspect"));
    // Art decoding has its own thread so Start never waits behind it.
    private final ExecutorService artWorker = Executors.newSingleThreadExecutor(runnable -> daemon(runnable, "game-setup-art"));

    private static Thread daemon(Runnable runnable, String name) {
        Thread thread = new Thread(runnable, name);
        thread.setDaemon(true);
        return thread;
    }

    private FrameLayout root;
    private LinearLayout frame;
    private FrameLayout artBox;
    private ImageView art;
    private ImageView titleLogo;
    private View scrim;
    private TextView wordmark;
    private ScrollView panelScroll;
    private LinearLayout panel;
    private LinearLayout status;
    private LinearLayout actions;
    private TextView heading;
    private TextView detail;
    private TextView storage;
    private TextView notes;
    private TextView version;
    private TextView feedback;
    private ProgressBar progress;
    private Button play;
    private Button importGame;
    private Button importZip;
    private Button installPc;
    private Button copyAddress;
    private TextView address;
    private Button retry;
    private Button checkFiles;
    private Button fontOptions;

    private boolean importing;
    private volatile boolean cancellingImport;
    private boolean wifiInstalling;
    private volatile GameWifiInstall wifi;
    private boolean transferringSaves;
    private boolean updatingFonts;
    private boolean launching;
    private boolean resumed;
    private Button controllerPressed;
    private int controllerDevice = -1;

    private int generation;
    private Snapshot snapshot;
    private Palette palette = Palette.NEUTRAL;
    private String artKey;
    private Uri source;
    private boolean sourceIsZip;
    private boolean retryable;
    private WindowInsets lastInsets;

    static File gameFolder(Activity activity) {
        File storage = activity.getExternalFilesDir(null);
        File game = storage == null ? null : new File(storage, "Game");
        GameImport.recoverInstallation(game);
        return game;
    }

    private int dp(float points) {
        return Math.round(points * getResources().getDisplayMetrics().density);
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (state == null && !getIntent().getBooleanExtra(EXTRA_SHOW_SETUP, false)
                && !GameImport.isImporting() && GameImport.inspect(gameFolder(this)).ready()) {
            openPlayer();
            return;
        }
        enableEdgeToEdge(getWindow());

        root = new FrameLayout(this);
        art = new ImageView(this);
        art.setScaleType(ImageView.ScaleType.CENTER_CROP);
        art.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        scrim = new View(this);
        frame = new LinearLayout(this);
        frame.setOrientation(LinearLayout.VERTICAL);
        for (View layer : new View[] {art, scrim, frame}) {
            root.addView(layer, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.MATCH_PARENT));
        }

        artBox = new FrameLayout(this);
        wordmark = new TextView(this);
        wordmark.setText("SubaHibi");
        wordmark.setTypeface(Typeface.create(Typeface.SERIF, Typeface.BOLD));
        wordmark.setGravity(Gravity.CENTER);
        wordmark.setAccessibilityHeading(true);
        artBox.addView(wordmark, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
        titleLogo = new ImageView(this);
        titleLogo.setScaleType(ImageView.ScaleType.FIT_CENTER);
        titleLogo.setVisibility(View.GONE);
        titleLogo.setContentDescription("Original game logo");
        titleLogo.setAccessibilityHeading(true);
        artBox.addView(titleLogo, new FrameLayout.LayoutParams(dp(306), ViewGroup.LayoutParams.MATCH_PARENT, Gravity.CENTER));

        panel = new LinearLayout(this);
        status = new LinearLayout(this);
        status.setOrientation(LinearLayout.VERTICAL);
        actions = new LinearLayout(this);
        actions.setOrientation(LinearLayout.VERTICAL);
        heading = text(24, true);
        heading.setAccessibilityHeading(true);
        detail = text(15, false);
        detail.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        play = button();
        play.setText("Start");
        play.setOnClickListener(view -> launch());
        importGame = button();
        importGame.setText("Import game folder");
        importGame.setOnClickListener(view -> {
            if (importing || GameImport.isImporting()) cancelImport();
            else pickFolder();
        });
        importZip = button();
        importZip.setOnClickListener(view -> confirmReplacement(this::pickZip));
        installPc = button();
        installPc.setOnClickListener(view -> confirmReplacement(this::startWifi));
        copyAddress = button();
        copyAddress.setOnClickListener(view -> copyWifiAddress());
        address = text(15, false);
        address.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_YES);
        retry = button();
        retry.setText("Try again");
        retry.setVisibility(View.GONE);
        retry.setOnClickListener(view -> retryImport());
        progress = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        progress.setIndeterminate(true);
        progress.setVisibility(View.GONE);
        feedback = text(15, false);
        feedback.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        feedback.setVisibility(View.GONE);
        storage = text(14, false);
        notes = text(14, false);
        version = text(13, false);
        checkFiles = button();
        checkFiles.setText("Check files");
        checkFiles.setOnClickListener(view -> {
            showFeedback("Checking game files…");
            inspect(result -> showFeedback(result.ready() ? "Required files found." : result.installation().problem()));
        });

        fontOptions = button();
        fontOptions.setText("Fonts (optional)");
        fontOptions.setOnClickListener(view -> showFontOptions());

        status.addView(heading, wrap(0));
        status.addView(detail, wrap(9));
        status.addView(storage, wrap(12));
        actions.addView(play, buttonParams(0));
        actions.addView(checkFiles, buttonParams(10));
        actions.addView(importGame, buttonParams(10));
        actions.addView(importZip, buttonParams(10));
        actions.addView(installPc, buttonParams(10));
        actions.addView(address, wrap(10));
        actions.addView(copyAddress, buttonParams(10));
        actions.addView(fontOptions, buttonParams(10));
        actions.addView(retry, buttonParams(10));
        actions.addView(progress, wrap(14));
        actions.addView(feedback, wrap(10));
        actions.addView(notes, wrap(14));
        actions.addView(version, wrap(8));
        panel.addView(status);
        panel.addView(actions);

        panelScroll = new ScrollView(this);
        panelScroll.setFillViewport(true);
        panelScroll.setClipToPadding(false);
        panelScroll.addView(panel, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER_VERTICAL));

        frame.addView(artBox);
        frame.addView(panelScroll);

        root.setOnApplyWindowInsetsListener((view, insets) -> {
            lastInsets = insets;
            arrange();
            return insets;
        });
        setContentView(root);

        if (state != null) {
            String saved = state.getString(STATE_SOURCE);
            source = saved == null ? null : Uri.parse(saved);
            retryable = state.getBoolean(STATE_RETRY) && source != null;
            sourceIsZip = state.getBoolean(STATE_ZIP);
        }
        releaseStaleGrants();
        applyPalette();
        // Inspect synchronously once, as before, so Start and the folder button exist in the first frame
        // that accessibility and the preview harness read.
        apply(gather(gameFolder(this)));
        refresh(state == null ? null : state.getString(STATE_FEEDBACK), false);
    }

    @Override
    protected void onStop() {
        super.onStop();
        if (wifiInstalling) cancelImport();
    }

    @Override
    protected void onDestroy() {
        if (wifiInstalling) cancelImport();
        worker.shutdownNow();
        artWorker.shutdownNow();
        super.onDestroy();
    }

    // ---- layout ---------------------------------------------------------------------------------

    private static void enableEdgeToEdge(Window window) {
        window.setStatusBarColor(Color.TRANSPARENT);
        window.setNavigationBarColor(Color.TRANSPARENT);
        if (Build.VERSION.SDK_INT >= 30) {
            window.setDecorFitsSystemWindows(false);
        } else {
            window.getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                    | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
        }
        window.getAttributes().layoutInDisplayCutoutMode =
                WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
    }

    /** Safe-area insets: system bars, gesture-free bars and the display cutout. */
    private int[] safeInsets() {
        int[] safe = new int[4];
        WindowInsets insets = lastInsets;
        if (insets == null) return safe;
        if (Build.VERSION.SDK_INT >= 30) {
            Insets bars = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
            safe[0] = bars.left; safe[1] = bars.top; safe[2] = bars.right; safe[3] = bars.bottom;
        } else {
            safe[0] = insets.getSystemWindowInsetLeft();
            safe[1] = insets.getSystemWindowInsetTop();
            safe[2] = insets.getSystemWindowInsetRight();
            safe[3] = insets.getSystemWindowInsetBottom();
            DisplayCutout cutout = insets.getDisplayCutout();
            if (cutout != null) {
                safe[0] = Math.max(safe[0], cutout.getSafeInsetLeft());
                safe[1] = Math.max(safe[1], cutout.getSafeInsetTop());
                safe[2] = Math.max(safe[2], cutout.getSafeInsetRight());
                safe[3] = Math.max(safe[3], cutout.getSafeInsetBottom());
            }
        }
        return safe;
    }

    /**
     * Portrait stacks the title art over the controls; landscape places them side by side. Start and the
     * folder button come first in the panel so they stay visible on compact phones in both orientations.
     */
    private void arrange() {
        Configuration config = getResources().getConfiguration();
        boolean landscape = config.screenWidthDp > config.screenHeightDp;
        boolean compact = Math.min(config.screenWidthDp, config.screenHeightDp) < 360;
        int[] safe = safeInsets();
        int margin = dp(compact ? 16 : 24);
        boolean wide = landscape && config.screenWidthDp >= 580;
        wordmark.setTextSize(landscape ? 33 : 43);
        artBox.setPadding(safe[0] + margin, safe[1] + dp(8), safe[2] + margin, dp(6));
        FrameLayout.LayoutParams logoParams = (FrameLayout.LayoutParams) titleLogo.getLayoutParams();
        logoParams.width = Math.min(dp(config.screenWidthDp) - safe[0] - safe[2] - 2 * margin, dp(landscape ? 390 : 316));
        titleLogo.setLayoutParams(logoParams);
        artBox.setLayoutParams(new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                dp(landscape ? (compact ? 89 : 112) : (compact ? 100 : 130)) + safe[1]));
        panelScroll.setPadding(safe[0] + margin, margin / 2, safe[2] + margin, safe[3] + margin);
        panelScroll.setLayoutParams(new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        panel.setOrientation(wide ? LinearLayout.HORIZONTAL : LinearLayout.VERTICAL);
        LinearLayout.LayoutParams statusParams = wide
                ? new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f) : wrap(0);
        LinearLayout.LayoutParams actionParams = wide
                ? new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f) : wrap(20);
        if (wide) actionParams.setMarginStart(dp(26));
        status.setLayoutParams(statusParams);
        actions.setLayoutParams(actionParams);
        FrameLayout.LayoutParams content = (FrameLayout.LayoutParams) panel.getLayoutParams();
        int maxWidth = dp(wide ? 960 : 530);
        content.width = dp(config.screenWidthDp) - safe[0] - safe[2] - 2 * margin > maxWidth
                ? maxWidth : ViewGroup.LayoutParams.MATCH_PARENT;
        content.gravity = Gravity.TOP | Gravity.CENTER_HORIZONTAL;
        panel.setLayoutParams(content);
    }

    @Override
    public void onConfigurationChanged(Configuration config) {
        super.onConfigurationChanged(config);
        arrange();
    }

    private TextView text(float size, boolean bold) {
        TextView view = new TextView(this);
        view.setTextSize(size);
        view.setLineSpacing(0, 1.12f);
        view.setTypeface(Typeface.create(Typeface.SERIF, bold ? Typeface.BOLD : Typeface.NORMAL));
        return view;
    }

    private Button button() {
        Button view = new Button(this);
        view.setAllCaps(false);
        view.setTextSize(17);
        view.setTypeface(Typeface.create(Typeface.SERIF, Typeface.BOLD));
        view.setMinHeight(dp(52));
        view.setStateListAnimator(null);
        view.setFocusable(true);
        return view;
    }

    private LinearLayout.LayoutParams wrap(int top) {
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        params.topMargin = dp(top);
        return params;
    }

    private LinearLayout.LayoutParams buttonParams(int top) {
        LinearLayout.LayoutParams params = wrap(top);
        params.height = ViewGroup.LayoutParams.WRAP_CONTENT;
        return params;
    }

    private void applyPalette() {
        Palette colors = palette;
        root.setBackgroundColor(colors.background);
        scrim.setBackground(new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM,
                new int[] {withAlpha(colors.background, 0xB8), withAlpha(colors.background, 0xE8)}));
        wordmark.setTextColor(colors.text);
        heading.setTextColor(colors.accent);
        detail.setTextColor(colors.text);
        feedback.setTextColor(colors.text);
        storage.setTextColor(colors.secondary);
        address.setTextColor(colors.secondary);
        notes.setTextColor(colors.secondary);
        version.setTextColor(colors.secondary);
        progress.setIndeterminateTintList(ColorStateList.valueOf(colors.accent));
        for (Button view : new Button[] {play, checkFiles, importGame, importZip, installPc, copyAddress, fontOptions, retry}) styleButton(view, colors, view == play);
        updateSystemBars();
    }

    private void updateSystemBars() {
        boolean lightStatus = Color.luminance(palette.background) > 0.5f;
        boolean lightNav = lightStatus;
        View decor = getWindow().getDecorView();
        if (Build.VERSION.SDK_INT >= 30 && decor.getWindowInsetsController() != null) {
            int status = android.view.WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS;
            int nav = android.view.WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS;
            decor.getWindowInsetsController().setSystemBarsAppearance(
                    (lightStatus ? status : 0) | (lightNav ? nav : 0), status | nav);
        } else {
            int flags = decor.getSystemUiVisibility();
            int status = View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR, nav = View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR;
            decor.setSystemUiVisibility((flags & ~(status | nav)) | (lightStatus ? status : 0) | (lightNav ? nav : 0));
        }
    }

    /** Flat edition plates: outline at rest, a heavier edge for focus, the accent fill while pressed. */
    private void styleButton(Button view, Palette colors, boolean primary) {
        float radius = dp(colors.radius);
        StateListDrawable states = new StateListDrawable();
        int rest = primary ? colors.accent : colors.fill;
        states.addState(new int[] {android.R.attr.state_pressed}, plate(blend(colors.accent, colors.background, 0.23f), colors.accent, 1, radius));
        states.addState(new int[] {android.R.attr.state_focused}, plate(rest, primary ? colors.text : colors.accent, 3, radius));
        states.addState(new int[] {-android.R.attr.state_enabled},
                plate(colors.fill, withAlpha(colors.accent, 0x60), 1, radius));
        states.addState(new int[0], plate(rest, colors.accent, 1, radius));
        view.setBackground(states);
        view.setTextColor(new ColorStateList(new int[][] {
                {android.R.attr.state_pressed}, {-android.R.attr.state_enabled}, {}},
                new int[] {colors.pressedText, withAlpha(colors.text, 0x70), primary ? colors.pressedText : colors.text}));
        view.setPadding(dp(18), dp(12), dp(18), dp(12));
    }

    private GradientDrawable plate(int fill, int stroke, int strokeDp, float radius) {
        GradientDrawable drawable = new GradientDrawable();
        drawable.setColor(fill);
        drawable.setStroke(dp(strokeDp), stroke);
        drawable.setCornerRadius(radius);
        return drawable;
    }

    private static int withAlpha(int color, int alpha) {
        return (color & 0x00FFFFFF) | (alpha << 24);
    }

    private static int blend(int a, int b, float amount) {
        float keep = 1 - amount;
        return Color.rgb(Math.round(Color.red(a) * keep + Color.red(b) * amount),
                Math.round(Color.green(a) * keep + Color.green(b) * amount),
                Math.round(Color.blue(a) * keep + Color.blue(b) * amount));
    }

    // ---- controller and back ------------------------------------------------------------------

    private static boolean canActivate(Button button) {
        return button.isShown() && button.isEnabled();
    }

    private void cancelControllerPress() {
        if (controllerPressed != null) controllerPressed.setPressed(false);
        controllerPressed = null;
        controllerDevice = -1;
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        int code = event.getKeyCode();
        if (event.isFromSource(InputDevice.SOURCE_GAMEPAD) && code == KeyEvent.KEYCODE_BUTTON_B
                && wifiInstalling) {
            if (event.getAction() == KeyEvent.ACTION_UP) cancelImport();
            return true;
        }
        if (event.isFromSource(InputDevice.SOURCE_GAMEPAD) && code == KeyEvent.KEYCODE_BUTTON_A) {
            if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0) {
                cancelControllerPress();
                View focused = getCurrentFocus();
                Button target = focused instanceof Button ? (Button) focused
                        : canActivate(play) ? play : importGame;
                if (canActivate(target)) {
                    target.requestFocusFromTouch();
                    controllerPressed = target;
                    controllerDevice = event.getDeviceId();
                    target.setPressed(true);
                }
            } else if (event.getAction() == KeyEvent.ACTION_UP && controllerDevice == event.getDeviceId()) {
                Button target = controllerPressed;
                cancelControllerPress();
                if (!event.isCanceled() && target != null && target.hasFocus() && canActivate(target)) {
                    target.performClick();
                }
            }
            return true;
        }
        if (controllerPressed != null && event.isFromSource(InputDevice.SOURCE_GAMEPAD)) return true;
        return super.dispatchKeyEvent(event);
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent event) {
        if (event.getActionMasked() == MotionEvent.ACTION_DOWN) cancelControllerPress();
        return super.dispatchTouchEvent(event);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (!hasFocus) cancelControllerPress();
    }

    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {
        if (wifiInstalling) {
            cancelImport();
            return;
        }
        // Leaving mid-copy lets the system reclaim the process and abandon the staged copy.
        if (busy()) {
            showFeedback(transferringSaves ? "Finishing the save transfer. Keep Subahibi open until it completes."
                    : "Copying game files. Keep Subahibi open until the copy is checked.");
            return;
        }
        super.onBackPressed();
    }

    // ---- lifecycle and state ------------------------------------------------------------------

    @Override
    protected void onResume() {
        super.onResume();
        if (isFinishing()) return;
        launching = false;
        SaveTransfers.OfflineWork operation = SaveTransfers.takeOfflineWork();
        if (operation == null) {
            // Re-inspect when returning from the game or the picker; onCreate already inspected the first time.
            if (resumed) refresh(feedback.getVisibility() == View.VISIBLE ? feedback.getText().toString() : null);
            resumed = true;
            return;
        }
        resumed = true;
        transferringSaves = true;
        refresh(null);
        new Thread(() -> {
            String outcome = operation.run();
            runOnUiThread(() -> {
                transferringSaves = false;
                if (!isFinishing() && !isDestroyed()) refresh(outcome);
            });
        }, "save-transfer-offline").start();
    }

    private boolean busy() {
        return importing || GameImport.isImporting() || transferringSaves || updatingFonts;
    }

    private void refresh(String message) {
        refresh(message, true);
    }

    /** Applies the busy state now and, when asked, re-inspects the game copy in the background. */
    private void refresh(String message, boolean reinspect) {
        boolean gameImportBusy = importing || GameImport.isImporting();
        boolean busy = busy();
        if (busy) cancelControllerPress();
        if (busy) getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        else getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        progress.setVisibility(busy ? View.VISIBLE : View.GONE);
        showFeedback(updatingFonts ? "Updating fonts…"
                : transferringSaves ? "Finishing the save transfer…"
                : wifiInstalling ? (address.length() > 0 ? "Waiting for your PC…" : "Starting the local transfer…")
                : gameImportBusy ? (snapshot != null && snapshot.folderExists()
                        ? "Copying and checking the replacement. The current game stays installed until the new copy is verified."
                        : "Copying and checking game files…")
                : message);
        applyControls();
        if (gameImportBusy) progress.postDelayed(this::watchImport, 250);
        // The copy swaps folders when it activates; inspect again once it has finished.
        if (reinspect && !gameImportBusy) inspect(null);
    }

    /** Inspects on the worker; only the newest result updates the screen, but every caller hears back. */
    private void inspect(Consumer<Snapshot> then) {
        if (worker.isShutdown()) return;
        int request = ++generation;
        worker.execute(() -> {
            Snapshot result = gather(gameFolder(this));
            runOnUiThread(() -> {
                if (isFinishing() || isDestroyed()) return;
                if (request == generation) apply(result);
                if (then != null) then.accept(result);
            });
        });
    }

    private Snapshot gather(File game) {
        GameImport.Installation installation = GameImport.inspect(game);
        boolean exists = game != null && game.isDirectory();
        File parent = game == null ? null : game.getParentFile();
        return new Snapshot(exists, installation, exists ? sizeOf(game) : 0,
                parent == null ? 0 : parent.getUsableSpace(),
                fontStatus(game, SetupFonts.Role.DIALOGUE, "msgothic.ttc", "MS-Gothic.ttf"),
                fontStatus(game, SetupFonts.Role.SAVE_DATES, "consola.ttf", "Consolas.ttf"));
    }

    private String fontStatus(File game, SetupFonts.Role role, String... names) {
        if (SetupFonts.hasSelected(this, role)) return "Imported font";
        if (role == SetupFonts.Role.DIALOGUE && !SetupFonts.usesDeviceFonts(this)) return "IPA Gothic";
        if (!SetupFonts.usesDeviceFonts(this) && game != null && hasFont(game, names)) return "From game files";
        return "Device font";
    }

    private static long sizeOf(File file) {
        if (file.isFile()) return file.length();
        long total = 0;
        File[] children = file.listFiles();
        if (children != null) for (File child : children) total += sizeOf(child);
        return total;
    }

    private boolean hasFont(File game, String... names) {
        for (File directory : new File[] {game, getFilesDir()}) {
            for (String name : names) {
                if (present(directory, name) || present(new File(directory, "fonts"), name)) return true;
            }
        }
        return false;
    }

    private static boolean present(File folder, String name) {
        File[] matches = folder.listFiles(file -> file.isFile() && file.length() > 0
                && file.getName().equalsIgnoreCase(name));
        return matches != null && matches.length > 0;
    }

    private void apply(Snapshot result) {
        snapshot = result;
        Palette next = Palette.of(result.installation());
        if (next != palette) {
            palette = next;
            applyPalette();
        }
        GameImport.Installation installation = result.installation();
        boolean ready = result.ready();
        heading.setText(setupText(ready ? "Required files found" : result.folderExists()
                ? "Game copy needs attention" : "Game Setup"));
        detail.setText(describe(result));
        storage.setText(storageLine(result));
        notes.setText(copyNotes(result));
        version.setText(installedVersion());
        applyControls();
        loadArt(result);
        arrange();
    }

    @SuppressWarnings("deprecation")
    private String installedVersion() {
        try {
            PackageInfo info = getPackageManager().getPackageInfo(getPackageName(), 0);
            if (info.versionName == null) return "";
            long build = Build.VERSION.SDK_INT >= 28 ? info.getLongVersionCode() : info.versionCode;
            return setupText("Version") + " " + info.versionName + " · " + setupText("Build") + " " + build;
        } catch (PackageManager.NameNotFoundException unavailable) {
            return "";
        }
    }

    private boolean japaneseSetup() {
        String edition = snapshot == null ? null : snapshot.installation().edition();
        return edition == null ? java.util.Locale.getDefault().getLanguage().equals("ja")
                : edition.startsWith("Japanese");
    }

    private String setupText(String message) {
        return message == null || !japaneseSetup() ? message : GameImport.japaneseSetupText(message);
    }

    private void applyControls() {
        boolean busy = busy();
        boolean ready = snapshot != null && snapshot.ready();
        boolean exists = snapshot != null ? snapshot.folderExists() : gameExists();
        if (busy || launching) cancelControllerPress();
        play.setVisibility(ready ? View.VISIBLE : View.GONE);
        checkFiles.setVisibility(exists ? View.VISIBLE : View.GONE);
        checkFiles.setEnabled(!busy && !launching);
        play.setEnabled(ready && !busy && !launching);
        play.setText(setupText("Start"));
        checkFiles.setText(setupText("Check files"));
        retry.setText(setupText("Try again"));
        fontOptions.setText(setupText("Fonts (optional)"));
        importZip.setText(setupText("Import Game ZIP"));
        installPc.setText(setupText("Install from PC"));
        copyAddress.setText(setupText("Copy address"));
        importZip.setVisibility(busy ? View.GONE : View.VISIBLE);
        installPc.setVisibility(busy ? View.GONE : View.VISIBLE);
        importZip.setEnabled(!busy && !launching);
        installPc.setEnabled(!busy && !launching);
        boolean showAddress = wifiInstalling && !cancellingImport && address.length() > 0;
        address.setVisibility(showAddress ? View.VISIBLE : View.GONE);
        copyAddress.setVisibility(showAddress ? View.VISIBLE : View.GONE);
        copyAddress.setEnabled(showAddress);
        importGame.setText(setupText(importing || GameImport.isImporting() ? "Cancel import"
                : exists ? "Replace game folder" : "Import game folder"));
        importGame.setEnabled(!transferringSaves && !updatingFonts && !launching && !cancellingImport);
        fontOptions.setVisibility(ready ? View.VISIBLE : View.GONE);
        fontOptions.setEnabled(ready && !busy && !launching);
        retry.setVisibility(retryable && source != null && !busy ? View.VISIBLE : View.GONE);
        retry.setEnabled(!busy && !launching);
    }

    private boolean gameExists() {
        File storageRoot = getExternalFilesDir(null);
        return storageRoot != null && new File(storageRoot, "Game").isDirectory();
    }

    private String describe(Snapshot result) {
        GameImport.Installation installation = result.installation();
        if (!result.ready()) {
            return result.folderExists() ? installation.problem() + "\n\nChoose the complete installation folder again to replace this copy."
                    : "Choose your Subahibi installation folder, the one that contains system.arc. "
                    + "English Steam, the Full Content Patch, and Full Voice HD with or without the English patch are supported.";
        }
        List<String> lines = new ArrayList<>();
        String edition = installation.edition();
        lines.add(setupText(edition));
        if ("English Steam".equals(edition)) {
            lines.add("Full Content Patch not installed.");
        } else if (edition.startsWith("Japanese")) {
            lines.add(setupText("Original Japanese text. Add the English FVHD patch files to the installation and replace the game folder to play in English."));
        }
        if (!installation.missingBonus().isEmpty()) {
            lines.add("Translated bonus files missing. " + String.join(", ", installation.missingBonus()));
        }
        lines.add(setupText("Dialogue font") + "  ·  " + setupText(result.dialogueFont()));
        if (edition.contains("Steam")) lines.add("Save dates  ·  " + result.savesFont());
        return String.join("\n", lines);
    }

    private String storageLine(Snapshot result) {
        String free = Formatter.formatShortFileSize(this, result.freeBytes());
        if (!result.folderExists()) return japaneseSetup() ? "空き容量 " + free : "Available storage: " + free + ".";
        String used = Formatter.formatShortFileSize(this, result.installedBytes());
        return japaneseSetup() ? "ゲームデータ " + used + " · 空き容量 " + free
                : "Game copy: " + used + " · Available: " + free + ".";
    }

    private String copyNotes(Snapshot result) {
        String common = "Subahibi copies the game archives, English patch files and optional fonts into its own storage. "
                + "The folder you choose is only read. Saves are kept separately for each edition and are not "
                + "affected by importing. Uninstalling Subahibi removes the copy and its saves, so export "
                + "them from Save Transfers in Options or Config first.";
        if (japaneseSetup()) {
            String note = "ゲームデータはアプリ内にコピーされます。セーブデータはエディションごとに保存されます。";
            return result.folderExists()
                    ? note + "\n\nデータの置き換えには、新しいコピーを保存できる空き容量が必要です。" : note;
        }
        if (!result.folderExists()) return common;
        String needed = Formatter.formatShortFileSize(this, result.installedBytes());
        boolean tight = result.freeBytes() < result.installedBytes();
        return common + "\n\nReplacing keeps the current copy until the new one is checked, so it needs free space "
                + "for a second copy" + (tight ? " (about " + needed + " for a matching edition)." : ".");
    }

    private void loadArt(Snapshot result) {
        if (!result.ready()) {
            artKey = null;
            showArt(null);
            return;
        }
        File game = gameFolder(this);
        String key = game.getAbsolutePath() + ':' + game.lastModified() + ':' + result.installation().edition();
        if (key.equals(artKey) || artWorker.isShutdown()) return;
        artKey = key;
        artWorker.execute(() -> {
            GameImport.SetupArt images;
            try {
                images = GameImport.loadSetupArt(game, result.installation().edition().contains("Steam"));
            } catch (Exception | LinkageError ignored) {
                images = null;
            }
            GameImport.SetupArt loaded = images;
            runOnUiThread(() -> {
                if (isFinishing() || isDestroyed() || !key.equals(artKey)) return;
                showArt(loaded);
            });
        });
    }

    private void showArt(GameImport.SetupArt artwork) {
        Bitmap logo = artwork == null ? null : artwork.logo();
        art.setImageBitmap(artwork == null ? null : artwork.background());
        titleLogo.setImageBitmap(logo);
        titleLogo.setVisibility(logo == null ? View.GONE : View.VISIBLE);
        wordmark.setVisibility(logo == null ? View.VISIBLE : View.GONE);
    }

    private void watchImport() {
        if (isFinishing() || isDestroyed()) return;
        if (!GameImport.isImporting() && !importing) {
            refresh(null);
            return;
        }
        GameImport.ImportProgress state = GameImport.importProgress();
        if (cancellingImport) {
            GameImport.cancelCopy();
        } else {
            boolean known = state.total() > 0 && !state.validating();
            progress.setIndeterminate(!known);
            if (known) progress.setProgress((int) Math.min(100L, state.copied() * 100 / state.total()));
            if (state.validating()) showFeedback("Checking the copied game files…");
            else if (state.copied() > 0) {
                String copied = Formatter.formatFileSize(this, state.copied());
                String total = known ? Formatter.formatFileSize(this, state.total()) : "";
                showFeedback(japaneseSetup() ? "コピー済み " + copied + (known ? " / " + total : "")
                        : copied + " copied" + (known ? " of " + total : ""));
            }
        }
        progress.postDelayed(this::watchImport, 250);
    }

    private void cancelImport() {
        cancellingImport = true;
        GameImport.cancelCopy();
        GameWifiInstall receiver = wifi;
        if (receiver != null) receiver.close();
        showFeedback("Cancelling the copy…");
        applyControls();
    }

    private void showFeedback(String message) {
        feedback.setText(setupText(message));
        feedback.setVisibility(message == null ? View.GONE : View.VISIBLE);
    }

    @Override
    protected void onSaveInstanceState(Bundle state) {
        if (!importing && feedback.getVisibility() == View.VISIBLE) {
            state.putString(STATE_FEEDBACK, feedback.getText().toString());
        }
        if (source != null) state.putString(STATE_SOURCE, source.toString());
        state.putBoolean(STATE_RETRY, retryable);
        state.putBoolean(STATE_ZIP, sourceIsZip);
        super.onSaveInstanceState(state);
    }

    // ---- actions --------------------------------------------------------------------------------

    /** Start re-inspects the copy so only an installation the inspector accepts is launched. */
    private void launch() {
        if (busy() || launching) return;
        launching = true;
        applyControls();
        inspect(result -> {
            launching = false;
            if (result.ready() && !busy()) {
                openPlayer();
            } else {
                applyControls();
            }
        });
    }

    private void openPlayer() {
        startActivity(new Intent(this, PlayerActivity.class));
        finish();
    }

    private void showFontOptions() {
        if (busy() || launching || snapshot == null || !snapshot.ready()) return;
        boolean steam = snapshot.installation().edition().contains("Steam");
        String[] actions = steam
                ? new String[] {"Choose dialogue font", "Choose save dates font", "Use default fonts", "Use device fonts"}
                : new String[] {"Choose dialogue font", "Use default fonts", "Use device fonts"};
        for (int i = 0; i < actions.length; i++) actions[i] = setupText(actions[i]);
        new AlertDialog.Builder(this).setTitle(setupText("Fonts (optional)"))
                .setItems(actions, (dialog, index) -> {
                    if (index >= actions.length - 2) {
                        boolean device = index == actions.length - 1;
                        updateFonts(() -> SetupFonts.reset(this, device), device ? "Using device fonts." : "Using default fonts.");
                    } else {
                        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT).setType("*/*")
                                .addCategory(Intent.CATEGORY_OPENABLE).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
                        try {
                            startActivityForResult(intent, index == 0 ? PICK_DIALOGUE_FONT : PICK_SAVE_DATES_FONT);
                        } catch (ActivityNotFoundException error) {
                            showFeedback("The system file picker is unavailable.");
                        }
                    }
                })
                .setNegativeButton(setupText("Cancel"), null)
                .show();
    }

    private interface FontUpdate {
        void run() throws IOException;
    }

    private void updateFonts(FontUpdate update, String success) {
        updatingFonts = true;
        refresh(null, false);
        worker.execute(() -> {
            String message = success;
            try {
                update.run();
            } catch (IOException | SecurityException error) {
                message = error.getMessage();
            }
            String outcome = message;
            runOnUiThread(() -> {
                updatingFonts = false;
                if (!isFinishing() && !isDestroyed()) refresh(outcome);
            });
        });
    }

    private void confirmReplacement(Runnable action) {
        if (busy() || launching) return;
        if (snapshot == null || !snapshot.folderExists()) {
            action.run();
            return;
        }
        AlertDialog confirmation = new AlertDialog.Builder(this)
                .setTitle(setupText("Replace the imported game copy?"))
                .setMessage(setupText("The current game copy stays available unless the replacement passes validation. Saves and preferences are stored separately."))
                .setPositiveButton(setupText("Continue"), (dialog, which) -> action.run())
                .setNegativeButton(setupText("Cancel"), null)
                .create();
        confirmation.setOnDismissListener(dialog -> cancelControllerPress());
        confirmation.setOnKeyListener((dialog, code, event) -> replacementController(confirmation, code, event));
        confirmation.show();
        Button cancel = confirmation.getButton(AlertDialog.BUTTON_NEGATIVE);
        Button proceed = confirmation.getButton(AlertDialog.BUTTON_POSITIVE);
        for (Button choice : new Button[] {cancel, proceed}) {
            choice.setOnTouchListener((view, event) -> {
                if (event.getActionMasked() == MotionEvent.ACTION_DOWN) cancelControllerPress();
                return false;
            });
        }
        cancel.requestFocus();
    }

    private boolean replacementController(AlertDialog confirmation, int code, KeyEvent event) {
        if (!event.isFromSource(InputDevice.SOURCE_GAMEPAD)) return false;
        if (code == KeyEvent.KEYCODE_BUTTON_B) {
            if (event.getAction() == KeyEvent.ACTION_UP && !event.isCanceled()) confirmation.dismiss();
            return true;
        }
        if (code != KeyEvent.KEYCODE_BUTTON_A) return controllerPressed != null;
        if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0) {
            cancelControllerPress();
            View focus = confirmation.getCurrentFocus();
            if (focus instanceof Button choice && canActivate(choice)) {
                controllerPressed = choice;
                controllerDevice = event.getDeviceId();
                choice.setPressed(true);
            }
        } else if (event.getAction() == KeyEvent.ACTION_UP && controllerDevice == event.getDeviceId()) {
            Button choice = controllerPressed;
            cancelControllerPress();
            if (!event.isCanceled() && choice != null && choice.hasFocus() && canActivate(choice)) {
                choice.performClick();
            }
        }
        return true;
    }

    private void pickZip() {
        if (busy()) return;
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT).setType("*/*")
                .putExtra(Intent.EXTRA_MIME_TYPES, new String[] {
                    "application/zip", "application/x-zip-compressed", "application/octet-stream"})
                .addCategory(Intent.CATEGORY_OPENABLE).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        try {
            startActivityForResult(intent, PICK_GAME_ZIP);
        } catch (ActivityNotFoundException error) {
            showFeedback("The system file picker is unavailable.");
        }
    }

    private void copyWifiAddress() {
        GameWifiInstall receiver = wifi;
        if (receiver == null || !wifiInstalling || cancellingImport) return;
        ClipboardManager clipboard = getSystemService(ClipboardManager.class);
        if (clipboard != null) {
            clipboard.setPrimaryClip(ClipData.newPlainText(setupText("Install from PC"), receiver.address()));
            showFeedback("Address copied.");
        }
    }

    private void startWifi() {
        if (busy() || launching) return;
        boolean hadReady = snapshot != null && snapshot.ready();
        File target = gameFolder(this);
        importing = true;
        wifiInstalling = true;
        cancellingImport = false;
        address.setText(null);
        refresh(null, false);
        new Thread(() -> {
            String message;
            try (GameWifiInstall receiver = new GameWifiInstall(this)) {
                wifi = receiver;
                if (cancellingImport) throw new java.io.InterruptedIOException("Copy cancelled.");
                runOnUiThread(() -> {
                    if (isFinishing() || isDestroyed() || cancellingImport) return;
                    address.setText(setupText("Open this address on a computer connected to the same Wi-Fi network.")
                            + "\n" + receiver.address());
                    refresh(null, false);
                    copyAddress.requestFocus();
                });
                SaveTransfers.IncludedImport included = receiver.run(target);
                message = includedSaveMessage("Wi-Fi transfer complete. You can start the game.", included);
            } catch (java.io.InterruptedIOException error) {
                message = hadReady ? "Copy cancelled. The current game copy was kept." : "Copy cancelled.";
            } catch (Exception error) {
                message = importFailure(error, hadReady);
            } finally {
                wifi = null;
            }
            String outcome = message;
            runOnUiThread(() -> {
                importing = false;
                wifiInstalling = false;
                cancellingImport = false;
                if (!isFinishing() && !isDestroyed()) {
                    address.setText(null);
                    refresh(outcome);
                }
            });
        }, "game-wifi-install").start();
    }

    private String includedSaveMessage(String success, SaveTransfers.IncludedImport included) {
        String message = setupText(success);
        if (included.imported() > 0) message += " " + setupText("Windows saves and progress were imported.");
        if (included.skipped() > 0) message += " " + setupText(
                "Some Windows saves or progress could not be imported. Keep the source and use Save Transfers to review them.");
        return message;
    }

    private String importFailure(Exception error, boolean hadReady) {
        String reason = error.getMessage();
        if (reason == null || reason.trim().isEmpty()) return setupText("Import failed.");
        return setupText("Import failed.") + " " + setupText(reason)
                + (hadReady ? " " + setupText("The current game copy was kept.") : "");
    }

    private void pickFolder() {
        if (busy()) return;
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
        if (source != null && !sourceIsZip) {
            try {
                intent.putExtra(DocumentsContract.EXTRA_INITIAL_URI, DocumentsContract.buildDocumentUriUsingTree(
                        source, DocumentsContract.getTreeDocumentId(source)));
            } catch (IllegalArgumentException ignored) {
                // The picker opens at its default location.
            }
        }
        startActivityForResult(intent, PICK_GAME);
    }

    private void retryImport() {
        if (busy() || source == null) return;
        startImport(source, sourceIsZip);
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request == PICK_DIALOGUE_FONT || request == PICK_SAVE_DATES_FONT) {
            if (result == RESULT_OK && data != null && data.getData() != null && !busy()) {
                Uri uri = data.getData();
                SetupFonts.Role role = request == PICK_DIALOGUE_FONT
                        ? SetupFonts.Role.DIALOGUE : SetupFonts.Role.SAVE_DATES;
                updateFonts(() -> SetupFonts.importFont(this, uri, role), role.label + " imported.");
            }
            return;
        }
        if ((request != PICK_GAME && request != PICK_GAME_ZIP) || busy()) return;
        boolean zip = request == PICK_GAME_ZIP;
        if (result != RESULT_OK || data == null || data.getData() == null) {
            boolean exists = snapshot != null && snapshot.folderExists();
            refresh(zip ? "No ZIP selected." : exists
                    ? "No folder selected. The current game copy is unchanged." : "No folder selected.");
            return;
        }
        Uri picked = data.getData();
        if (source != null && !source.equals(picked)) releaseGrant(source);
        source = picked;
        sourceIsZip = zip;
        retryable = false;
        // A persisted read grant lets Try again reuse the folder after the activity is recreated.
        if ((data.getFlags() & Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION) != 0) {
            try {
                getContentResolver().takePersistableUriPermission(picked, Intent.FLAG_GRANT_READ_URI_PERMISSION);
            } catch (SecurityException ignored) {
                // Try again remains available while this activity keeps its temporary grant.
            }
        }
        startImport(picked, zip);
    }

    private void startImport(Uri folder, boolean zip) {
        boolean replacing = snapshot != null && snapshot.folderExists();
        boolean hadReady = snapshot != null && snapshot.ready();
        importing = true;
        cancellingImport = false;
        retryable = false;
        refresh(null);
        File target = gameFolder(this);
        new Thread(() -> {
            String message;
            boolean succeeded = false;
            try {
                SaveTransfers.IncludedImport included = zip
                        ? GameImport.copyZip(getContentResolver(), folder, target, getFilesDir())
                        : GameImport.copy(getContentResolver(), folder, target, getFilesDir());
                succeeded = true;
                String success = zip && included.skipped() == 0 ? "Import complete. You can delete the downloaded ZIP."
                        : replacing ? "Replacement copied and verified. It is now the active game."
                        : "Game files copied and verified.";
                message = includedSaveMessage(success, included);
            } catch (java.io.InterruptedIOException error) {
                message = hadReady ? "Copy cancelled. The current game copy was kept." : "Copy cancelled.";
            } catch (SecurityException error) {
                message = "Subahibi no longer has access to that file. Choose it again.";
            } catch (Exception error) {
                message = importFailure(error, hadReady);
            }
            String outcome = message;
            boolean done = succeeded;
            boolean canRetry = !succeeded && !message.startsWith("Subahibi no longer");
            runOnUiThread(() -> {
                importing = false;
                cancellingImport = false;
                if (done) {
                    releaseGrant(folder);
                    if (folder.equals(source)) source = null;
                }
                retryable = canRetry && source != null;
                if (!isFinishing() && !isDestroyed()) refresh(outcome);
            });
        }, "game-import").start();
    }

    private void releaseGrant(Uri folder) {
        try {
            getContentResolver().releasePersistableUriPermission(folder, Intent.FLAG_GRANT_READ_URI_PERMISSION);
        } catch (SecurityException ignored) {
            // No persisted grant was held for this folder.
        }
    }

    /** Setup keeps read access only to the folder awaiting a retry. */
    private void releaseStaleGrants() {
        for (UriPermission permission : getContentResolver().getPersistedUriPermissions()) {
            Uri uri = permission.getUri();
            if (retryable && uri.equals(source)) continue;
            releaseGrant(uri);
        }
    }
}
