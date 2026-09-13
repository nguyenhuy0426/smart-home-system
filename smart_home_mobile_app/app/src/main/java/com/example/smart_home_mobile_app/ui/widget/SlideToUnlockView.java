package com.example.smart_home_mobile_app.ui.widget;

import android.animation.Animator;
import android.animation.AnimatorListenerAdapter;
import android.animation.ValueAnimator;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.LinearGradient;
import android.graphics.Matrix;
import android.graphics.Outline;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RadialGradient;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.provider.Settings;
import android.text.TextPaint;
import android.util.AttributeSet;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.ViewOutlineProvider;
import android.view.ViewParent;
import android.view.animation.DecelerateInterpolator;
import android.view.animation.LinearInterpolator;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import androidx.appcompat.content.res.AppCompatResources;

import com.example.smart_home_mobile_app.R;

import java.util.Random;

/**
 * Slide-to-unlock control shaped after the iPhone 3/4/5 lock screen: the thumb is
 * dragged across a track of water, riding a wave that swells with the drag speed
 * and leaving a trail of bubbles behind it.
 *
 * <p>Everything is painted in {@link #onDraw(Canvas)}. minSdk 24 rules out
 * {@code RenderEffect} (API 31) and {@code RuntimeShader} (API 33), so the water is
 * a sine {@link Path} filled with a {@link LinearGradient} and the bubbles are a
 * fixed particle pool. That is also why this is a {@link View} and not a
 * {@code ViewGroup}: the wave has to be drawn between the track and the thumb, an
 * order child views cannot express.
 *
 * <p>Nothing in the draw or frame path allocates.
 */
public class SlideToUnlockView extends View {

    /** Fired once, when the thumb has been dragged the whole way across. */
    public interface OnUnlockListener {
        void onUnlocked();
    }

    /** Fraction of the travel past which the release completes instead of springing back. */
    private static final float UNLOCK_THRESHOLD = 0.85f;
    private static final int MAX_BUBBLES = 24;
    private static final long SETTLE_DURATION_MS = 280L;
    private static final long SHIMMER_PERIOD_MS = 2600L;

    // Wave shape. Phases run in opposite directions so the two layers cross.
    private static final float WAVE_CYCLES = 2.4f;
    private static final float PHASE_SPEED_FRONT = 0.0027f;   // radians per ms
    private static final float PHASE_SPEED_BACK = -0.0018f;
    /** Idle water line, as a fraction of the track height. */
    private static final float WATER_LEVEL_IDLE = 0.60f;
    /** How much further the water rises across a full drag. */
    private static final float WATER_LEVEL_RISE = 0.28f;

    // Bubbles per millisecond, while dragging and per px/ms of drag speed.
    private static final float BUBBLE_RATE_BASE = 0.004f;
    private static final float BUBBLE_RATE_PER_SPEED = 0.030f;

    // Colours lifted from bg_onboarding_glass / bg_onboarding_icon_glass so the
    // slider still reads as the same piece of frosted glass it replaces.
    private static final int TRACK_TOP = 0x6B2A170D;
    private static final int TRACK_MIDDLE = 0x80593622;
    private static final int TRACK_BOTTOM = 0x5226150C;
    private static final int TRACK_STROKE = 0xCCF9E8D8;
    private static final int WATER_BACK_TOP = 0x3DF0A84A;
    private static final int WATER_BACK_BOTTOM = 0x1FA35E17;
    private static final int WATER_MID_TOP = 0x66F3B25C;
    private static final int WATER_MID_BOTTOM = 0x2EB06A1E;
    private static final int WATER_FRONT_TOP = 0xAAF7C77A;
    private static final int WATER_FRONT_BOTTOM = 0x55C4761F;
    private static final int GLOW_INNER = 0x59FFE0B2;
    private static final int GLOW_OUTER = 0x00FFE0B2;
    private static final int THUMB_TOP = 0x7AF7E1CD;
    private static final int THUMB_BOTTOM = 0xE234190F;
    private static final int THUMB_STROKE = 0x80FFFFFF;
    private static final int BUBBLE_COLOR = 0xFFFDE9CC;
    private static final int HINT_DIM = 0xFFB07A3A;
    private static final int HINT_BRIGHT = 0xFFFFF3E2;
    private static final int CHEVRON_COLOR = 0xFFF0A84A;

    private final Paint trackPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint strokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint waveBackPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint waveMidPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint waveFrontPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint glowPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint thumbPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint thumbStrokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint bubblePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint bubbleGlintPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final TextPaint hintPaint = new TextPaint(Paint.ANTI_ALIAS_FLAG);
    private final Paint chevronPaint = new Paint(Paint.ANTI_ALIAS_FLAG);

    private final Path trackPath = new Path();
    private final Path wavePath = new Path();
    private final RectF trackRect = new RectF();
    private final Matrix shimmerMatrix = new Matrix();
    private final Matrix glowMatrix = new Matrix();
    private final Bubble[] bubbles = new Bubble[MAX_BUBBLES];
    private final Random random = new Random();

    private float thumbInset;
    private float strokeWidth;
    private float waveStep;
    private float bubbleMinRadius;
    private float bubbleMaxRadius;
    private float bubbleGrowth;
    private float chevronMarginEnd;
    private int touchSlop;

    private float progress;
    private float thumbRadius;
    private float travel;
    private float waveNumber;
    private float waveAmpIdle;
    private float waveAmpMax;
    private float waveAmp;
    private float phaseFront;
    private float phaseBack;
    private float shimmerPhase;
    /** Smoothed drag speed in px/ms; feeds both the wave amplitude and the bubble rate. */
    private float dragSpeed;
    private float spawnCredit;
    private float lastThumbX;

    private boolean dragging;
    private boolean unlocked;
    private boolean motionEnabled = true;
    private float downX;
    private float downProgress;
    private long lastFrameNanos;

    @Nullable
    private ValueAnimator waveAnimator;
    @Nullable
    private ValueAnimator settleAnimator;
    @Nullable
    private OnUnlockListener unlockListener;
    @Nullable
    private Drawable thumbIcon;

    private String hintText = "";
    private float hintWidth;
    private String chevrons = "›››";
    private float chevronWidth;

    public SlideToUnlockView(Context context) {
        super(context);
        init(context);
    }

    public SlideToUnlockView(Context context, @Nullable AttributeSet attrs) {
        super(context, attrs);
        init(context);
    }

    public SlideToUnlockView(Context context, @Nullable AttributeSet attrs, int defStyleAttr) {
        super(context, attrs, defStyleAttr);
        init(context);
    }

    private void init(Context context) {
        float density = getResources().getDisplayMetrics().density;
        thumbInset = 8f * density;
        strokeWidth = 1f * density;
        waveStep = 5f * density;
        bubbleMinRadius = 1.4f * density;
        bubbleMaxRadius = 4.2f * density;
        bubbleGrowth = 0.0006f * density;
        chevronMarginEnd = 18f * density;
        waveAmpIdle = 2.2f * density;
        waveAmpMax = 8f * density;
        waveAmp = waveAmpIdle;
        touchSlop = ViewConfiguration.get(context).getScaledTouchSlop();

        strokePaint.setStyle(Paint.Style.STROKE);
        strokePaint.setStrokeWidth(strokeWidth);
        strokePaint.setColor(TRACK_STROKE);

        thumbStrokePaint.setStyle(Paint.Style.STROKE);
        thumbStrokePaint.setStrokeWidth(strokeWidth);
        thumbStrokePaint.setColor(THUMB_STROKE);

        bubblePaint.setStyle(Paint.Style.STROKE);
        bubblePaint.setStrokeWidth(Math.max(1f, 0.9f * density));
        bubblePaint.setColor(BUBBLE_COLOR);
        bubbleGlintPaint.setStyle(Paint.Style.FILL);
        bubbleGlintPaint.setColor(BUBBLE_COLOR);

        hintPaint.setTextSize(15f * density);
        hintPaint.setTextAlign(Paint.Align.CENTER);
        hintPaint.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));

        chevronPaint.setTextSize(28f * density);
        chevronPaint.setColor(CHEVRON_COLOR);
        chevronPaint.setTypeface(Typeface.create("sans-serif-light", Typeface.NORMAL));

        for (int i = 0; i < bubbles.length; i++) {
            bubbles[i] = new Bubble();
        }

        thumbIcon = AppCompatResources.getDrawable(context, R.drawable.ic_onboarding_home);
        setHintText(context.getString(R.string.onboarding_slide_hint));
        chevronWidth = chevronPaint.measureText(chevrons);

        // TalkBack cannot drag, so the control also answers a plain click. Being
        // clickable is what makes the framework route ACTION_CLICK to performClick().
        setContentDescription(context.getString(R.string.get_started_accessibility));
        setClickable(true);
        setFocusable(true);

        // Elevation only casts a shadow when the view has an outline, and this one
        // has no background drawable to derive it from.
        setOutlineProvider(new ViewOutlineProvider() {
            @Override
            public void getOutline(View view, Outline outline) {
                outline.setRoundRect(0, 0, view.getWidth(), view.getHeight(),
                        view.getHeight() / 2f);
            }
        });
    }

    public void setOnUnlockListener(@Nullable OnUnlockListener listener) {
        this.unlockListener = listener;
    }

    /** Replaces the shimmering hint drawn along the track. */
    public void setHintText(@Nullable String text) {
        hintText = text == null ? "" : text;
        hintWidth = hintPaint.measureText(hintText);
        buildShimmer();
        invalidate();
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        if (w <= 0 || h <= 0) {
            return;
        }
        float inset = strokeWidth / 2f;
        trackRect.set(inset, inset, w - inset, h - inset);
        float radius = trackRect.height() / 2f;
        trackPath.reset();
        trackPath.addRoundRect(trackRect, radius, radius, Path.Direction.CW);

        thumbRadius = (h - 2f * thumbInset) / 2f;
        travel = w - 2f * (thumbInset + thumbRadius);
        waveNumber = (float) (2 * Math.PI * WAVE_CYCLES / w);

        trackPaint.setShader(new LinearGradient(0, 0, 0, h,
                new int[]{TRACK_TOP, TRACK_MIDDLE, TRACK_BOTTOM},
                new float[]{0f, 0.5f, 1f}, Shader.TileMode.CLAMP));
        waveBackPaint.setShader(new LinearGradient(0, h * 0.2f, 0, h,
                WATER_BACK_TOP, WATER_BACK_BOTTOM, Shader.TileMode.CLAMP));
        waveMidPaint.setShader(new LinearGradient(0, h * 0.2f, 0, h,
                WATER_MID_TOP, WATER_MID_BOTTOM, Shader.TileMode.CLAMP));
        waveFrontPaint.setShader(new LinearGradient(0, h * 0.2f, 0, h,
                WATER_FRONT_TOP, WATER_FRONT_BOTTOM, Shader.TileMode.CLAMP));
        thumbPaint.setShader(new LinearGradient(0, thumbInset, 0, h - thumbInset,
                THUMB_TOP, THUMB_BOTTOM, Shader.TileMode.CLAMP));
        // Centred on the origin and moved with a local matrix, so the glow can
        // follow the thumb without rebuilding the shader every frame.
        glowPaint.setShader(new RadialGradient(0, 0, thumbRadius * 1.9f,
                GLOW_INNER, GLOW_OUTER, Shader.TileMode.CLAMP));
        buildShimmer();
    }

    private void buildShimmer() {
        if (hintWidth <= 0f) {
            hintPaint.setShader(null);
            hintPaint.setColor(HINT_DIM);
            return;
        }
        hintPaint.setShader(new LinearGradient(0, 0, hintWidth, 0,
                new int[]{HINT_DIM, HINT_BRIGHT, HINT_DIM},
                new float[]{0f, 0.5f, 1f}, Shader.TileMode.CLAMP));
    }

    // ---------------------------------------------------------------- drawing

    @Override
    protected void onDraw(@NonNull Canvas canvas) {
        float w = getWidth();
        float h = getHeight();
        if (w <= 0f || h <= 0f) {
            return;
        }
        float thumbCx = thumbInset + thumbRadius + progress * travel;
        float surfaceY = h * (WATER_LEVEL_IDLE - WATER_LEVEL_RISE * progress);

        int layer = canvas.save();
        canvas.clipPath(trackPath);
        canvas.drawPath(trackPath, trackPaint);

        buildWave(surfaceY + waveAmp * 0.9f, phaseBack, waveAmp * 0.65f, w, h);
        canvas.drawPath(wavePath, waveBackPaint);
        buildWave(surfaceY, phaseFront, waveAmp, w, h);
        canvas.drawPath(wavePath, waveMidPaint);
        // The same crest, redrawn brighter behind the thumb: that lit stretch is
        // what reads as progress.
        int fillLayer = canvas.save();
        canvas.clipRect(0f, 0f, thumbCx, h);
        canvas.drawPath(wavePath, waveFrontPaint);
        canvas.restoreToCount(fillLayer);

        glowMatrix.setTranslate(thumbCx, h / 2f);
        Shader glow = glowPaint.getShader();
        if (glow != null) {
            glow.setLocalMatrix(glowMatrix);
        }
        canvas.drawCircle(thumbCx, h / 2f, thumbRadius * 1.9f, glowPaint);

        drawBubbles(canvas);
        drawHint(canvas, w, h);
        canvas.restoreToCount(layer);

        drawThumb(canvas, thumbCx, h);
        // Drawn last so the rim also covers the hard edge left by clipPath().
        canvas.drawPath(trackPath, strokePaint);
    }

    private void buildWave(float surfaceY, float phase, float amplitude, float w, float h) {
        wavePath.reset();
        wavePath.moveTo(0f, h);
        wavePath.lineTo(0f, surfaceY + amplitude * (float) Math.sin(phase));
        for (float x = waveStep; x < w; x += waveStep) {
            wavePath.lineTo(x, surfaceY + amplitude * (float) Math.sin(waveNumber * x + phase));
        }
        wavePath.lineTo(w, surfaceY + amplitude * (float) Math.sin(waveNumber * w + phase));
        wavePath.lineTo(w, h);
        wavePath.close();
    }

    private void drawBubbles(Canvas canvas) {
        for (Bubble bubble : bubbles) {
            if (!bubble.active) {
                continue;
            }
            int alpha = (int) (255f * clamp(bubble.alpha, 0f, 1f));
            bubblePaint.setAlpha(alpha);
            canvas.drawCircle(bubble.x, bubble.y, bubble.radius, bubblePaint);
            bubbleGlintPaint.setAlpha((int) (alpha * 0.7f));
            canvas.drawCircle(bubble.x - bubble.radius * 0.32f, bubble.y - bubble.radius * 0.36f,
                    bubble.radius * 0.26f, bubbleGlintPaint);
        }
    }

    private void drawHint(Canvas canvas, float w, float h) {
        float fade = clamp(1f - progress * 1.6f, 0f, 1f);
        if (fade <= 0f) {
            return;
        }
        Paint.FontMetrics metrics = hintPaint.getFontMetrics();
        float baseline = h / 2f - (metrics.ascent + metrics.descent) / 2f;
        if (!hintText.isEmpty()) {
            float left = w / 2f - hintWidth / 2f;
            // Sweep the bright band from just before the text to just past it.
            shimmerMatrix.setTranslate(left + (shimmerPhase * 3f - 1.5f) * hintWidth, 0f);
            Shader shimmer = hintPaint.getShader();
            if (shimmer != null) {
                shimmer.setLocalMatrix(shimmerMatrix);
            }
            hintPaint.setAlpha((int) (255f * fade));
            canvas.drawText(hintText, w / 2f, baseline, hintPaint);
        }
        float pulse = 0.55f + 0.45f * (float) Math.sin(shimmerPhase * 2f * Math.PI);
        chevronPaint.setAlpha((int) (255f * fade * pulse));
        Paint.FontMetrics chevronMetrics = chevronPaint.getFontMetrics();
        float chevronBaseline = h / 2f - (chevronMetrics.ascent + chevronMetrics.descent) / 2f;
        canvas.drawText(chevrons, w - chevronMarginEnd - chevronWidth, chevronBaseline, chevronPaint);
    }

    private void drawThumb(Canvas canvas, float thumbCx, float h) {
        float cy = h / 2f;
        float radius = thumbRadius * (dragging ? 1.03f : 1f);
        canvas.drawCircle(thumbCx, cy, radius, thumbPaint);
        canvas.drawCircle(thumbCx, cy, radius - strokeWidth / 2f, thumbStrokePaint);
        if (thumbIcon != null) {
            int iconHalf = (int) (radius * 0.52f);
            thumbIcon.setBounds((int) thumbCx - iconHalf, (int) cy - iconHalf,
                    (int) thumbCx + iconHalf, (int) cy + iconHalf);
            thumbIcon.draw(canvas);
        }
    }

    // ----------------------------------------------------------------- touch

    @Override
    public boolean onTouchEvent(MotionEvent event) {
        if (travel <= 0f) {
            return false;
        }
        switch (event.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                if (unlocked || !isOnThumb(event.getX(), event.getY())) {
                    return false;
                }
                cancelSettle();
                dragging = true;
                downX = event.getX();
                downProgress = progress;
                // The onboarding screen sits inside a fragment container today, but
                // a future pager must not steal the horizontal drag.
                ViewParent parent = getParent();
                if (parent != null) {
                    parent.requestDisallowInterceptTouchEvent(true);
                }
                invalidate();
                return true;
            case MotionEvent.ACTION_MOVE:
                if (!dragging) {
                    return false;
                }
                float x = event.getX();
                if (Math.abs(x - downX) > touchSlop || progress > 0f) {
                    progress = clamp(downProgress + (x - downX) / travel, 0f, 1f);
                }
                invalidate();
                return true;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL:
                if (!dragging) {
                    return false;
                }
                dragging = false;
                ViewParent releaseParent = getParent();
                if (releaseParent != null) {
                    releaseParent.requestDisallowInterceptTouchEvent(false);
                }
                if (event.getActionMasked() == MotionEvent.ACTION_UP
                        && progress >= UNLOCK_THRESHOLD) {
                    settleTo(1f, true);
                } else {
                    settleTo(0f, false);
                }
                return true;
            default:
                return false;
        }
    }

    private boolean isOnThumb(float x, float y) {
        float cx = thumbInset + thumbRadius + progress * travel;
        float cy = getHeight() / 2f;
        float reach = thumbRadius + touchSlop;
        float dx = x - cx;
        float dy = y - cy;
        return dx * dx + dy * dy <= reach * reach;
    }

    private void settleTo(float target, boolean unlockOnEnd) {
        cancelSettle();
        if (progress == target) {
            if (unlockOnEnd) {
                fireUnlock();
            }
            invalidate();
            return;
        }
        ValueAnimator animator = ValueAnimator.ofFloat(progress, target);
        animator.setDuration(SETTLE_DURATION_MS);
        animator.setInterpolator(new DecelerateInterpolator());
        animator.addUpdateListener(a -> {
            progress = (float) a.getAnimatedValue();
            invalidate();
        });
        animator.addListener(new AnimatorListenerAdapter() {
            @Override
            public void onAnimationEnd(Animator animation) {
                settleAnimator = null;
                if (unlockOnEnd) {
                    fireUnlock();
                }
            }
        });
        settleAnimator = animator;
        animator.start();
    }

    private void cancelSettle() {
        if (settleAnimator != null) {
            settleAnimator.cancel();
            settleAnimator = null;
        }
    }

    private void fireUnlock() {
        if (!unlocked) {
            performClick();
        }
    }

    @Override
    public boolean performClick() {
        super.performClick();
        if (unlocked) {
            return true;
        }
        unlocked = true;
        progress = 1f;
        invalidate();
        if (unlockListener != null) {
            unlockListener.onUnlocked();
        }
        return true;
    }

    // ------------------------------------------------------------- lifecycle

    @Override
    protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        motionEnabled = animatorsEnabled();
        startWaveAnimator();
    }

    @Override
    protected void onDetachedFromWindow() {
        stopWaveAnimator();
        cancelSettle();
        super.onDetachedFromWindow();
    }

    @Override
    protected void onWindowVisibilityChanged(int visibility) {
        super.onWindowVisibilityChanged(visibility);
        if (visibility == VISIBLE) {
            startWaveAnimator();
        } else {
            stopWaveAnimator();
        }
    }

    /**
     * Honours the developer option / accessibility setting that turns animations
     * off: the water and the bubbles stop, the thumb stays draggable.
     */
    private boolean animatorsEnabled() {
        float scale = Settings.Global.getFloat(getContext().getContentResolver(),
                Settings.Global.ANIMATOR_DURATION_SCALE, 1f);
        return scale != 0f;
    }

    private void startWaveAnimator() {
        if (!motionEnabled || waveAnimator != null || !isAttachedToWindow()) {
            return;
        }
        lastFrameNanos = 0L;
        ValueAnimator animator = ValueAnimator.ofFloat(0f, 1f);
        animator.setDuration(1000L);
        animator.setRepeatCount(ValueAnimator.INFINITE);
        animator.setInterpolator(new LinearInterpolator());
        animator.addUpdateListener(a -> onFrame());
        waveAnimator = animator;
        animator.start();
    }

    private void stopWaveAnimator() {
        if (waveAnimator != null) {
            waveAnimator.cancel();
            waveAnimator = null;
        }
    }

    /** Advances the water, the shimmer and the bubbles by one frame. */
    private void onFrame() {
        long now = System.nanoTime();
        if (lastFrameNanos == 0L) {
            lastFrameNanos = now;
            return;
        }
        float deltaMs = (now - lastFrameNanos) / 1_000_000f;
        lastFrameNanos = now;
        if (deltaMs <= 0f) {
            return;
        }
        // A frame this long means the view was stalled (a GC, a slow layout); a
        // catch-up step would teleport every bubble, so clamp it instead.
        deltaMs = Math.min(deltaMs, 64f);

        phaseFront += PHASE_SPEED_FRONT * deltaMs;
        phaseBack += PHASE_SPEED_BACK * deltaMs;
        shimmerPhase += deltaMs / SHIMMER_PERIOD_MS;
        if (shimmerPhase > 1f) {
            shimmerPhase -= (int) shimmerPhase;
        }

        float thumbCx = thumbInset + thumbRadius + progress * travel;
        float instantSpeed = dragging ? Math.abs(thumbCx - lastThumbX) / deltaMs : 0f;
        lastThumbX = thumbCx;
        // Exponential smoothing: a raw per-frame speed is far too jittery to drive
        // the wave height with.
        dragSpeed += (instantSpeed - dragSpeed) * Math.min(1f, deltaMs / 60f);
        if (dragSpeed < 0.001f) {
            dragSpeed = 0f;
        }
        waveAmp = waveAmpIdle + Math.min(waveAmpMax - waveAmpIdle, dragSpeed * 30f);

        float h = getHeight();
        float surfaceY = h * (WATER_LEVEL_IDLE - WATER_LEVEL_RISE * progress);
        spawnBubbles(deltaMs, thumbCx, surfaceY, h);
        updateBubbles(deltaMs, surfaceY);
        invalidate();
    }


    private void spawnBubbles(float deltaMs, float thumbCx, float surfaceY, float h) {
        float rate = dragSpeed * BUBBLE_RATE_PER_SPEED + (dragging ? BUBBLE_RATE_BASE : 0f);
        if (rate <= 0f) {
            spawnCredit = 0f;
            return;
        }
        spawnCredit += rate * deltaMs;
        float depth = h - thumbInset - surfaceY;
        while (spawnCredit >= 1f) {
            spawnCredit -= 1f;
            Bubble bubble = findFreeBubble();
            if (bubble == null) {
                spawnCredit = 0f;
                return;
            }
            // Behind the thumb: the wake it drags through the water.
            bubble.x = thumbCx - thumbRadius * (0.35f + random.nextFloat() * 0.55f);
            bubble.y = surfaceY + Math.max(1f, depth) * (0.25f + random.nextFloat() * 0.7f);
            bubble.radius = bubbleMinRadius
                    + random.nextFloat() * (bubbleMaxRadius - bubbleMinRadius);
            bubble.riseSpeed = 0.02f + random.nextFloat() * 0.045f;
            bubble.wobblePhase = random.nextFloat() * 6.283f;
            bubble.wobbleAmp = 0.004f + random.nextFloat() * 0.012f;
            bubble.alpha = 0.55f + random.nextFloat() * 0.45f;
            bubble.fade = bubble.alpha / (700f + random.nextFloat() * 600f);
            bubble.active = true;
        }
    }

    private void updateBubbles(float deltaMs, float surfaceY) {
        for (Bubble bubble : bubbles) {
            if (!bubble.active) {
                continue;
            }
            bubble.y -= bubble.riseSpeed * deltaMs;
            bubble.wobblePhase += 0.007f * deltaMs;
            bubble.x += (float) Math.sin(bubble.wobblePhase) * bubble.wobbleAmp * deltaMs;
            bubble.radius += bubbleGrowth * deltaMs;
            // Bubbles pop at the surface rather than sailing out of the water.
            float fade = bubble.y < surfaceY ? bubble.fade * 6f : bubble.fade;
            bubble.alpha -= fade * deltaMs;
            if (bubble.alpha <= 0f || bubble.radius > bubbleMaxRadius * 1.8f) {
                bubble.active = false;
            }
        }
    }

    @Nullable
    private Bubble findFreeBubble() {
        for (Bubble bubble : bubbles) {
            if (!bubble.active) {
                return bubble;
            }
        }
        return null;
    }

    private static float clamp(float value, float min, float max) {
        return value < min ? min : (value > max ? max : value);
    }

    /** One reusable water bubble; the pool is fixed so no frame allocates. */
    private static final class Bubble {
        float x;
        float y;
        float radius;
        float riseSpeed;
        float wobblePhase;
        float wobbleAmp;
        float alpha;
        float fade;
        boolean active;
    }
}
