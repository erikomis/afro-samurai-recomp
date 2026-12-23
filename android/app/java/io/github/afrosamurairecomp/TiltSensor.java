package io.github.afrosamurairecomp;

import android.app.Activity;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.view.Surface;

/**
 * The tablet as the SIXAXIS. From the Heavenly Sword port, where the game
 * reads the DS3's accelerometer (camera pans, arrow aftertouch). Whether
 * Afro Samurai reads it at all has not been checked, so AfroActivity only
 * creates this when env.txt has AFRO_TILT=1. With the on-screen controls
 * there is no pad to tilt, so the tablet's gravity sensor stands in for it.
 *
 * The tablet is held at whatever angle is comfortable, so tilt is measured
 * from a neutral position: the one it had when tilt was switched on, which
 * then follows the way it is held over a few seconds (a slow lean is not a
 * tilt; a turn of the wrists is). Left/right is the roll about the screen's
 * vertical axis, forward/back the pitch about its horizontal one; they become
 * the gravity a DS3 would feel tilted that far from lying flat, in its units
 * (512 the centre, about 113 per g; flat it reads 512, 399, 512).
 *
 * env.txt: AFRO_TILT_GAIN (default 1.5: the tablet need not be tilted as far as
 * a pad), AFRO_TILT_INVERT_X=1 / AFRO_TILT_INVERT_Z=1 flip an axis.
 */
final class TiltSensor implements SensorEventListener {
    private static final float ONE_G = 113f;          /* DS3 counts per g */
    private static final float FOLLOW_S = 6f;         /* the neutral catches up in about this */
    private static final float DEAD = (float) Math.toRadians(2.0);

    private final Activity act;
    private final SensorManager sm;
    private final Sensor sensor;
    private final boolean raw;                        /* accelerometer: low-pass it ourselves */
    private final float gain, sx, sz;

    private boolean enabled, listening;
    private final float[] g = new float[3];           /* gravity, screen axes */
    private final float[] n = new float[3];           /* neutral direction (unit) */
    private boolean haveG, haveN;
    private long lastNs;
    private int lastX = -1, lastY = -1, lastZ = -1;

    TiltSensor(Activity act, float gain, boolean invertX, boolean invertZ) {
        this.act = act;
        this.gain = gain;
        this.sx = invertX ? -1f : 1f;
        this.sz = invertZ ? -1f : 1f;
        sm = (SensorManager) act.getSystemService(Activity.SENSOR_SERVICE);
        Sensor s = sm != null ? sm.getDefaultSensor(Sensor.TYPE_GRAVITY) : null;
        raw = s == null;
        if (s == null && sm != null) s = sm.getDefaultSensor(Sensor.TYPE_ACCELEROMETER);
        sensor = s;
    }

    boolean available() { return sensor != null; }

    /** On: listen (while the activity is resumed) and take the current position as neutral. */
    void setEnabled(boolean on) {
        if (on == enabled) return;
        enabled = on;
        haveN = false;
        if (on) start(); else { stop(); AfroActivity.nativeTilt(false, 512, 399, 512, 512); }
    }

    void onResume() { if (enabled) { haveN = false; start(); } }
    void onPause()  { stop(); }

    private void start() {
        if (listening || sensor == null) return;
        listening = sm.registerListener(this, sensor, SensorManager.SENSOR_DELAY_GAME);
        haveG = false;
        lastNs = 0;
    }

    private void stop() {
        if (!listening) return;
        sm.unregisterListener(this);
        listening = false;
    }

    @Override public void onAccuracyChanged(Sensor s, int accuracy) { }

    @Override
    public void onSensorChanged(SensorEvent e) {
        if (!enabled) return;
        /* Device axes to screen axes: x right, y up, z out of the screen. */
        float ax = e.values[0], ay = e.values[1], az = e.values[2], x, y;
        switch (act.getWindowManager().getDefaultDisplay().getRotation()) {
            case Surface.ROTATION_90:  x = -ay; y =  ax; break;
            case Surface.ROTATION_180: x = -ax; y = -ay; break;
            case Surface.ROTATION_270: x =  ay; y = -ax; break;
            default:                   x =  ax; y =  ay; break;
        }
        float dt = lastNs == 0 ? 0f : (e.timestamp - lastNs) * 1e-9f;
        lastNs = e.timestamp;
        if (dt > 0.2f) dt = 0.2f;
        if (!haveG || !raw) { g[0] = x; g[1] = y; g[2] = az; haveG = true; }
        else {                                       /* accelerometer: keep the slow part */
            float k = dt / (dt + 0.08f);
            g[0] += (x - g[0]) * k; g[1] += (y - g[1]) * k; g[2] += (az - g[2]) * k;
        }
        float len = (float) Math.sqrt(g[0] * g[0] + g[1] * g[1] + g[2] * g[2]);
        if (len < 1f) return;
        float ux = g[0] / len, uy = g[1] / len, uz = g[2] / len;
        if (!haveN) { n[0] = ux; n[1] = uy; n[2] = uz; haveN = true; }
        else if (dt > 0f) {
            float k = dt / FOLLOW_S;
            n[0] += (ux - n[0]) * k; n[1] += (uy - n[1]) * k; n[2] += (uz - n[2]) * k;
            float nl = (float) Math.sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            n[0] /= nl; n[1] /= nl; n[2] /= nl;
        }
        /* Roll: gravity along the screen's x; pitch: its turn in the y-z plane. */
        float roll = (float) (Math.asin(clamp(ux, -1f, 1f)) - Math.asin(clamp(n[0], -1f, 1f)));
        float pitch = (float) (Math.atan2(uy, uz) - Math.atan2(n[1], n[2]));
        if (pitch > Math.PI) pitch -= 2 * Math.PI;
        if (pitch < -Math.PI) pitch += 2 * Math.PI;
        roll = dead(roll) * gain;
        pitch = dead(pitch) * gain;
        float lim = (float) (Math.PI / 2);
        roll = clamp(roll, -lim, lim);
        pitch = clamp(pitch, -lim, lim);
        /* A DS3 tilted by roll and pitch from flat: gravity in its axes. */
        int ox = Math.round(512f + sx * ONE_G * (float) Math.sin(roll));
        int oz = Math.round(512f + sz * ONE_G * (float) Math.sin(pitch));
        int oy = Math.round(512f - ONE_G * (float) (Math.cos(roll) * Math.cos(pitch)));
        if (ox == lastX && oy == lastY && oz == lastZ) return;
        lastX = ox; lastY = oy; lastZ = oz;
        AfroActivity.nativeTilt(true, ox, oy, oz, 512);
    }

    private static float dead(float a) {
        if (Math.abs(a) <= DEAD) return 0f;
        return a > 0 ? a - DEAD : a + DEAD;
    }

    private static float clamp(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
}
