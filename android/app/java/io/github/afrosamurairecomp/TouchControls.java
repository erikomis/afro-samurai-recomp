package io.github.afrosamurairecomp;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.util.SparseIntArray;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;

/**
 * The on-screen pad: a DualShock laid out the way touch action games and the
 * PS2/PS3 emulators on Android lay it out. A floating left stick (it starts
 * where the thumb lands in the lower left), the face buttons in a diamond on
 * the right, the shoulders in the top corners, the d-pad above the stick, a
 * small right stick beside the face buttons, Select and Start at the top.
 * MENU presses L3+R3 (the port's in-game menu); the round button at the top
 * hides the pad and shows it again. A physical controller hides it until the
 * screen is touched. The tilted-tablet button beside it switches the SIXAXIS
 * on and off (TiltSensor: tilting the tablet tilts the game's pad); it is on
 * by default, and only while the pad is on screen. In this port the button
 * only exists with AFRO_TILT=1 (AfroActivity). From the Heavenly Sword port.
 *
 * Every change goes to the game as one state (AfroActivity.nativeTouchPad):
 * CELL_PAD_CTRL_* bits and the two sticks; cellPad merges it into port 0.
 *
 * env.txt in the app's files folder (the same one the game reads):
 *   AFRO_TOUCH=0             no on-screen pad
 *   AFRO_TOUCH_SCALE=1.2     bigger (or smaller) controls
 *   AFRO_TOUCH_OPACITY=0.6   how visible they are (0.1 to 1)
 */
public class TouchControls extends View {
    static final int SELECT = 1, L3 = 2, R3 = 4, START = 8, UP = 16, RIGHT = 32, DOWN = 64, LEFT = 128,
            L2 = 256, R2 = 512, L1 = 1024, R1 = 2048, TRIANGLE = 4096, CIRCLE = 8192, CROSS = 16384,
            SQUARE = 32768;
    private static final int TOGGLE = 1 << 20;   /* not a pad button: hides or shows the pad */
    private static final int TILT = 1 << 21;     /* not a pad button: the SIXAXIS on or off */

    private static final int SHAPE_ROUND = 0, SHAPE_PILL = 1, SHAPE_DPAD = 2;

    private static final class Btn {
        final int bits, shape;
        final String label;
        final int color;
        float cx, cy, rx, ry;   /* centre and half-size */
        Btn(int bits, int shape, String label, int color) {
            this.bits = bits; this.shape = shape; this.label = label; this.color = color;
        }
        boolean hit(float x, float y, float slack) {
            float dx = (x - cx) / (rx * slack), dy = (y - cy) / (ry * slack);
            return shape == SHAPE_ROUND ? dx * dx + dy * dy <= 1f : Math.abs(dx) <= 1f && Math.abs(dy) <= 1f;
        }
    }

    private static final class Stick {
        final boolean floating;
        float homeX, homeY, baseR, knobR;
        RectF zone = new RectF();   /* where a touch takes it (floating) */
        float cx, cy, kx, ky;       /* base and knob while held */
        int pointer = -1;
        Stick(boolean floating) { this.floating = floating; }
        int axis(float v) {
            int a = 128 + Math.round(v * 127f);
            return a < 0 ? 0 : a > 255 ? 255 : a;
        }
        int packed() {
            if (pointer < 0) return 128 | 128 << 8;
            float dx = kx - cx, dy = ky - cy;
            if (Math.hypot(dx, dy) < baseR * 0.12f) return 128 | 128 << 8;
            return axis(dx / baseR) | axis(dy / baseR) << 8;
        }
    }

    private final Btn[] btns;
    private final Btn toggle, tiltBtn;
    private TiltSensor tilt;
    private boolean tiltOn;
    private final Stick left = new Stick(true), right = new Stick(false);
    private final SparseIntArray held = new SparseIntArray();   /* pointer -> bits */
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), line = new Paint(Paint.ANTI_ALIAS_FLAG),
            text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path path = new Path();
    private final SharedPreferences prefs;
    private final float userScale, opacity;

    private boolean hidden, autoHidden;
    private int sentBits = -1, sentAxes = -1;

    public TouchControls(Context ctx, float userScale, float opacity) {
        super(ctx);
        this.userScale = userScale;
        this.opacity = opacity;
        prefs = ctx.getSharedPreferences("touch", Context.MODE_PRIVATE);
        hidden = prefs.getBoolean("hidden", false);
        int white = Color.WHITE;
        btns = new Btn[] {
            new Btn(TRIANGLE, SHAPE_ROUND, "triangle", Color.rgb(64, 226, 160)),
            new Btn(CIRCLE, SHAPE_ROUND, "circle", Color.rgb(255, 102, 102)),
            new Btn(CROSS, SHAPE_ROUND, "cross", Color.rgb(124, 178, 232)),
            new Btn(SQUARE, SHAPE_ROUND, "square", Color.rgb(255, 105, 248)),
            new Btn(L1, SHAPE_PILL, "L1", white), new Btn(L2, SHAPE_PILL, "L2", white),
            new Btn(R1, SHAPE_PILL, "R1", white), new Btn(R2, SHAPE_PILL, "R2", white),
            new Btn(SELECT, SHAPE_PILL, "SELECT", white), new Btn(START, SHAPE_PILL, "START", white),
            new Btn(L3 | R3, SHAPE_PILL, "MENU", white),
            new Btn(UP, SHAPE_DPAD, "", white), new Btn(DOWN, SHAPE_DPAD, "", white),
            new Btn(LEFT, SHAPE_DPAD, "", white), new Btn(RIGHT, SHAPE_DPAD, "", white),
        };
        toggle = new Btn(TOGGLE, SHAPE_ROUND, "", white);
        tiltBtn = new Btn(TILT, SHAPE_ROUND, "", white);
        tiltOn = prefs.getBoolean("tilt", true);
        line.setStyle(Paint.Style.STROKE);
        text.setTextAlign(Paint.Align.CENTER);
        text.setFakeBoldText(true);
        setHapticFeedbackEnabled(true);
    }

    /** A physical controller was used: out of the way until the screen is touched. */
    public void onGamepadUsed() {
        if (autoHidden || hidden) return;
        autoHidden = true;
        releaseAll();
        updateTilt();
    }

    /** The tablet's tilt sensor, switched by the tilt button (null: none). */
    public void setTilt(TiltSensor t) {
        tilt = t != null && t.available() ? t : null;
        updateTilt();
    }

    /** Tilt counts while its button is on and the pad is on screen. */
    private void updateTilt() {
        if (tilt == null) return;
        try {
            tilt.setEnabled(tiltOn && showing());
        } catch (UnsatisfiedLinkError ignored) {
            /* libmain.so failed to load: SDL shows its own error. */
        }
    }

    @Override
    protected void onSizeChanged(int w, int h, int ow, int oh) {
        final float dp = getResources().getDisplayMetrics().density;
        /* Laid out for a tablet (about 700 dp tall), shrunk on a phone. */
        final float hdp = h / dp;
        final float fit = Math.max(0.65f, Math.min(1.25f, hdp / 680f));
        final float d = dp * fit * userScale;

        float fx = w - 128 * d, fy = h - 128 * d, off = 62 * d, br = 31 * d;
        place(btns[0], fx, fy - off, br, br);
        place(btns[1], fx + off, fy, br, br);
        place(btns[2], fx, fy + off, br, br);
        place(btns[3], fx - off, fy, br, br);

        float pw = 52 * d, ph = 21 * d, mx = 26 * d + pw;
        place(btns[5], mx, 30 * d, pw, ph);             /* L2 */
        place(btns[4], mx, 30 * d + 2.4f * ph, pw, ph); /* L1 */
        place(btns[7], w - mx, 30 * d, pw, ph);         /* R2 */
        place(btns[6], w - mx, 30 * d + 2.4f * ph, pw, ph);

        float sw = 40 * d, sh = 15 * d;
        place(btns[8], w / 2f - 110 * d, 26 * d, sw, sh);   /* SELECT */
        place(btns[9], w / 2f + 110 * d, 26 * d, sw, sh);   /* START */
        place(btns[10], w / 2f, 62 * d, sw * 0.9f, sh);     /* MENU */
        place(toggle, w / 2f, 26 * d, 15 * d, 15 * d);
        place(tiltBtn, w / 2f + 52 * d, 26 * d, 15 * d, 15 * d);

        float dx = 112 * d, dy = h - 330 * d, arm = 33 * d, half = 20 * d;
        place(btns[11], dx, dy - arm, half, half);
        place(btns[12], dx, dy + arm, half, half);
        place(btns[13], dx - arm, dy, half, half);
        place(btns[14], dx + arm, dy, half, half);

        left.baseR = 72 * d; left.knobR = 32 * d;
        left.homeX = 160 * d; left.homeY = h - 150 * d;
        left.zone.set(0, h - 270 * d, w * 0.42f, h);
        right.baseR = 50 * d; right.knobR = 23 * d;
        right.homeX = w - 312 * d; right.homeY = h - 86 * d;
        text.setTextSize(13 * d);
        line.setStrokeWidth(2.2f * d);
        releaseAll();
    }

    private static void place(Btn b, float cx, float cy, float rx, float ry) {
        b.cx = cx; b.cy = cy; b.rx = rx; b.ry = ry;
    }

    private boolean showing() { return !hidden && !autoHidden; }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        final int action = e.getActionMasked();
        final int idx = e.getActionIndex();
        final int pid = e.getPointerId(idx);
        switch (action) {
        case MotionEvent.ACTION_DOWN:
        case MotionEvent.ACTION_POINTER_DOWN: {
            float x = e.getX(idx), y = e.getY(idx);
            if (toggle.hit(x, y, 1.8f)) {
                hidden = showing();
                autoHidden = false;
                prefs.edit().putBoolean("hidden", hidden).apply();
                releaseAll();
                updateTilt();
                performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
                invalidate();
                return true;
            }
            if (tilt != null && showing() && tiltBtn.hit(x, y, 1.6f)) {
                tiltOn = !tiltOn;   /* switched on, the tablet's position now is level */
                prefs.edit().putBoolean("tilt", tiltOn).apply();
                updateTilt();
                performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
                invalidate();
                return true;
            }
            if (autoHidden) { autoHidden = false; updateTilt(); invalidate(); return true; }
            if (hidden) return action != MotionEvent.ACTION_DOWN;
            int bits = hitBits(x, y);
            if (bits != 0) {
                held.put(pid, bits);
                performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
            } else if (left.pointer < 0 && left.zone.contains(x, y)) {
                grab(left, pid, x, y);
            } else if (right.pointer < 0 && Math.hypot(x - right.homeX, y - right.homeY) < right.baseR * 1.5f) {
                grab(right, pid, x, y);
            }
            break;
        }
        case MotionEvent.ACTION_MOVE:
            for (int i = 0; i < e.getPointerCount(); i++) {
                int p = e.getPointerId(i);
                float x = e.getX(i), y = e.getY(i);
                if (p == left.pointer) drag(left, x, y);
                else if (p == right.pointer) drag(right, x, y);
                else if (held.indexOfKey(p) >= 0) {
                    int now = hitBits(x, y), was = held.get(p);
                    if (now != was) {   /* sliding across buttons */
                        held.put(p, now);
                        if ((now & ~was) != 0) performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
                    }
                }
            }
            break;
        case MotionEvent.ACTION_UP:
        case MotionEvent.ACTION_POINTER_UP:
            release(pid);
            break;
        case MotionEvent.ACTION_CANCEL:
            releaseAll();
            break;
        default:
            break;
        }
        send();
        invalidate();
        return showing() || action != MotionEvent.ACTION_DOWN;
    }

    /** Every button under (x, y): a touch between two face buttons presses both. */
    private int hitBits(float x, float y) {
        int bits = 0;
        for (Btn b : btns) if (b.hit(x, y, b.shape == SHAPE_ROUND ? 1.25f : 1.2f)) bits |= b.bits;
        return bits;
    }

    private void grab(Stick s, int pid, float x, float y) {
        s.pointer = pid;
        if (s.floating) {
            /* The base where the thumb landed, kept whole on screen. */
            s.cx = Math.max(s.baseR, Math.min(getWidth() - s.baseR, x));
            s.cy = Math.max(s.baseR, Math.min(getHeight() - s.baseR, y));
        } else {
            s.cx = s.homeX; s.cy = s.homeY;
        }
        drag(s, x, y);
    }

    private static void drag(Stick s, float x, float y) {
        float dx = x - s.cx, dy = y - s.cy, len = (float) Math.hypot(dx, dy);
        if (len > s.baseR) { dx *= s.baseR / len; dy *= s.baseR / len; }
        s.kx = s.cx + dx; s.ky = s.cy + dy;
    }

    private void release(int pid) {
        held.delete(pid);
        if (left.pointer == pid) left.pointer = -1;
        if (right.pointer == pid) right.pointer = -1;
    }

    private void releaseAll() {
        held.clear();
        left.pointer = right.pointer = -1;
        send();
        invalidate();
    }

    private void send() {
        int bits = 0;
        for (int i = 0; i < held.size(); i++) bits |= held.valueAt(i);
        int axes = left.packed() | right.packed() << 16;
        if (bits == sentBits && axes == sentAxes) return;
        sentBits = bits; sentAxes = axes;
        try {
            AfroActivity.nativeTouchPad(bits, axes);
        } catch (UnsatisfiedLinkError ignored) {
            /* libmain.so failed to load: SDL shows its own error. */
        }
    }

    @Override
    protected void onDraw(Canvas c) {
        drawToggle(c);
        if (!showing()) return;
        if (tilt != null) drawTilt(c);
        int bits = sentBits < 0 ? 0 : sentBits;
        drawStick(c, left);
        drawStick(c, right);
        for (Btn b : btns) drawBtn(c, b, (bits & b.bits) == b.bits);
    }

    private int alpha(float a) { return Math.max(0, Math.min(255, Math.round(255 * a * opacity))); }

    private void drawToggle(Canvas c) {
        fill.setColor(Color.BLACK);
        fill.setAlpha(alpha(0.35f));
        c.drawCircle(toggle.cx, toggle.cy, toggle.rx, fill);
        line.setColor(Color.WHITE);
        line.setAlpha(alpha(showing() ? 0.9f : 0.5f));
        c.drawCircle(toggle.cx, toggle.cy, toggle.rx, line);
        /* A small pad glyph: two dots, open when hidden. */
        float r = toggle.rx * 0.22f, o = toggle.rx * 0.38f;
        fill.setColor(Color.WHITE);
        fill.setAlpha(alpha(showing() ? 0.9f : 0.5f));
        c.drawCircle(toggle.cx - o, toggle.cy, r, fill);
        c.drawCircle(toggle.cx + o, toggle.cy, r, fill);
    }

    /** A tablet leaning to one side: solid while tilt is on. */
    private void drawTilt(Canvas c) {
        fill.setColor(Color.BLACK);
        fill.setAlpha(alpha(0.35f));
        c.drawCircle(tiltBtn.cx, tiltBtn.cy, tiltBtn.rx, fill);
        line.setColor(Color.WHITE);
        line.setAlpha(alpha(tiltOn ? 0.9f : 0.45f));
        c.drawCircle(tiltBtn.cx, tiltBtn.cy, tiltBtn.rx, line);
        float hw = tiltBtn.rx * 0.55f, hh = tiltBtn.rx * 0.36f;
        c.save();
        c.rotate(-20f, tiltBtn.cx, tiltBtn.cy);
        RectF r = new RectF(tiltBtn.cx - hw, tiltBtn.cy - hh, tiltBtn.cx + hw, tiltBtn.cy + hh);
        if (tiltOn) {
            fill.setColor(Color.WHITE);
            fill.setAlpha(alpha(0.9f));
            c.drawRoundRect(r, hh * 0.4f, hh * 0.4f, fill);
        } else {
            c.drawRoundRect(r, hh * 0.4f, hh * 0.4f, line);
        }
        c.restore();
    }

    private void drawStick(Canvas c, Stick s) {
        boolean on = s.pointer >= 0;
        float bx = on ? s.cx : s.homeX, by = on ? s.cy : s.homeY;
        float kx = on ? s.kx : s.homeX, ky = on ? s.ky : s.homeY;
        fill.setColor(Color.BLACK);
        fill.setAlpha(alpha(on ? 0.35f : 0.22f));
        c.drawCircle(bx, by, s.baseR, fill);
        line.setColor(Color.WHITE);
        line.setAlpha(alpha(on ? 0.7f : 0.4f));
        c.drawCircle(bx, by, s.baseR, line);
        fill.setColor(Color.WHITE);
        fill.setAlpha(alpha(on ? 0.6f : 0.35f));
        c.drawCircle(kx, ky, s.knobR, fill);
    }

    private void drawBtn(Canvas c, Btn b, boolean on) {
        fill.setColor(Color.BLACK);
        fill.setAlpha(alpha(on ? 0.5f : 0.28f));
        line.setColor(on ? b.color : Color.WHITE);
        line.setAlpha(alpha(on ? 1f : 0.55f));
        switch (b.shape) {
        case SHAPE_ROUND:
            c.drawCircle(b.cx, b.cy, b.rx, fill);
            c.drawCircle(b.cx, b.cy, b.rx, line);
            drawSymbol(c, b, on);
            break;
        case SHAPE_PILL: {
            RectF r = new RectF(b.cx - b.rx, b.cy - b.ry, b.cx + b.rx, b.cy + b.ry);
            c.drawRoundRect(r, b.ry, b.ry, fill);
            c.drawRoundRect(r, b.ry, b.ry, line);
            text.setColor(Color.WHITE);
            text.setAlpha(alpha(on ? 1f : 0.75f));
            float size = text.getTextSize();
            if (b.label.length() > 2) text.setTextSize(size * 0.75f);
            c.drawText(b.label, b.cx, b.cy - (text.descent() + text.ascent()) / 2f, text);
            text.setTextSize(size);
            break;
        }
        default: {   /* a d-pad arm: a square with an arrow pointing out */
            RectF r = new RectF(b.cx - b.rx, b.cy - b.ry, b.cx + b.rx, b.cy + b.ry);
            c.drawRoundRect(r, b.rx * 0.3f, b.rx * 0.3f, fill);
            c.drawRoundRect(r, b.rx * 0.3f, b.rx * 0.3f, line);
            float a = b.rx * 0.45f;
            float ux = 0, uy = 0;
            if (b.bits == UP) uy = -1; else if (b.bits == DOWN) uy = 1;
            else if (b.bits == LEFT) ux = -1; else ux = 1;
            path.reset();
            path.moveTo(b.cx + ux * a, b.cy + uy * a);
            path.lineTo(b.cx - ux * a * 0.6f + uy * a, b.cy - uy * a * 0.6f + ux * a);
            path.lineTo(b.cx - ux * a * 0.6f - uy * a, b.cy - uy * a * 0.6f - ux * a);
            path.close();
            fill.setColor(Color.WHITE);
            fill.setAlpha(alpha(on ? 1f : 0.6f));
            c.drawPath(path, fill);
            break;
        }
        }
    }

    /** The PlayStation face symbols, in their colours. */
    private void drawSymbol(Canvas c, Btn b, boolean on) {
        float s = b.rx * 0.45f;
        line.setColor(b.color);
        line.setAlpha(alpha(on ? 1f : 0.85f));
        switch (b.bits) {
        case TRIANGLE:
            path.reset();
            path.moveTo(b.cx, b.cy - s);
            path.lineTo(b.cx + s * 0.95f, b.cy + s * 0.65f);
            path.lineTo(b.cx - s * 0.95f, b.cy + s * 0.65f);
            path.close();
            c.drawPath(path, line);
            break;
        case CIRCLE:
            c.drawCircle(b.cx, b.cy, s * 0.85f, line);
            break;
        case CROSS:
            c.drawLine(b.cx - s * 0.8f, b.cy - s * 0.8f, b.cx + s * 0.8f, b.cy + s * 0.8f, line);
            c.drawLine(b.cx + s * 0.8f, b.cy - s * 0.8f, b.cx - s * 0.8f, b.cy + s * 0.8f, line);
            break;
        default:
            c.drawRect(b.cx - s * 0.75f, b.cy - s * 0.75f, b.cx + s * 0.75f, b.cy + s * 0.75f, line);
            break;
        }
    }
}
