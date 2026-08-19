package com.android.smarthome.security;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertThrows;

import java.net.ProtocolException;
import org.junit.Test;

public final class FaceAssertionCodecTest {
    private static byte[] bytes(int start, int size) {
        byte[] value = new byte[size];
        for (int i = 0; i < size; i++) value[i] = (byte) (start + i);
        return value;
    }

    @Test
    public void challengeMatchesCanonicalVectorAndRoundTrips() throws Exception {
        FaceAssertionCodec.Challenge challenge = new FaceAssertionCodec.Challenge(
                0x1234, 0x11223344L, 0x55667788L, 0x01020304L, 0x0102030eL,
                new byte[] {0x00,0x11,0x22,0x33,0x44,0x55,0x66,0x77,
                        (byte)0x88,(byte)0x99,(byte)0xaa,(byte)0xbb,
                        (byte)0xcc,(byte)0xdd,(byte)0xee,(byte)0xff});
        byte[] encoded = FaceAssertionCodec.encodeChallenge(challenge);
        assertEquals("0112341122334455667788010203040102030e"
                + "00112233445566778899aabbccddeeff", FaceAssertionCodec.hex(encoded));
        assertEquals(challenge, FaceAssertionCodec.decodeChallenge(encoded));
        assertThrows(ProtocolException.class,
                () -> FaceAssertionCodec.decodeChallenge(new byte[34]));
        assertThrows(ProtocolException.class,
                () -> FaceAssertionCodec.decodeChallenge(new byte[36]));
    }

    @Test
    public void assertionMatchesCanonicalVectorAndRoundTrips() throws Exception {
        byte[] modelHash = bytes(0, FaceAssertionCodec.MODEL_HASH_SIZE);
        byte[] nonce = new byte[] {0x00,0x11,0x22,0x33,0x44,0x55,0x66,0x77,
                (byte)0x88,(byte)0x99,(byte)0xaa,(byte)0xbb,
                (byte)0xcc,(byte)0xdd,(byte)0xee,(byte)0xff};
        FaceAssertionCodec.Claims claims = new FaceAssertionCodec.Claims(
                bytes(1, FaceAssertionCodec.KEY_ID_SIZE), 0x1234,
                0x11223344L, 0x55667788L, 0x01020304L, 0x0102030eL,
                FaceAssertionCodec.DECISION_GRANT, FaceAssertionCodec.EVIDENCE_ALL,
                1, modelHash, nonce);
        byte[] signature = bytes(1, FaceAssertionCodec.SIGNATURE_SIZE);
        byte[] encoded = FaceAssertionCodec.encodeAssertion(claims, signature);
        assertEquals("01010203040506070812341122334455667788010203040102030e010f0001"
                + "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f"
                + "00112233445566778899aabbccddeeff"
                + "0102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f20"
                + "2122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f40",
                FaceAssertionCodec.hex(encoded));
        FaceAssertionCodec.Assertion decoded = FaceAssertionCodec.decodeAssertion(encoded);
        assertEquals(claims, decoded.claims);
        assertArrayEquals(signature, decoded.signature);
    }

    @Test
    public void rejectsMalformedUnsignedAndReservedValues() {
        byte[] keyId = bytes(1, FaceAssertionCodec.KEY_ID_SIZE);
        byte[] hash = bytes(0, FaceAssertionCodec.MODEL_HASH_SIZE);
        byte[] nonce = bytes(1, FaceAssertionCodec.NONCE_SIZE);
        assertThrows(IllegalArgumentException.class, () -> new FaceAssertionCodec.Claims(
                keyId, 0, 1, 1, 1, 2, FaceAssertionCodec.DECISION_GRANT,
                FaceAssertionCodec.EVIDENCE_ALL, 1, hash, nonce));
        assertThrows(IllegalArgumentException.class, () -> new FaceAssertionCodec.Claims(
                keyId, 1, 1, 1, 2, 1, FaceAssertionCodec.DECISION_GRANT,
                FaceAssertionCodec.EVIDENCE_ALL, 1, hash, nonce));
        assertThrows(IllegalArgumentException.class, () -> new FaceAssertionCodec.Claims(
                keyId, 1, 1, 1, 1, 2, 3,
                FaceAssertionCodec.EVIDENCE_ALL, 1, hash, nonce));
        assertThrows(IllegalArgumentException.class, () -> new FaceAssertionCodec.Claims(
                keyId, 1, 1, 1, 1, 2, FaceAssertionCodec.DECISION_GRANT,
                0x80, 1, hash, nonce));
        assertThrows(IllegalArgumentException.class, () -> new FaceAssertionCodec.Claims(
                keyId, 1, 1, 1, 1, 2, FaceAssertionCodec.DECISION_GRANT,
                FaceAssertionCodec.EVIDENCE_ALL, 1, hash, new byte[16]));
    }
}
