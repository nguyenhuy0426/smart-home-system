// src/com/android/smarthome/face/FaceMatchPolicy.java
package com.android.smarthome.face;

import java.util.List;

public final class FaceMatchPolicy {

    public static final class Candidate {
        public final long identityId;
        public final double score;

        public Candidate(long identityId, double score) {
            if (identityId <= 0 || !Double.isFinite(score)) {
                throw new IllegalArgumentException("candidate");
            }
            this.identityId = identityId;
            this.score = score;
        }
    }

    public static final class Match {
        public final long identityId;
        public final double score;

        Match(long identityId, double score) {
            this.identityId = identityId;
            this.score = score;
        }
    }

    private final double cosineThreshold;
    private final double secondBestMargin;

    public FaceMatchPolicy(double cosineThreshold, double secondBestMargin) {
        if (cosineThreshold < 0 || cosineThreshold > 1 || secondBestMargin < 0) {
            throw new IllegalArgumentException("policy");
        }
        this.cosineThreshold = cosineThreshold;
        this.secondBestMargin = secondBestMargin;
    }

    public Match evaluate(List<Candidate> candidates) {
        if (candidates.isEmpty()) return null;
        Candidate best = null;
        Candidate secondBest = null;
        for (Candidate candidate : candidates) {
            if (best == null || candidate.score > best.score) {
                secondBest = best;
                best = candidate;
            } else if (secondBest == null || candidate.score > secondBest.score) {
                secondBest = candidate;
            }
        }
        if (best.score < cosineThreshold) return null;
        if (secondBest != null && (best.score - secondBest.score) < secondBestMargin) return null;
        return new Match(best.identityId, best.score);
    }
}
