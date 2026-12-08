/* SPDX-License-Identifier: GPL-2.0-only */
package org.subahibi.mobile;

import android.content.Context;
import android.hardware.input.InputManager;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.os.VibratorManager;
import android.view.InputDevice;

import java.util.Arrays;

/** Sends a story waveform to one actuator on the activity thread. */
final class StoryHaptics implements InputManager.InputDeviceListener {
    private static final int PULSE_FIELDS = 6;
    private static final int START = 0, DURATION = 1, STRENGTH = 2, ATTACK = 4, RELEASE = 5;
    private static final int HANDSET = -1;
    private final Context context;
    private final InputManager inputs;
    private Vibrator playing;
    private long playingUntil;
    private long invalidatedThrough = -1;
    private int playingDevice = HANDSET;
    private boolean resumed;

    StoryHaptics(Context context) {
        this.context = context;
        inputs = context.getSystemService(InputManager.class);
    }

    void resume() {
        if (resumed) return;
        resumed = true;
        if (inputs != null) inputs.registerInputDeviceListener(this, new Handler(Looper.getMainLooper()));
    }

    void pause() {
        if (!resumed) return;
        resumed = false;
        if (inputs != null) inputs.unregisterInputDeviceListener(this);
        cancel();
    }

    boolean isPlaying() {
        return playing != null && SystemClock.uptimeMillis() < playingUntil;
    }

    void cancel() {
        invalidatedThrough = SystemClock.uptimeMillis();
        stopPlaying();
    }

    private void stopPlaying() {
        Vibrator vibrator = playing;
        playing = null;
        playingUntil = 0;
        playingDevice = HANDSET;
        if (vibrator != null) {
            try {
                vibrator.cancel();
            } catch (RuntimeException ignored) {
                // A controller may have disconnected before its cancellation arrived.
            }
        }
    }

    void play(int[] pulses, String controllerName, int elapsedMs) {
        if (!resumed || elapsedMs < 0 || pulses == null || pulses.length == 0 ||
                pulses.length % PULSE_FIELDS != 0 || SystemClock.uptimeMillis() - elapsedMs <= invalidatedThrough) return;
        if (controllerName != null) {
            if (playingDevice == HANDSET && playing != null) stopPlaying();
            InputDevice controller = findController(controllerName);
            if (controller == null) return;
            try {
                Vibrator vibrator = Build.VERSION.SDK_INT >= 31 ?
                        controller.getVibratorManager().getDefaultVibrator() : controller.getVibrator();
                playOn(vibrator, controller.getId(), pulses, elapsedMs);
            } catch (RuntimeException ignored) {
                // A controller request remains silent if its device disappears.
            }
            return;
        }
        // A controller can connect after the engine queued a handset cue.
        if (findController(null) != null) {
            if (playingDevice == HANDSET && playing != null) stopPlaying();
            return;
        }
        Vibrator handset;
        if (Build.VERSION.SDK_INT >= 31) {
            VibratorManager manager = context.getSystemService(VibratorManager.class);
            handset = manager == null ? null : manager.getDefaultVibrator();
        } else {
            handset = context.getSystemService(Vibrator.class);
        }
        playOn(handset, HANDSET, pulses, elapsedMs);
    }

    private static InputDevice findController(String activeName) {
        InputDevice controller = null;
        for (int id : InputDevice.getDeviceIds()) {
            InputDevice device = InputDevice.getDevice(id);
            if (!isController(device)) continue;
            if (activeName == null) return device;
            if (!activeName.equals(device.getName())) continue;
            // Identically named devices do not establish a single recipient.
            if (controller != null) return null;
            controller = device;
        }
        return controller;
    }

    private static boolean isController(InputDevice device) {
        return device != null && !device.isVirtual() && (device.supportsSource(InputDevice.SOURCE_GAMEPAD) ||
                device.supportsSource(InputDevice.SOURCE_JOYSTICK));
    }

    private void playOn(Vibrator vibrator, int id, int[] pulses, int elapsedMs) {
        try {
            if (vibrator == null || !vibrator.hasVibrator()) return;
            VibrationEffect effect = waveform(pulses, vibrator.hasAmplitudeControl(), elapsedMs);
            if (effect == null) return;
            stopPlaying();
            vibrator.vibrate(effect);
            playing = vibrator;
            playingUntil = SystemClock.uptimeMillis() + duration(pulses) - elapsedMs;
            playingDevice = id;
        } catch (RuntimeException ignored) {
            // The selected actuator may no longer be available.
        }
    }

    private static int duration(int[] pulses) {
        int end = 0;
        for (int i = 0; i < pulses.length; i += PULSE_FIELDS)
            end = Math.max(end, pulses[i + START] + pulses[i + DURATION]);
        return end;
    }

    private static VibrationEffect waveform(int[] pulses, boolean amplitudeControl, int elapsedMs) {
        int end = duration(pulses);
        if (end <= elapsedMs || end > 4000) return null;
        int[] samples = new int[end - elapsedMs];
        boolean anyPulse = false;
        for (int i = 0; i < pulses.length; i += PULSE_FIELDS) {
            int start = pulses[i + START];
            int duration = pulses[i + DURATION];
            int strength = pulses[i + STRENGTH];
            int attack = pulses[i + ATTACK];
            int release = pulses[i + RELEASE];
            if (start < 0 || duration < 1 || strength < 1 || strength > 100) continue;
            for (int t = Math.max(0, elapsedMs - start); t < duration; t++) {
                // Android supplies vibration strength but no attack sharpness control.
                float envelope = Math.min(1f, Math.min((t + 1f) / Math.max(attack, 1),
                        (duration - t) / (float) Math.max(release, 1)));
                int amplitude = amplitudeControl ? Math.max(1, Math.round(2.55f * strength * envelope)) : 1;
                int sample = start + t - elapsedMs;
                samples[sample] = Math.max(samples[sample], amplitude);
                anyPulse = true;
            }
        }
        if (!anyPulse) return null;
        long[] durations = new long[samples.length];
        int[] amplitudes = new int[samples.length];
        int count = 0;
        for (int start = 0; start < samples.length;) {
            int next = start + 1;
            while (next < samples.length && samples[next] == samples[start]) next++;
            durations[count] = next - start;
            amplitudes[count++] = amplitudeControl || samples[start] == 0 ?
                    samples[start] : VibrationEffect.DEFAULT_AMPLITUDE;
            start = next;
        }
        return VibrationEffect.createWaveform(Arrays.copyOf(durations, count),
                Arrays.copyOf(amplitudes, count), -1);
    }

    @Override public void onInputDeviceAdded(int deviceId) {
        if (playingDevice == HANDSET && isController(InputDevice.getDevice(deviceId))) cancel();
    }
    @Override public void onInputDeviceChanged(int deviceId) {
        onInputDeviceAdded(deviceId);
    }
    @Override public void onInputDeviceRemoved(int deviceId) {
        if (deviceId == playingDevice) cancel();
    }
}
