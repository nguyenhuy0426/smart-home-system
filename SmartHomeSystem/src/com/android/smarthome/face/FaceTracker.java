package com.android.smarthome.face;

import java.util.List;

/** Single-candidate IoU tracker; multi-face frames are explicit denial inputs. */
public final class FaceTracker {
    public static final class Result {
        public final long trackId;
        public final FaceObservation observation;
        public final boolean multipleFaces;
        public final boolean changed;
        Result(long trackId, FaceObservation observation, boolean multipleFaces, boolean changed) {
            this.trackId = trackId; this.observation = observation;
            this.multipleFaces = multipleFaces; this.changed = changed;
        }
    }

    private final double minimumIou;
    private final long maximumGapMillis;
    private FaceObservation previous;
    private long trackId;
    private long nextTrackId = 1;

    public FaceTracker(double minimumIou, long maximumGapMillis) {
        if (minimumIou <= 0 || minimumIou > 1 || maximumGapMillis <= 0) {
            throw new IllegalArgumentException("tracker configuration");
        }
        this.minimumIou = minimumIou; this.maximumGapMillis = maximumGapMillis;
    }

    public synchronized Result update(List<FaceObservation> faces, long nowMillis) {
        if (faces == null || nowMillis < 0) throw new IllegalArgumentException("faces/time");
        if (faces.size() != 1) {
            if (faces.size() > 1) { previous = null; trackId = 0; }
            return new Result(0, null, faces.size() > 1, false);
        }
        FaceObservation current = faces.get(0);
        boolean continues = previous != null && nowMillis >= previous.timestampMillis
                && nowMillis - previous.timestampMillis <= maximumGapMillis
                && previous.iou(current) >= minimumIou;
        boolean changed = !continues;
        if (!continues) trackId = nextTrackId++;
        previous = current;
        return new Result(trackId, current, false, changed);
    }

    public synchronized void reset() { previous = null; trackId = 0; }
}
