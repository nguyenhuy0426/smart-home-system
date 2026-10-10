// tests/com/android/smarthome/face/FaceEnrollmentSessionTest.java
package com.android.smarthome.face;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertThrows;
import static org.junit.Assert.assertTrue;

import java.util.List;
import org.junit.Test;

public class FaceEnrollmentSessionTest {

    private static float[] embedding(float seed) {
        float[] value = new float[512];
        value[0] = seed;
        return value;
    }

    @Test
    public void collectsSamplesUntilReady() {
        FaceEnrollmentSession session = new FaceEnrollmentSession(7, 3, 10_000);
        assertEquals(FaceEnrollmentSession.Result.WAITING, session.onSample(embedding(1), 0));
        assertEquals(FaceEnrollmentSession.Result.WAITING, session.onSample(embedding(2), 100));
        assertEquals(FaceEnrollmentSession.Result.READY, session.onSample(embedding(3), 200));
        List<float[]> samples = session.samples();
        assertEquals(3, samples.size());
        assertEquals(7L, session.identityId());
    }

    @Test
    public void expiresAfterTimeout() {
        FaceEnrollmentSession session = new FaceEnrollmentSession(1, 5, 1000);
        assertEquals(FaceEnrollmentSession.Result.WAITING, session.onSample(embedding(1), 0));
        assertEquals(FaceEnrollmentSession.Result.EXPIRED, session.onSample(embedding(2), 2000));
    }

    @Test
    public void terminalResultIsSticky() {
        FaceEnrollmentSession session = new FaceEnrollmentSession(1, 3, 1000);
        session.onSample(embedding(1), 0);
        session.onSample(embedding(2), 0);
        assertEquals(FaceEnrollmentSession.Result.READY, session.onSample(embedding(3), 0));
        assertEquals(FaceEnrollmentSession.Result.READY, session.onSample(embedding(4), 0));
        assertEquals(3, session.samples().size());
    }

    @Test
    public void samplesThrowsBeforeReady() {
        FaceEnrollmentSession session = new FaceEnrollmentSession(1, 3, 1000);
        assertThrows(IllegalStateException.class, session::samples);
    }

    @Test
    public void constructorRejectsInvalidArguments() {
        assertThrows(IllegalArgumentException.class, () -> new FaceEnrollmentSession(0, 3, 1000));
        assertThrows(IllegalArgumentException.class, () -> new FaceEnrollmentSession(1, 2, 1000));
        assertThrows(IllegalArgumentException.class, () -> new FaceEnrollmentSession(1, 9, 1000));
        assertThrows(IllegalArgumentException.class, () -> new FaceEnrollmentSession(1, 3, 0));
    }

    @Test
    public void onlyFaceCommandStartsGatewayCaptureWithoutWaitingForNodeIo() {
        assertTrue(FaceEnrollmentSession.isGatewayStartCommand("*002#"));
        assertFalse(FaceEnrollmentSession.isGatewayStartCommand("*001#"));
        assertFalse(FaceEnrollmentSession.isGatewayStartCommand("*005#"));
        assertFalse(FaceEnrollmentSession.isGatewayStartCommand(null));
        assertEquals(60_000L, FaceEnrollmentSession.DEFAULT_TIMEOUT_MILLIS);
    }
}
