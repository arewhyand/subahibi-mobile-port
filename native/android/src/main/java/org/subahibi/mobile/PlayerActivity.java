/* SPDX-License-Identifier: GPL-2.0-only */
package org.subahibi.mobile;

import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Insets;
import android.graphics.Paint;
import android.graphics.RectF;
import android.media.AudioAttributes;
import android.media.AudioFocusRequest;
import android.media.AudioManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.view.DisplayCutout;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.WindowInsets;
import android.widget.RelativeLayout;

import org.libsdl.app.SDLActivity;

import java.io.File;

public final class PlayerActivity extends SDLActivity {
    private static native void nativeDisplayCutout(int left, int top, int right, int bottom);
    private static native int[] nativePresentation(int width, int height, int buttonWidth, int minButtonWidth,
                                                  int buttonHeight, int gap, float density);
    private static native void nativeReadingTap(int button, int x, int y);
    private static native void nativeReadingPress(int phase, int x, int y);
    private static native boolean nativeReadingSwipe(int direction, int x, int y);
    private static native boolean nativeReadingHold(int x, int y);
    private static native void nativeBackdropTap(int downX, int downY, int x, int y, int width, int height);
    private static native void nativeDialogueChord(int phase);
    private static native void nativeConfigScroll(int serial, int delta);
    private static native void nativeConfigPointer(int serial, int phase, int x, int y);
    private static native void nativeHudPinch(int serial, int phase, int x, int y, int span);
    private static native void nativeReadingScroll(int notches);
    private static native void nativeChapterTap(int serial, int x, int y);
    private static native int nativeOrientation();
    private static native boolean nativeAudioPreferenceReady();
    private static native boolean nativeAllowsOtherAudio();
    private static native void nativeSetAudioFocus(boolean audible);
    private static native void nativeStopForSaveTransfer();
    private static native int[] nativeTouchFeather();
    private static native boolean nativeTouchFeatherPose(int elapsed, float[] pose);
    private ReadingTarget readingTarget;
    private TouchFeather touchFeather;
    private SaveTransfers saveTransfers;
    private UpdateNotice updateNotice;
    private StoryHaptics storyHaptics;
    private boolean singleTap;
    private boolean backdropTapStarted;
    private boolean dialogueChord, chordStationary;
    private int chordFirstId, chordSecondId;
    private float chordSecondX, chordSecondY;
    private float tapDownX, tapDownY;
    private int tapWidth, tapHeight;
    private final int[] tapLayoutLocation = new int[2];
    private int appliedOrientation;
    private AudioManager audioManager;
    private AudioFocusRequest audioFocusRequest;
    private Boolean appliedAudioMixing;
    private int audioFocusGeneration;
    private final Handler placementHandler = new Handler(Looper.getMainLooper());
    private final Runnable updatePlacement = new Runnable() {
        @Override
        public void run() {
            if (isFinishing()) return;
            updateAudioFocus();
            placePresentation();
            saveTransfers.poll();
            placementHandler.postDelayed(this, 100);
        }
    };

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (mBrokenLibraries || mLayout == null) {
            return;
        }
        audioManager = getSystemService(AudioManager.class);
        saveTransfers = new SaveTransfers(this);
        updateNotice = new UpdateNotice(this);
        storyHaptics = new StoryHaptics(this);
        setVolumeControlStream(AudioManager.STREAM_MUSIC);
        readingTarget = new ReadingTarget();
        readingTarget.setContentDescription("Dialogue and game buttons");
        readingTarget.setVisibility(View.GONE);
        readingTarget.setOnClickListener(view -> {
            if (readingTarget.chapter == 0) readingTarget.tap(0);
        });
        readingTarget.setOnLongClickListener(view -> readingTarget.longPress());
        mLayout.addView(readingTarget, new RelativeLayout.LayoutParams(0, 0));
        touchFeather = new TouchFeather();
        mLayout.addView(touchFeather, new RelativeLayout.LayoutParams(
                RelativeLayout.LayoutParams.MATCH_PARENT, RelativeLayout.LayoutParams.MATCH_PARENT));
        mLayout.addOnLayoutChangeListener((view, left, top, right, bottom, oldLeft, oldTop, oldRight, oldBottom) ->
                placePresentation());
        View surface = findViewById(android.R.id.content);
        if (surface != null) {
            surface.setOnApplyWindowInsetsListener((view, insets) -> {
                DisplayCutout cutout = insets.getDisplayCutout();
                Insets gesture = Build.VERSION.SDK_INT >= 30
                        ? insets.getInsets(WindowInsets.Type.mandatorySystemGestures()) : Insets.NONE;
                nativeDisplayCutout(Math.max(gesture.left, cutout == null ? 0 : cutout.getSafeInsetLeft()),
                        Math.max(gesture.top, cutout == null ? 0 : cutout.getSafeInsetTop()),
                        Math.max(gesture.right, cutout == null ? 0 : cutout.getSafeInsetRight()),
                        Math.max(gesture.bottom, cutout == null ? 0 : cutout.getSafeInsetBottom()));
                placePresentation();
                return view.onApplyWindowInsets(insets);
            });
            surface.requestApplyInsets();
        }
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent event) {
        int action = event.getActionMasked();
        if (readingTarget != null && readingTarget.handlesEditorTouch(action)) {
            if (action == MotionEvent.ACTION_DOWN) {
                dialogueChord = singleTap = backdropTapStarted = false;
                nativeDialogueChord(2);
            }
            /* Keep the whole gesture, including fingers over an inset, in
             * the editor. Child views must never split it with the SDL surface. */
            readingTarget.getLocationInWindow(tapLayoutLocation);
            MotionEvent translated = MotionEvent.obtain(event);
            translated.offsetLocation(-tapLayoutLocation[0], -tapLayoutLocation[1]);
            try {
                readingTarget.editorTouch(translated, action);
            } finally {
                translated.recycle();
            }
            return true;
        }
        if (touchFeather != null) {
            switch (event.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    if (dialogueChord) dialogueChord = false;
                    nativeDialogueChord(2);
                    tapDownX = event.getX();
                    tapDownY = event.getY();
                    tapWidth = mLayout.getWidth();
                    tapHeight = mLayout.getHeight();
                    singleTap = true;
                    backdropTapStarted = readingTarget.chapter == 0 && outsideTouchOverlays(tapDownX, tapDownY);
                    break;
                case MotionEvent.ACTION_MOVE:
                    if (dialogueChord) {
                        trackChord(event);
                        return true;
                    }
                    if (singleTap) {
                        int slop = ViewConfiguration.get(this).getScaledTouchSlop();
                        for (int i = 0; i < event.getHistorySize() && singleTap; i++) {
                            singleTap = withinTapSlop(event.getHistoricalX(i), event.getHistoricalY(i), slop);
                        }
                        singleTap &= withinTapSlop(event.getX(), event.getY(), slop);
                    }
                    break;
                case MotionEvent.ACTION_UP:
                    if (dialogueChord) {
                        trackChord(event);
                        if (chordStationary && event.getEventTime() - event.getDownTime() <= 350)
                            nativeDialogueChord(1);
                        dialogueChord = false;
                        return true;
                    }
                    if (singleTap && withinTapSlop(event.getX(), event.getY(),
                                    ViewConfiguration.get(this).getScaledTouchSlop())) {
                        long held = event.getEventTime() - event.getDownTime();
                        if (held <= 300 || (held < 500 && readingTarget.chapter == 0 &&
                                (readingTarget.isShown() || backdropTapStarted)))
                            touchFeather.showAt(event.getX(), event.getY());
                        if (backdropTapStarted && held < 500 && tapWidth == mLayout.getWidth() &&
                                tapHeight == mLayout.getHeight() && outsideTouchOverlays(event.getX(), event.getY())) {
                            mLayout.getLocationInWindow(tapLayoutLocation);
                            nativeBackdropTap((int) Math.floor(tapDownX - tapLayoutLocation[0]),
                                    (int) Math.floor(tapDownY - tapLayoutLocation[1]),
                                    (int) Math.floor(event.getX() - tapLayoutLocation[0]),
                                    (int) Math.floor(event.getY() - tapLayoutLocation[1]), tapWidth, tapHeight);
                        }
                    }
                    singleTap = false;
                    break;
                case MotionEvent.ACTION_POINTER_DOWN:
                    if (dialogueChord) {
                        chordStationary = false;
                        return true;
                    }
                    if (singleTap && event.getPointerCount() == 2 &&
                            readingTarget.isShown() && readingTarget.chapter == 0) {
                        int second = event.getActionIndex();
                        chordFirstId = event.getPointerId(1 - second);
                        chordSecondId = event.getPointerId(second);
                        chordSecondX = event.getX(second);
                        chordSecondY = event.getY(second);
                        chordStationary = dialogueChord = true;
                        trackChord(event);
                        singleTap = false;
                        nativeDialogueChord(0);
                        MotionEvent cancel = MotionEvent.obtain(event);
                        cancel.setAction(MotionEvent.ACTION_CANCEL);
                        super.dispatchTouchEvent(cancel);
                        cancel.recycle();
                        return true;
                    }
                    singleTap = false;
                    break;
                case MotionEvent.ACTION_POINTER_UP:
                    if (dialogueChord) {
                        trackChord(event);
                        return true;
                    }
                    break;
                case MotionEvent.ACTION_CANCEL:
                    if (dialogueChord) {
                        dialogueChord = false;
                        return true;
                    }
                    singleTap = false;
                    break;
                default:
                    break;
            }
        }
        return super.dispatchTouchEvent(event);
    }

    private boolean withinTapSlop(float x, float y, int slop) {
        float dx = x - tapDownX, dy = y - tapDownY;
        return dx * dx + dy * dy <= slop * slop;
    }

    private void trackChord(MotionEvent event) {
        if (!chordStationary) return;
        int slop = ViewConfiguration.get(this).getScaledTouchSlop();
        int first = event.findPointerIndex(chordFirstId);
        int second = event.findPointerIndex(chordSecondId);
        if (first >= 0) chordStationary = withinTapSlop(event.getX(first), event.getY(first), slop);
        if (second >= 0) chordStationary &= Math.hypot(event.getX(second) - chordSecondX,
                event.getY(second) - chordSecondY) <= slop;
    }

    private boolean outsideTouchOverlays(float x, float y) {
        return !hitsTouchOverlay(readingTarget, x, y);
    }

    private boolean hitsTouchOverlay(View target, float x, float y) {
        if (!target.isShown()) return false;
        target.getLocationInWindow(tapLayoutLocation);
        float localX = x - tapLayoutLocation[0], localY = y - tapLayoutLocation[1];
        return localX >= 0 && localX < target.getWidth() && localY >= 0 && localY < target.getHeight();
    }

    private final class TouchFeather extends View {
        private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG);
        private final RectF destination = new RectF();
        private final int[] location = new int[2];
        private final float[] pose = new float[3];
        private Bitmap art;
        private long startedAt;
        private float x, y;

        TouchFeather() {
            super(PlayerActivity.this);
            setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
        }

        void showAt(float windowX, float windowY) {
            if (art == null) {
                int[] source = nativeTouchFeather();
                if (source == null) return;
                art = Bitmap.createBitmap(source, 2, source[0], source[0], source[1], Bitmap.Config.ARGB_8888);
            }
            getLocationInWindow(location);
            x = windowX - location[0];
            y = windowY - location[1];
            startedAt = SystemClock.uptimeMillis();
            invalidate();
        }

        @Override
        protected void onDraw(Canvas canvas) {
            if (art == null || startedAt == 0) return;
            if (!nativeTouchFeatherPose((int) (SystemClock.uptimeMillis() - startedAt), pose)) {
                startedAt = 0;
                return;
            }
            float density = getResources().getDisplayMetrics().density;
            float scale = 26f * density / Math.max(art.getWidth(), art.getHeight());
            float halfWidth = art.getWidth() * scale / 2f, halfHeight = art.getHeight() * scale / 2f;
            float centerY = y + pose[0] * density;
            destination.set(x - halfWidth, centerY - halfHeight, x + halfWidth, centerY + halfHeight);
            paint.setAlpha(Math.round(255 * pose[2]));
            canvas.save();
            canvas.rotate(pose[1], x, centerY);
            canvas.drawBitmap(art, null, destination, paint);
            canvas.restore();
            postInvalidateOnAnimation();
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (storyHaptics != null) storyHaptics.resume();
        if (readingTarget != null) placementHandler.post(updatePlacement);
    }

    @Override
    protected void onPause() {
        if (storyHaptics != null) storyHaptics.pause();
        if (readingTarget != null) {
            placementHandler.removeCallbacks(updatePlacement);
            readingTarget.cancelReadingGesture();
            readingTarget.cancelEditorGesture();
            appliedAudioMixing = null;
            abandonAudioFocus();
            nativeSetAudioFocus(false);
        }
        super.onPause();
    }

    void closeForSaveTransfer() {
        nativeStopForSaveTransfer();
        openGameSetup();
        finish();
    }

    private volatile boolean returnToSetupOnFinish;

    /** The SDL thread finishes the activity after the engine returns. */
    public void returnToGameSetup() {
        returnToSetupOnFinish = true;
    }

    @Override
    public void finish() {
        if (!returnToSetupOnFinish) {
            super.finish();
            return;
        }
        runOnUiThread(() -> {
            if (returnToSetupOnFinish) {
                returnToSetupOnFinish = false;
                openGameSetup();
            }
            super.finish();
        });
    }

    private void openGameSetup() {
        startActivity(new Intent(this, SetupActivity.class)
                .putExtra(SetupActivity.EXTRA_SHOW_SETUP, true)
                .addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_SINGLE_TOP));
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request == SaveTransfers.DOCUMENT_REQUEST && saveTransfers != null) {
            saveTransfers.onDocumentResult(result, data);
        }
    }

    @Override
    protected void onDestroy() {
        if (saveTransfers != null) saveTransfers.close();
        super.onDestroy();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (!hasFocus && storyHaptics != null) storyHaptics.cancel();
        if (hasFocus && Boolean.FALSE.equals(appliedAudioMixing) && audioFocusRequest == null) {
            appliedAudioMixing = null;
        }
    }

    @SuppressWarnings("unused") // Called by the authored story cue on the engine thread.
    private void playStoryHaptics(int[] pulses, String controllerName) {
        long requestedAt = SystemClock.uptimeMillis();
        runOnUiThread(() -> {
            long age = SystemClock.uptimeMillis() - requestedAt;
            if (storyHaptics != null && hasWindowFocus() && !isFinishing() &&
                    age <= 100) {
                storyHaptics.play(pulses, controllerName, (int) age);
            }
        });
    }

    @SuppressWarnings("unused") // Called by the engine when a held control or slider step resolves.
    private void playTouchHaptic(int kind) {
        long requestedAt = SystemClock.uptimeMillis();
        runOnUiThread(() -> {
            if (!hasWindowFocus() || isFinishing() || SystemClock.uptimeMillis() - requestedAt > 85 ||
                    (storyHaptics != null && storyHaptics.isPlaying())) return;
            int effect = kind == 0 ? HapticFeedbackConstants.LONG_PRESS :
                    Build.VERSION.SDK_INT >= 34 ? HapticFeedbackConstants.SEGMENT_TICK :
                            HapticFeedbackConstants.CONTEXT_CLICK;
            getWindow().getDecorView().performHapticFeedback(effect);
        });
    }

    private void updateAudioFocus() {
        // The game loads its profile on SDL's thread after Activity startup.
        if (!nativeAudioPreferenceReady()) return;
        boolean allowOtherAudio = nativeAllowsOtherAudio();
        if (appliedAudioMixing != null && appliedAudioMixing == allowOtherAudio) return;
        if (!allowOtherAudio && audioManager != null && !hasWindowFocus()) return;
        appliedAudioMixing = allowOtherAudio;
        abandonAudioFocus();
        if (allowOtherAudio || audioManager == null) {
            nativeSetAudioFocus(true);
            return;
        }

        int generation = audioFocusGeneration;
        AudioAttributes attributes = new AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_GAME)
                .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                .build();
        audioFocusRequest = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                .setAudioAttributes(attributes)
                .setAcceptsDelayedFocusGain(true)
                .setOnAudioFocusChangeListener(change -> {
                    if (generation != audioFocusGeneration || nativeAllowsOtherAudio()) return;
                    if (change == AudioManager.AUDIOFOCUS_GAIN) {
                        nativeSetAudioFocus(true);
                    } else if (change == AudioManager.AUDIOFOCUS_LOSS ||
                               change == AudioManager.AUDIOFOCUS_LOSS_TRANSIENT) {
                        nativeSetAudioFocus(false);
                    }
                }, placementHandler)
                .build();
        int result = audioManager.requestAudioFocus(audioFocusRequest);
        if (result == AudioManager.AUDIOFOCUS_REQUEST_FAILED) {
            audioFocusRequest = null;
            ++audioFocusGeneration;
        }
        nativeSetAudioFocus(result == AudioManager.AUDIOFOCUS_REQUEST_GRANTED);
    }

    private void abandonAudioFocus() {
        // Discard callbacks already queued for the outgoing request.
        ++audioFocusGeneration;
        if (audioFocusRequest == null) return;
        AudioFocusRequest request = audioFocusRequest;
        audioFocusRequest = null;
        audioManager.abandonAudioFocusRequest(request);
    }

    private void placePresentation() {
        int orientation = nativeOrientation();
        if (orientation != appliedOrientation) {
            appliedOrientation = orientation;
            int requested = orientation == 1 ? ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE :
                    orientation == 2 ? ActivityInfo.SCREEN_ORIENTATION_PORTRAIT :
                    ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED;
            setRequestedOrientation(requested);
        }
        float density = getResources().getDisplayMetrics().density;
        int[] rect = nativePresentation(mLayout.getWidth(), mLayout.getHeight(),
                0, 0, 0, Math.round(12 * density), density);
        readingTarget.setChapter(rect == null ? 0 : rect[8]);
        placeView(readingTarget, rect, 0);
        updateNotice.onPresentation(rect == null ? 0 : rect[8]);
    }

    private static void placeView(View target, int[] rect, int offset) {
        if (rect == null || rect[offset + 2] == 0) {
            target.setVisibility(View.GONE);
            return;
        }
        RelativeLayout.LayoutParams params = (RelativeLayout.LayoutParams) target.getLayoutParams();
        if (params.leftMargin != rect[offset] || params.topMargin != rect[offset + 1] ||
                params.width != rect[offset + 2] || params.height != rect[offset + 3]) {
            params.leftMargin = rect[offset];
            params.topMargin = rect[offset + 1];
            params.width = rect[offset + 2];
            params.height = rect[offset + 3];
            target.setLayoutParams(params);
        }
        target.setVisibility(View.VISIBLE);
    }

    private enum DialogueGesture { IDLE, PENDING, SCROLLING, SWIPING, HOLDING, CONSUMED }

    private final class ReadingTarget extends View {
        private static final int GAMEPLAY_MENU_POINTER = 0x01000000;
        private static final int POINTER_DOWN = 0, POINTER_MOVE = 1, POINTER_UP = 2, POINTER_CANCEL = 3;
        private float startX, startY, lastY, remaining;
        private DialogueGesture dialogueGesture = DialogueGesture.IDLE;
        private boolean dialogueTouch;
        private int chapter, chapterDown;
        private boolean chapterMoved;
        private int editorSerial, editorFirstId, editorSecondId = -1;
        private boolean editorBlocked;

        private boolean isHudEditor(int serial) {
            return (serial & 0xf0000000) == 0xd0000000;
        }

        private boolean isConfig(int serial) {
            return (serial & 0xe0000000) == 0xc0000000 || (serial & 0xff200000) == 0x03200000;
        }

        private boolean isExtras(int serial) {
            return (serial & 0xfc000000) == 0x0c000000;
        }

        ReadingTarget() {
            super(PlayerActivity.this);
        }

        void setChapter(int serial) {
            if (serial == chapter) return;
            cancelEditorGesture();
            if (chapter == 0) cancelReadingGesture();
            chapter = serial;
            if (chapter == GAMEPLAY_MENU_POINTER) {
                setContentDescription("Gameplay menu");
                return;
            }
            switch (chapter & 0xc0000000) {
                case 0x40000000:
                    setContentDescription((chapter & 0x20000000) == 0 ? "Title menu" : "Gameplay menu");
                    break;
                case 0xc0000000:
                    setContentDescription((chapter & 0xf0000000) == 0xd0000000 ? "Customize layout" : "Configuration");
                    break;
                case 0x80000000: setContentDescription("Chapter selection"); break;
                default:
                    if ((chapter & 0xff000000) == 0x03000000) setContentDescription("Mobile settings");
                    else if (isExtras(chapter)) setContentDescription("Extras gallery");
                    else if ((chapter & 0xf8000000) == 0x08000000) setContentDescription("Music gallery");
                    else if ((chapter & 0xfc000000) == 0x04000000) setContentDescription("Save and Load slots");
                    else if (isBacklog(chapter)) setContentDescription("Backlog");
                    else if ((chapter & 0xf0000000) == 0x10000000) setContentDescription("Story choices");
                    else setContentDescription(chapter == 0 ? "Dialogue and game buttons" : "Confirmation");
            }
        }

        void tap(int button) {
            if (getWidth() <= 0 || getHeight() <= 0) return;
            nativeReadingTap(button, normalizeStart(startX, getWidth()), normalizeStart(startY, getHeight()));
        }

        private int normalizeStart(float position, int size) {
            return Math.max(0, Math.min(65535, (int) (position * 65536 / size)));
        }

        void cancelReadingGesture() {
            dialogueGesture = DialogueGesture.IDLE;
            cancelLongPress();
            setPressed(false);
            nativeReadingPress(0, 0, 0);
        }

        @Override
        protected void onLayout(boolean changed, int left, int top, int right, int bottom) {
            super.onLayout(changed, left, top, right, bottom);
            if (changed) {
                if (dialogueGesture != DialogueGesture.IDLE) cancelReadingGesture();
                cancelEditorGesture();
            }
        }

        boolean longPress() {
            if (chapter == 0) {
                if (dialogueGesture == DialogueGesture.PENDING && dialogueTouch &&
                        getWidth() > 0 && getHeight() > 0 &&
                        nativeReadingHold(normalizeStart(startX, getWidth()), normalizeStart(startY, getHeight()))) {
                    dialogueGesture = DialogueGesture.HOLDING;
                } else {
                    dialogueGesture = DialogueGesture.CONSUMED;
                    tap(1);
                }
            }
            return true;
        }

        private void cancelDialogueClick(MotionEvent event) {
            MotionEvent cancel = MotionEvent.obtain(event);
            cancel.setAction(MotionEvent.ACTION_CANCEL);
            super.onTouchEvent(cancel);
            cancel.recycle();
        }

        private boolean handlesEditorTouch(int action) {
            if (action == MotionEvent.ACTION_DOWN && !isHudEditor(chapter)) editorSerial = 0;
            return isHudEditor(chapter) || editorSerial != 0;
        }

        private void cancelEditorGesture() {
            if (editorSerial == 0 || editorBlocked) return;
            if (editorSecondId >= 0) nativeHudPinch(editorSerial, POINTER_CANCEL, 0, 0, 1);
            else nativeConfigPointer(editorSerial, POINTER_CANCEL, 0, 0);
            editorBlocked = true;
        }

        private void sendEditorPointer(MotionEvent event, int index, int phase) {
            nativeConfigPointer(editorSerial, phase, (int) (event.getX(index) * 65536 / getWidth()),
                    (int) (event.getY(index) * 65536 / getHeight()));
        }

        private boolean sendEditorPinch(MotionEvent event, int phase) {
            int first = event.findPointerIndex(editorFirstId);
            int second = event.findPointerIndex(editorSecondId);
            if (first < 0 || second < 0) return false;
            float x = event.getX(first), y = event.getY(first);
            float otherX = event.getX(second), otherY = event.getY(second);
            int centerX = (int) ((x + otherX) * 32768 / getWidth());
            int centerY = (int) ((y + otherY) * 32768 / getHeight());
            int span = Math.max(1, (int) (Math.hypot(x - otherX, y - otherY) * 65536 / getWidth()));
            nativeHudPinch(editorSerial, phase, centerX, centerY, span);
            return true;
        }

        private void editorTouch(MotionEvent event, int action) {
            if (action == MotionEvent.ACTION_DOWN) {
                editorSerial = chapter;
                editorFirstId = event.getPointerId(0);
                editorSecondId = -1;
                editorBlocked = getWidth() <= 0 || getHeight() <= 0 ||
                        event.getX() < 0 || event.getX() >= getWidth() ||
                        event.getY() < 0 || event.getY() >= getHeight();
                if (!editorBlocked) sendEditorPointer(event, 0, POINTER_DOWN);
                return;
            }
            if (action == MotionEvent.ACTION_CANCEL || editorSerial != chapter ||
                    getWidth() <= 0 || getHeight() <= 0) cancelEditorGesture();
            if (editorSerial != 0 && !editorBlocked) {
                switch (action) {
                    case MotionEvent.ACTION_POINTER_DOWN:
                        if (event.getPointerCount() == 2 && editorSecondId < 0) {
                            nativeConfigPointer(editorSerial, POINTER_CANCEL, 0, 0);
                            editorSecondId = event.getPointerId(event.getActionIndex());
                            if (!sendEditorPinch(event, POINTER_DOWN)) cancelEditorGesture();
                        } else {
                            cancelEditorGesture();
                        }
                        break;
                    case MotionEvent.ACTION_MOVE:
                        if (editorSecondId >= 0) {
                            if (!sendEditorPinch(event, POINTER_MOVE)) cancelEditorGesture();
                        } else {
                            int first = event.findPointerIndex(editorFirstId);
                            if (first >= 0) sendEditorPointer(event, first, POINTER_MOVE);
                            else cancelEditorGesture();
                        }
                        break;
                    case MotionEvent.ACTION_POINTER_UP:
                        if (editorSecondId >= 0 && sendEditorPinch(event, POINTER_UP)) editorBlocked = true;
                        else cancelEditorGesture();
                        break;
                    case MotionEvent.ACTION_UP:
                        if (editorSecondId < 0) sendEditorPointer(event, 0, POINTER_UP);
                        else cancelEditorGesture();
                        break;
                    default:
                        break;
                }
            }
            if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) editorSerial = 0;
        }

        private boolean chapterTouch(MotionEvent event, int action) {
            if (action == MotionEvent.ACTION_DOWN && usesPanelPointer(chapter)) chapterDown = chapter;
            if (usesPanelPointer(chapterDown)) {
                boolean cancelled = chapterDown != chapter ||
                        action == MotionEvent.ACTION_CANCEL || action == MotionEvent.ACTION_POINTER_DOWN;
                int phase = cancelled ? 3 : action == MotionEvent.ACTION_DOWN ? 0 :
                        action == MotionEvent.ACTION_MOVE ? 1 : action == MotionEvent.ACTION_UP ? 2 : -1;
                if (phase >= 0 && getWidth() > 0 && getHeight() > 0) {
                    nativeConfigPointer(chapterDown, phase, (int) (event.getX() * 65536 / getWidth()),
                            (int) (event.getY() * 65536 / getHeight()));
                }
                if (cancelled || action == MotionEvent.ACTION_UP) chapterDown = 0;
                return true;
            }
            switch (action) {
                case MotionEvent.ACTION_DOWN:
                    chapterDown = chapter;
                    chapterMoved = false;
                    startX = event.getX();
                    lastY = startY = event.getY();
                    break;
                case MotionEvent.ACTION_MOVE:
                    int slop = ViewConfiguration.get(getContext()).getScaledTouchSlop();
                    float dragY = event.getY() - startY;
                    float dragX = event.getX() - startX;
                    chapterMoved |= Math.abs(dragX) > slop || Math.abs(dragY) > slop;
                    break;
                case MotionEvent.ACTION_POINTER_DOWN:
                    chapterMoved = true;
                    chapterDown = 0;
                    break;
                case MotionEvent.ACTION_UP:
                    float x = event.getX(), y = event.getY();
                    if (!chapterMoved && chapterDown != 0 && chapterDown == chapter
                            && x >= 0 && y >= 0 && x < getWidth() && y < getHeight()) {
                        nativeChapterTap(chapter, (int) (x * 65536 / getWidth()), (int) (y * 65536 / getHeight()));
                    } else if (chapterDown == chapter && (chapter & 0xfc000000) == 0x04000000) {
                        float dy = y - startY;
                        float step = 40 * getResources().getDisplayMetrics().density;
                        if (Math.abs(dy) >= step && Math.abs(dy) > 1.5f * Math.abs(x - startX)) {
                            nativeReadingScroll(dy > 0 ? 1 : -1);
                        }
                    }
                    chapterDown = 0;
                    break;
                case MotionEvent.ACTION_CANCEL:
                    chapterDown = 0;
                    break;
                default:
                    break;
            }
            return true;
        }

        private boolean isBacklog(int serial) {
            return (serial & 0xff800000) == 0x01800000;
        }

        private boolean isChapterMap(int serial) {
            return (serial & 0xe0000000) == 0x80000000;
        }

        private boolean usesPanelPointer(int serial) {
            return serial == GAMEPLAY_MENU_POINTER || isConfig(serial) || isBacklog(serial) || isExtras(serial) || isChapterMap(serial) || (serial & 0xf0000000) == 0x10000000 || (serial & 0xf0000000) == 0x50000000
                    || (serial & 0xe0000000) == 0x20000000 || (serial & 0xfe000000) == 0x06000000
                    || (serial & 0xff200000) == 0x03200000;
        }

        @Override
        public boolean onHoverEvent(MotionEvent event) {
            if ((chapter == GAMEPLAY_MENU_POINTER || (chapter & 0xff200000) == 0x03200000 || isBacklog(chapter) || isExtras(chapter) || isChapterMap(chapter) || (chapter & 0xf0000000) == 0x10000000 || (chapter & 0xf0000000) == 0x50000000
                    || (chapter & 0xe0000000) == 0x20000000 || (chapter & 0xfe000000) == 0x06000000) &&
                    getWidth() > 0 && getHeight() > 0) {
                boolean leaving = event.getActionMasked() == MotionEvent.ACTION_HOVER_EXIT;
                int x = leaving ? -1 : (int) (event.getX() * 65536 / getWidth());
                int y = leaving ? -1 : (int) (event.getY() * 65536 / getHeight());
                nativeConfigPointer(chapter, 4, x, y);
                return true;
            }
            return super.onHoverEvent(event);
        }

        @Override
        public boolean onGenericMotionEvent(MotionEvent event) {
            if ((isConfig(chapter) || isExtras(chapter)) && event.getActionMasked() == MotionEvent.ACTION_SCROLL) {
                nativeConfigScroll(chapter, (int) (event.getAxisValue(MotionEvent.AXIS_VSCROLL) * 7680));
                return true;
            }
            return super.onGenericMotionEvent(event);
        }

        @Override
        public boolean onTouchEvent(MotionEvent event) {
            int action = event.getActionMasked();
            if (chapter != 0 || chapterDown != 0) return chapterTouch(event, action);
            if (action == MotionEvent.ACTION_DOWN) {
                startX = event.getX();
                lastY = startY = event.getY();
                remaining = 0;
                dialogueGesture = DialogueGesture.PENDING;
                dialogueTouch = event.getToolType(0) != MotionEvent.TOOL_TYPE_MOUSE;
            }
            if ((action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_MOVE) &&
                    dialogueGesture == DialogueGesture.PENDING) {
                if (getWidth() > 0 && getHeight() > 0 && event.getPointerCount() == 1)
                    nativeReadingPress(action == MotionEvent.ACTION_DOWN ? 1 : 2,
                            (int) (event.getX() * 65536 / getWidth()),
                            (int) (event.getY() * 65536 / getHeight()));
            }
            if (action == MotionEvent.ACTION_MOVE && event.getPointerCount() == 1) {
                float y = event.getY();
                float dy = y - startY;
                float dx = event.getX() - startX;
                float absX = Math.abs(dx), absY = Math.abs(dy);
                int slop = ViewConfiguration.get(getContext()).getScaledTouchSlop();
                if (dialogueGesture == DialogueGesture.HOLDING && dx * dx + dy * dy > slop * slop) {
                    nativeReadingPress(0, 0, 0);
                    dialogueGesture = DialogueGesture.CONSUMED;
                    cancelDialogueClick(event);
                } else if (dialogueGesture == DialogueGesture.PENDING) {
                    if (absY > slop && absY > 1.5f * absX) {
                        dialogueGesture = DialogueGesture.SCROLLING;
                    } else if (dialogueTouch && absX > slop && absX > 1.5f * absY) {
                        dialogueGesture = DialogueGesture.SWIPING;
                    }
                    if (dialogueGesture != DialogueGesture.PENDING) {
                        nativeReadingPress(0, 0, 0);
                        cancelDialogueClick(event);
                    }
                }
                if (dialogueGesture == DialogueGesture.SCROLLING) {
                    remaining += y - lastY;
                    lastY = y;
                    float step = 40 * getResources().getDisplayMetrics().density;
                    int notches = (int) (remaining / step);
                    if (notches != 0) {
                        nativeReadingScroll(notches);
                        remaining -= notches * step;
                    }
                    return true;
                }
            } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL ||
                    action == MotionEvent.ACTION_POINTER_DOWN) {
                nativeReadingPress(0, 0, 0);
                DialogueGesture completed = dialogueGesture;
                dialogueGesture = DialogueGesture.IDLE;
                if (action == MotionEvent.ACTION_POINTER_DOWN) {
                    cancelDialogueClick(event);
                    dialogueGesture = DialogueGesture.CONSUMED;
                    return true;
                }
                if (action == MotionEvent.ACTION_UP && dialogueTouch && getWidth() > 0 && getHeight() > 0 &&
                        (completed == DialogueGesture.PENDING || completed == DialogueGesture.SWIPING)) {
                    float dx = event.getX() - startX;
                    float minDistance = 40 * getResources().getDisplayMetrics().density;
                    if (Math.abs(dx) >= minDistance && Math.abs(dx) > 1.5f * Math.abs(event.getY() - startY)) {
                        if (completed == DialogueGesture.PENDING) cancelDialogueClick(event);
                        nativeReadingSwipe(dx < 0 ? 1 : 2, normalizeStart(startX, getWidth()),
                                normalizeStart(startY, getHeight()));
                        return true;
                    }
                }
                if (completed == DialogueGesture.SCROLLING || completed == DialogueGesture.SWIPING) return true;
            }
            return dialogueGesture == DialogueGesture.SWIPING || dialogueGesture == DialogueGesture.CONSUMED ||
                    super.onTouchEvent(event);
        }
    }

    @Override
    protected String[] getArguments() {
        File game = SetupActivity.gameFolder(this);
        GameImport.Installation installation = GameImport.inspect(game);
        if (!installation.ready()) {
            return new String[0];
        }
        return new String[] {game.getAbsolutePath(), installation.english() ? "en" : "ja"};
    }
}
