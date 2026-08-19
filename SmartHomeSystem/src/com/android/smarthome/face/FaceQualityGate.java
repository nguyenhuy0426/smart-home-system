package com.android.smarthome.face;

/** Cheap CPU gate run before SFace or PAD. */
public final class FaceQualityGate {
    public enum Reason { PASS, DETECTION, TOO_SMALL, BLUR, EXPOSURE, POSE }
    private final int minimumSize;
    private final double minimumBlur;
    private final double minimumLuma;
    private final double maximumLuma;
    private final double maximumYaw;
    private final double maximumPitch;
    private final double maximumRoll;
    private final double minimumDetection;

    public FaceQualityGate(int minimumSize, double minimumBlur, double minimumLuma,
            double maximumLuma, double maximumYaw, double maximumPitch,
            double maximumRoll, double minimumDetection) {
        if (minimumSize <= 0 || minimumBlur < 0 || minimumLuma < 0
                || maximumLuma <= minimumLuma || minimumDetection < 0
                || minimumDetection > 1) throw new IllegalArgumentException("quality config");
        this.minimumSize = minimumSize; this.minimumBlur = minimumBlur;
        this.minimumLuma = minimumLuma; this.maximumLuma = maximumLuma;
        this.maximumYaw = maximumYaw; this.maximumPitch = maximumPitch;
        this.maximumRoll = maximumRoll; this.minimumDetection = minimumDetection;
    }

    public Reason evaluate(FaceObservation value) {
        if (value.detectionScore < minimumDetection) return Reason.DETECTION;
        if (value.width < minimumSize || value.height < minimumSize) return Reason.TOO_SMALL;
        if (value.blurVariance < minimumBlur) return Reason.BLUR;
        if (value.meanLuma < minimumLuma || value.meanLuma > maximumLuma) return Reason.EXPOSURE;
        if (Math.abs(value.yawDegrees) > maximumYaw
                || Math.abs(value.pitchDegrees) > maximumPitch
                || Math.abs(value.rollDegrees) > maximumRoll) return Reason.POSE;
        return Reason.PASS;
    }
}
