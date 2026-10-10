// src/com/android/smarthome/face/FaceEnrollmentSession.java
package com.android.smarthome.face;

import java.util.ArrayList;
import java.util.List;

public final class FaceEnrollmentSession {
    public static final String START_COMMAND = "*002#";
    public static final long DEFAULT_TIMEOUT_MILLIS = 60_000L;

    public enum Result { WAITING, READY, EXPIRED }

    private final long identityId;
    private final int targetSamples;
    private final long timeoutMillis;
    private final List<float[]> samples = new ArrayList<>();
    private long startedAt = -1;
    private Result result = Result.WAITING;

    public FaceEnrollmentSession(long identityId, int targetSamples, long timeoutMillis) {
        if (identityId <= 0 || targetSamples < 3 || targetSamples > 8 || timeoutMillis <= 0) {
            throw new IllegalArgumentException("session");
        }
        this.identityId = identityId;
        this.targetSamples = targetSamples;
        this.timeoutMillis = timeoutMillis;
    }

    public long identityId() { return identityId; }

    /** Face capture is gateway-local and must not wait for access-node transport I/O. */
    public static boolean isGatewayStartCommand(String command) {
        return START_COMMAND.equals(command);
    }

    public synchronized Result onSample(float[] embedding, long nowMillis) {
        if (embedding == null || embedding.length == 0 || nowMillis < 0) {
            throw new IllegalArgumentException("sample");
        }
        if (result != Result.WAITING) return result;
        if (startedAt < 0) startedAt = nowMillis;
        if (nowMillis - startedAt > timeoutMillis) return terminal(Result.EXPIRED);
        samples.add(embedding.clone());
        if (samples.size() >= targetSamples) return terminal(Result.READY);
        return Result.WAITING;
    }

    public synchronized List<float[]> samples() {
        if (result != Result.READY) throw new IllegalStateException("session not ready");
        List<float[]> copy = new ArrayList<>(samples.size());
        for (float[] sample : samples) copy.add(sample.clone());
        return copy;
    }

    public synchronized Result result() { return result; }

    private Result terminal(Result value) { result = value; return value; }
}
