package com.android.smarthome.face;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import java.util.Arrays;
import java.util.Collections;
import org.junit.Test;

public final class FacePipelinePolicyTest {
    private static FaceObservation face(long time, float x, double yawProxy,
            double blur, double luma, double identity, double pad) {
        double leftEye = x + 20;
        double rightEye = x + 40;
        double nose = (leftEye + rightEye) / 2.0 + yawProxy * (rightEye - leftEye);
        return new FaceObservation(time, x, 15, 70, 70, 0.95,
                new double[] {leftEye,35,rightEye,35,nose,50,x+24,68,x+46,68},
                blur, luma, 0, 0, 0, identity, pad);
    }

    @Test
    public void trackerKeepsIoUTrackAndRejectsMultipleFaces() {
        FaceTracker tracker = new FaceTracker(0.30, 500);
        FaceTracker.Result first = tracker.update(Collections.singletonList(
                face(0, 10, 0, 80, 120, .7, .9)), 0);
        FaceTracker.Result second = tracker.update(Collections.singletonList(
                face(100, 12, 0, 80, 120, .7, .9)), 100);
        assertEquals(first.trackId, second.trackId);
        assertTrue(tracker.update(Arrays.asList(face(200, 12, 0, 80, 120, .7, .9),
                face(200, 80, 0, 80, 120, .7, .9)), 200).multipleFaces);
        FaceTracker.Result replaced = tracker.update(Collections.singletonList(
                face(800, 80, 0, 80, 120, .7, .9)), 800);
        assertTrue(replaced.trackId != first.trackId);
    }

    @Test
    public void qualityGateChecksSizeBlurExposurePoseAndDetection() {
        FaceQualityGate gate = new FaceQualityGate(48, 50, 45, 210, 20, 15, 20, .80);
        assertEquals(FaceQualityGate.Reason.PASS,
                gate.evaluate(face(0, 10, 0, 80, 120, .7, .9)));
        FaceObservation small = new FaceObservation(0,0,0,30,30,.9,
                new double[10],80,120,0,0,0,.7,.9);
        assertEquals(FaceQualityGate.Reason.TOO_SMALL, gate.evaluate(small));
        assertEquals(FaceQualityGate.Reason.BLUR,
                gate.evaluate(face(0, 10, 0, 20, 120, .7, .9)));
        assertEquals(FaceQualityGate.Reason.EXPOSURE,
                gate.evaluate(face(0, 10, 0, 80, 240, .7, .9)));
    }

    @Test
    public void padWindowRequiresThreeSamplesAcrossSixHundredMs() {
        TemporalConsensus consensus = new TemporalConsensus(.60, .55, .80, 3, 5, 600, 1200);
        assertEquals(TemporalConsensus.Result.WAITING,
                consensus.observe(7, 42, .70, .91, 1000));
        assertEquals(TemporalConsensus.Result.WAITING,
                consensus.observe(7, 42, .68, .90, 1300));
        assertEquals(TemporalConsensus.Result.PAD_READY,
                consensus.observe(7, 42, .62, .92, 1600));
        assertEquals(TemporalConsensus.Result.GRANT, consensus.completeChallenge(7, 42, 1700));
        assertEquals(TemporalConsensus.Result.GRANT, consensus.result());
    }

    @Test
    public void padIdentityTrackAndTimeFailuresDeny() {
        TemporalConsensus lowPad = new TemporalConsensus(.60,.55,.80,3,5,600,1200);
        assertEquals(TemporalConsensus.Result.DENY,
                lowPad.observe(1,1,.7,.2,0));
        TemporalConsensus swap = new TemporalConsensus(.60,.55,.80,3,5,600,1200);
        swap.observe(1,1,.7,.9,0);
        assertEquals(TemporalConsensus.Result.DENY, swap.observe(2,1,.7,.9,100));
        TemporalConsensus stale = new TemporalConsensus(.60,.55,.80,3,5,600,1200);
        stale.observe(1,1,.7,.9,0); stale.observe(1,1,.7,.9,300);
        assertEquals(TemporalConsensus.Result.EXPIRED, stale.observe(1,1,.7,.9,1300));
    }

    @Test
    public void randomizedHeadTurnRequiresCenterTurnAndReturnOnSameTrack() {
        HeadTurnChallenge challenge = new HeadTurnChallenge(
                HeadTurnChallenge.Direction.LEFT, 4000, .12, .20);
        assertEquals(HeadTurnChallenge.Result.WAITING,
                challenge.observe(9, face(0,10,0,80,120,.7,.9).landmarks(), 0));
        assertEquals(HeadTurnChallenge.Result.WAITING,
                challenge.observe(9, face(500,10,-.28,80,120,.7,.9).landmarks(), 500));
        assertEquals(HeadTurnChallenge.Result.PASSED,
                challenge.observe(9, face(900,10,0,80,120,.7,.9).landmarks(), 900));

        HeadTurnChallenge staticFace = new HeadTurnChallenge(
                HeadTurnChallenge.Direction.RIGHT, 1000, .12, .20);
        staticFace.observe(1, face(0,10,0,80,120,.7,.9).landmarks(), 0);
        assertEquals(HeadTurnChallenge.Result.EXPIRED,
                staticFace.observe(1, face(1100,10,0,80,120,.7,.9).landmarks(), 1100));
        HeadTurnChallenge swap = new HeadTurnChallenge(
                HeadTurnChallenge.Direction.RIGHT, 1000, .12, .20);
        swap.observe(1, face(0,10,0,80,120,.7,.9).landmarks(), 0);
        assertEquals(HeadTurnChallenge.Result.DENIED,
                swap.observe(2, face(100,10,.3,80,120,.7,.9).landmarks(), 100));
    }
}
