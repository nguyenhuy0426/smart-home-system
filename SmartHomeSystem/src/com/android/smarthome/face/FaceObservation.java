package com.android.smarthome.face;

import java.util.Arrays;

/** One detector observation plus downstream scalar scores; image data is never retained. */
public final class FaceObservation {
    public final long timestampMillis;
    public final float x;
    public final float y;
    public final float width;
    public final float height;
    public final double detectionScore;
    private final double[] landmarks;
    public final double blurVariance;
    public final double meanLuma;
    public final double yawDegrees;
    public final double pitchDegrees;
    public final double rollDegrees;
    public final double identityScore;
    public final double padScore;

    public FaceObservation(long timestampMillis, float x, float y, float width,
            float height, double detectionScore, double[] landmarks,
            double blurVariance, double meanLuma, double yawDegrees,
            double pitchDegrees, double rollDegrees, double identityScore,
            double padScore) {
        if (timestampMillis < 0 || x < 0 || y < 0 || width <= 0 || height <= 0
                || landmarks == null || landmarks.length != 10
                || !finite(detectionScore, blurVariance, meanLuma, yawDegrees,
                        pitchDegrees, rollDegrees, identityScore, padScore)) {
            throw new IllegalArgumentException("invalid face observation");
        }
        this.timestampMillis = timestampMillis; this.x = x; this.y = y;
        this.width = width; this.height = height; this.detectionScore = detectionScore;
        this.landmarks = landmarks.clone(); this.blurVariance = blurVariance;
        this.meanLuma = meanLuma; this.yawDegrees = yawDegrees;
        this.pitchDegrees = pitchDegrees; this.rollDegrees = rollDegrees;
        this.identityScore = identityScore; this.padScore = padScore;
    }

    public double[] landmarks() { return landmarks.clone(); }

    public double iou(FaceObservation other) {
        float left = Math.max(x, other.x); float top = Math.max(y, other.y);
        float right = Math.min(x + width, other.x + other.width);
        float bottom = Math.min(y + height, other.y + other.height);
        double intersection = Math.max(0, right - left) * Math.max(0, bottom - top);
        double union = width * height + other.width * other.height - intersection;
        return union <= 0 ? 0 : intersection / union;
    }

    private static boolean finite(double... values) {
        return Arrays.stream(values).allMatch(Double::isFinite);
    }
}
