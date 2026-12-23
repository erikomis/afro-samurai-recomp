package io.github.afrosamurairecomp;

import android.os.Bundle;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.ViewGroup;
import android.view.WindowManager;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.util.HashMap;
import java.util.Map;

import org.libsdl.app.SDLActivity;

/** SDL's activity with this port's libraries. libmain.so is the game (port/).
 *  Taken from the Heavenly Sword port's HSActivity, renamed. */
public class AfroActivity extends SDLActivity {
    /** The on-screen pad's state, to cellPad's port 0 (port/afro_android.cpp). */
    static native void nativeTouchPad(int buttons, int axes);
    /** The tablet's tilt as the SIXAXIS, in DS3 units (port/afro_android.cpp). */
    static native void nativeTilt(boolean on, int x, int y, int z, int g);

    private TouchControls touch;
    private TiltSensor tilt;

    @Override
    protected String[] getLibraries() {
        // The NDK's shared C++ runtime first: libSDL2.so and libmain.so need it.
        return new String[] { "c++_shared", "SDL2", "main" };
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (mLayout == null || mBrokenLibraries) return;
        Map<String, String> env = readEnv(new File(getFilesDir(), "env.txt"));
        if ("0".equals(env.get("AFRO_TOUCH"))) return;
        touch = new TouchControls(this, number(env.get("AFRO_TOUCH_SCALE"), 1f, 0.5f, 2f),
                                  number(env.get("AFRO_TOUCH_OPACITY"), 0.8f, 0.1f, 1f));
        mLayout.addView(touch, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                                                          ViewGroup.LayoutParams.MATCH_PARENT));
        /* AFRO_TILT=1: the tilt button (the tablet as the SIXAXIS). Off by default:
         * Heavenly Sword reads the DS3's tilt, and whether Afro Samurai does has not
         * been checked. AFRO_TILT_GAIN, AFRO_TILT_INVERT_X/Z: TiltSensor. */
        if ("1".equals(env.get("AFRO_TILT"))) {
            tilt = new TiltSensor(this, number(env.get("AFRO_TILT_GAIN"), 1.5f, 0.5f, 4f),
                                  "1".equals(env.get("AFRO_TILT_INVERT_X")),
                                  "1".equals(env.get("AFRO_TILT_INVERT_Z")));
            touch.setTilt(tilt);
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (tilt != null) tilt.onResume();
    }

    @Override
    protected void onPause() {
        if (tilt != null) tilt.onPause();
        super.onPause();
    }

    private static boolean fromGamepad(InputDevice dev, int source) {
        int s = dev != null ? dev.getSources() | source : source;
        return (s & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
            || (s & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (touch != null && fromGamepad(event.getDevice(), event.getSource())
                && KeyEvent.isGamepadButton(event.getKeyCode()))
            touch.onGamepadUsed();
        return super.dispatchKeyEvent(event);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (touch != null && fromGamepad(event.getDevice(), event.getSource())) touch.onGamepadUsed();
        return super.dispatchGenericMotionEvent(event);
    }

    /** env.txt: VAR=value per line, # comments (afro_android.cpp reads it too). */
    private static Map<String, String> readEnv(File f) {
        Map<String, String> m = new HashMap<>();
        try (BufferedReader r = new BufferedReader(new FileReader(f))) {
            for (String line; (line = r.readLine()) != null; ) {
                line = line.trim();
                int eq = line.indexOf('=');
                if (line.isEmpty() || line.startsWith("#") || eq <= 0) continue;
                m.put(line.substring(0, eq).trim(), line.substring(eq + 1).trim());
            }
        } catch (Exception ignored) {
            /* no file: the defaults */
        }
        return m;
    }

    private static float number(String s, float def, float lo, float hi) {
        if (s == null) return def;
        try {
            float v = Float.parseFloat(s);
            return v < lo ? lo : v > hi ? hi : v;
        } catch (NumberFormatException e) {
            return def;
        }
    }
}
