package com.android.smarthome.face;

/** Bounded identity/PAD sample window followed by an external active challenge. */
public final class TemporalConsensus {
    public enum Result { WAITING, PAD_READY, GRANT, DENY, EXPIRED }
    private final double identityEnter;
    private final double identityKeep;
    private final double minimumPad;
    private final int minimumSamples;
    private final int maximumSamples;
    private final long minimumWindowMillis;
    private final long maximumWindowMillis;
    private Result result = Result.WAITING;
    private long trackId;
    private long identityId;
    private long firstAt = -1;
    private int samples;

    public TemporalConsensus(double identityEnter, double identityKeep,
            double minimumPad, int minimumSamples, int maximumSamples,
            long minimumWindowMillis, long maximumWindowMillis) {
        if (identityEnter <= identityKeep || identityKeep < 0 || identityEnter > 1
                || minimumPad < 0 || minimumPad > 1 || minimumSamples < 1
                || maximumSamples < minimumSamples || minimumWindowMillis < 0
                || maximumWindowMillis < minimumWindowMillis) {
            throw new IllegalArgumentException("consensus config");
        }
        this.identityEnter = identityEnter; this.identityKeep = identityKeep;
        this.minimumPad = minimumPad; this.minimumSamples = minimumSamples;
        this.maximumSamples = maximumSamples; this.minimumWindowMillis = minimumWindowMillis;
        this.maximumWindowMillis = maximumWindowMillis;
    }

    public synchronized Result observe(long observedTrackId, long observedIdentityId,
            double identityScore, double padScore, long nowMillis) {
        if (result != Result.WAITING) return result;
        if (observedTrackId <= 0 || observedIdentityId <= 0 || nowMillis < 0
                || !Double.isFinite(identityScore) || !Double.isFinite(padScore)) {
            return terminal(Result.DENY);
        }
        if (firstAt < 0) {
            if (identityScore < identityEnter) return Result.WAITING;
            firstAt = nowMillis; trackId = observedTrackId; identityId = observedIdentityId;
        } else if (trackId != observedTrackId || identityId != observedIdentityId
                || identityScore < identityKeep) {
            return terminal(Result.DENY);
        }
        if (nowMillis < firstAt || nowMillis - firstAt > maximumWindowMillis) {
            return terminal(Result.EXPIRED);
        }
        if (padScore < minimumPad) return terminal(Result.DENY);
        samples++;
        if (samples >= minimumSamples && nowMillis - firstAt >= minimumWindowMillis) {
            result = Result.PAD_READY;
        } else if (samples >= maximumSamples) {
            result = Result.DENY;
        }
        return result;
    }

    public synchronized Result completeChallenge(long observedTrackId,
            long observedIdentityId, long nowMillis) {
        if (result == Result.GRANT || result == Result.DENY || result == Result.EXPIRED) return result;
        if (result != Result.PAD_READY || observedTrackId != trackId
                || observedIdentityId != identityId || nowMillis < firstAt) {
            return terminal(Result.DENY);
        }
        return terminal(Result.GRANT);
    }

    public synchronized Result result() { return result; }
    public synchronized void reset() {
        result = Result.WAITING; trackId = 0; identityId = 0; firstAt = -1; samples = 0;
    }
    private Result terminal(Result terminal) { result = terminal; return result; }
}
