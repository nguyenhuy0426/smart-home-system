// tests/com/android/smarthome/face/FaceMatchPolicyTest.java
package com.android.smarthome.face;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertThrows;

import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import org.junit.Test;

public class FaceMatchPolicyTest {

    private static FaceMatchPolicy.Candidate candidate(long id, double score) {
        return new FaceMatchPolicy.Candidate(id, score);
    }

    @Test
    public void rejectsWhenNoCandidates() {
        FaceMatchPolicy policy = new FaceMatchPolicy(.40, .05);
        assertNull(policy.evaluate(Collections.emptyList()));
    }

    @Test
    public void rejectsWhenBestBelowThreshold() {
        FaceMatchPolicy policy = new FaceMatchPolicy(.40, .05);
        List<FaceMatchPolicy.Candidate> candidates = Arrays.asList(candidate(1, .35));
        assertNull(policy.evaluate(candidates));
    }

    @Test
    public void rejectsWhenSecondBestTooClose() {
        FaceMatchPolicy policy = new FaceMatchPolicy(.40, .05);
        List<FaceMatchPolicy.Candidate> candidates = Arrays.asList(candidate(1, .50), candidate(2, .47));
        assertNull(policy.evaluate(candidates));
    }

    @Test
    public void acceptsClearBestMatch() {
        FaceMatchPolicy policy = new FaceMatchPolicy(.40, .05);
        List<FaceMatchPolicy.Candidate> candidates = Arrays.asList(candidate(1, .60), candidate(2, .40));
        FaceMatchPolicy.Match match = policy.evaluate(candidates);
        assertNotNull(match);
        assertEquals(1L, match.identityId);
        assertEquals(.60, match.score, 1e-9);
    }

    @Test
    public void acceptsSingleCandidateAboveThreshold() {
        FaceMatchPolicy policy = new FaceMatchPolicy(.40, .05);
        FaceMatchPolicy.Match match = policy.evaluate(Arrays.asList(candidate(9, .90)));
        assertNotNull(match);
        assertEquals(9L, match.identityId);
    }

    @Test
    public void constructorRejectsInvalidRanges() {
        assertThrows(IllegalArgumentException.class, () -> new FaceMatchPolicy(-.1, .05));
        assertThrows(IllegalArgumentException.class, () -> new FaceMatchPolicy(1.1, .05));
        assertThrows(IllegalArgumentException.class, () -> new FaceMatchPolicy(.40, -.01));
    }
}
