package com.octopath0.mali;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.util.AttributeSet;
import android.view.MotionEvent;
import android.view.View;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;

/**
 * Overlay tombol kontrol sentuh untuk memetakan input virtual ke nn::hid di libnnsdk.so.
 */
public class ControllerOverlay extends View {

    // Bitmask kompatibel dengan nn::hid::NpadButton dasar
    public static final long BTN_A = 1L << 0;
    public static final long BTN_B = 1L << 1;
    public static final long BTN_X = 1L << 2;
    public static final long BTN_Y = 1L << 3;
    public static final long BTN_L = 1L << 6;
    public static final long BTN_R = 1L << 7;
    public static final long BTN_PLUS = 1L << 10;
    public static final long BTN_MINUS = 1L << 11;
    public static final long BTN_LEFT = 1L << 12;
    public static final long BTN_UP = 1L << 13;
    public static final long BTN_RIGHT = 1L << 14;
    public static final long BTN_DOWN = 1L << 15;

    private final Paint buttonPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);

    private long activeButtonsMask = 0L;
    private float leftStickX = 0f;
    private float leftStickY = 0f;

    public ControllerOverlay(@NonNull Context context) {
        this(context, null);
    }

    public ControllerOverlay(@NonNull Context context, @Nullable AttributeSet attrs) {
        super(context, attrs);
        buttonPaint.setColor(0x55FFFFFF);
        buttonPaint.setStyle(Paint.Style.STROKE);
        buttonPaint.setStrokeWidth(4f);
        textPaint.setColor(0xAAFFFFFF);
        textPaint.setTextSize(36f);
        textPaint.setTextAlign(Paint.Align.CENTER);
    }

    @Override
    protected void onDraw(@NonNull Canvas canvas) {
        super.onDraw(canvas);
        float w = getWidth();
        float h = getHeight();
        float r = Math.min(w, h) * 0.08f;

        // Stick kiri (outline)
        canvas.drawCircle(w * 0.14f, h * 0.72f, r * 1.6f, buttonPaint);

        // Tombol aksi ABXY (outline)
        drawButton(canvas, w * 0.88f, h * 0.72f, r, "A");
        drawButton(canvas, w * 0.80f, h * 0.84f, r, "B");
        drawButton(canvas, w * 0.80f, h * 0.60f, r, "X");
        drawButton(canvas, w * 0.72f, h * 0.72f, r, "Y");
    }

    private void drawButton(Canvas canvas, float cx, float cy, float r, String label) {
        canvas.drawCircle(cx, cy, r, buttonPaint);
        canvas.drawText(label, cx, cy + (textPaint.getTextSize() * 0.35f), textPaint);
    }

    @Override
    public boolean onTouchEvent(@NonNull MotionEvent event) {
        int action = event.getActionMasked();
        int actionIndex = event.getActionIndex();
        int pointerCount = event.getPointerCount();

        if (action == MotionEvent.ACTION_CANCEL) {
            activeButtonsMask = 0L;
            leftStickX = 0f;
            leftStickY = 0f;
            for (int i = 0; i < pointerCount; i++) {
                nativeUpdateTouchPoint(event.getPointerId(i), false, 0, 0, 0);
            }
            nativeUpdateOverlayState(activeButtonsMask, leftStickX, leftStickY);
            return true;
        }

        for (int i = 0; i < pointerCount; i++) {
            int pointerId = event.getPointerId(i);
            int x = Math.round(event.getX(i));
            int y = Math.round(event.getY(i));
            boolean isUp = (action == MotionEvent.ACTION_UP)
                    || (action == MotionEvent.ACTION_POINTER_UP && i == actionIndex);
            nativeUpdateTouchPoint(pointerId, !isUp, x, y, 24);
        }

        if (action == MotionEvent.ACTION_UP) {
            activeButtonsMask = 0L;
            leftStickX = 0f;
            leftStickY = 0f;
        }
        nativeUpdateOverlayState(activeButtonsMask, leftStickX, leftStickY);
        return true;
    }

    private static native void nativeUpdateOverlayState(long buttonsMask, float stickX, float stickY);
    private static native void nativeUpdateTouchPoint(int fingerId, boolean active, int x, int y, int diameter);
}
