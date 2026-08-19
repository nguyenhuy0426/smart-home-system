package com.android.smarthome.mesh;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertThrows;
import static org.junit.Assert.assertTrue;

import com.android.smarthome.security.FaceAssertionCodec;
import java.net.ProtocolException;
import org.junit.Test;

public final class MeshVendorCodecTest {
    private static byte[] bytes(int start, int size) {
        byte[] value = new byte[size];
        for (int i = 0; i < size; i++) value[i] = (byte) (start + i);
        return value;
    }

    @Test
    public void keypadVectorIsExactAndContainsNoSecretLength() throws Exception {
        byte[] encoded = MeshVendorCodec.encodeKeypadActivity(0x11223344L,
                0x55667788L, 1);
        assertArrayEquals(new byte[] {1,0x11,0x22,0x33,0x44,0x55,0x66,0x77,
                (byte)0x88,1}, encoded);
        MeshMessages.KeypadActivity value = MeshVendorCodec.decodeKeypadActivity(encoded);
        assertEquals(0x11223344L, value.bootId);
        assertEquals(0x55667788L, value.sequence);
        assertEquals(1, value.flags);
        assertThrows(ProtocolException.class,
                () -> MeshVendorCodec.decodeKeypadActivity(new byte[] {1,0,0}));
    }

    @Test
    public void fixedMessagesRoundTrip() throws Exception {
        byte[] eventId = bytes(1, 16);
        MeshMessages.AccessStatus status = new MeshMessages.AccessStatus(eventId, 3, 2, 3);
        assertEquals(status, MeshVendorCodec.decodeAccessStatus(
                MeshVendorCodec.encodeAccessStatus(status)));

        MeshMessages.ChallengeRequest request = new MeshMessages.ChallengeRequest(
                0xffffffffL, 0x80000000L);
        assertEquals(request, MeshVendorCodec.decodeChallengeRequest(
                MeshVendorCodec.encodeChallengeRequest(request)));

        FaceAssertionCodec.Challenge challenge = new FaceAssertionCodec.Challenge(
                1, 2, 3, 4, 14, bytes(1, 16));
        assertEquals(challenge, MeshVendorCodec.decodeChallengeResponse(
                MeshVendorCodec.encodeChallengeResponse(challenge)));

        FaceAssertionCodec.Claims claims = new FaceAssertionCodec.Claims(
                bytes(1, 8), 1, 2, 3, 4, 14, FaceAssertionCodec.DECISION_GRANT,
                FaceAssertionCodec.EVIDENCE_ALL, 1, bytes(1, 32), bytes(1, 16));
        byte[] signature = bytes(1, 64);
        FaceAssertionCodec.Assertion assertion = MeshVendorCodec.decodeFaceAssertion(
                MeshVendorCodec.encodeFaceAssertion(claims, signature));
        assertEquals(claims, assertion.claims);
        assertArrayEquals(signature, assertion.signature);

        MeshMessages.AssertionResult result = new MeshMessages.AssertionResult(
                bytes(1, 16), true, 7);
        assertEquals(result, MeshVendorCodec.decodeAssertionResult(
                MeshVendorCodec.encodeAssertionResult(result)));

        MeshMessages.Enrollment enrollment = new MeshMessages.Enrollment(
                MeshMessages.Enrollment.ACTION_START, bytes(1, 16));
        assertEquals(enrollment, MeshVendorCodec.decodeEnrollment(
                MeshVendorCodec.encodeEnrollment(enrollment)));
    }

    @Test
    public void dispatcherRejectsUnknownVersionLengthsAndReservedValues() {
        assertThrows(ProtocolException.class,
                () -> MeshVendorCodec.decode(0x0a, new byte[] {1}));
        assertThrows(ProtocolException.class,
                () -> MeshVendorCodec.decode(MeshVendorCodec.OP_KEYPAD_ACTIVITY,
                        new byte[MeshVendorCodec.KEYPAD_ACTIVITY_SIZE + 1]));
        byte[] keypad = MeshVendorCodec.encodeKeypadActivity(1, 1, 1);
        keypad[0] = 2;
        assertThrows(ProtocolException.class,
                () -> MeshVendorCodec.decodeKeypadActivity(keypad));
        assertThrows(IllegalArgumentException.class,
                () -> new MeshMessages.KeypadActivity(1, 1, 2));
        assertThrows(IllegalArgumentException.class,
                () -> new MeshMessages.AccessStatus(bytes(1, 16), 4, 0, 0));
        assertThrows(IllegalArgumentException.class,
                () -> new MeshMessages.AssertionResult(new byte[16], true, 0));
        assertThrows(IllegalArgumentException.class,
                () -> new MeshMessages.Enrollment(4, bytes(1, 16)));
    }

    @Test
    public void dedupeUsesBootAndSequenceAndEvictsBoundedly() {
        MeshVendorCodec.EventDedupe dedupe = new MeshVendorCodec.EventDedupe(2);
        assertTrue(dedupe.accept(1, 1));
        assertFalse(dedupe.accept(1, 1));
        assertTrue(dedupe.accept(1, 2));
        assertTrue(dedupe.accept(2, 1));
        assertTrue(dedupe.accept(1, 1));
    }
}
