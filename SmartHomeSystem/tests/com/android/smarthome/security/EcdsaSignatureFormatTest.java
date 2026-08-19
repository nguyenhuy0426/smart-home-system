package com.android.smarthome.security;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertThrows;
import java.math.BigInteger;
import java.security.SignatureException;
import org.junit.Test;

public final class EcdsaSignatureFormatTest {
    private static byte[] scalar(BigInteger value) {
        byte[] raw = new byte[32]; byte[] encoded = value.toByteArray();
        int source = encoded.length > 32 ? encoded.length - 32 : 0;
        System.arraycopy(encoded, source, raw, 32 - (encoded.length - source), encoded.length - source);
        return raw;
    }

    @Test public void highBitPaddingRoundTrips() throws Exception {
        byte[] raw = new byte[64];
        System.arraycopy(scalar(new BigInteger("80",16)),0,raw,0,32);
        System.arraycopy(scalar(BigInteger.ONE),0,raw,32,32);
        byte[] der = EcdsaSignatureFormat.rawToDer(raw);
        assertEquals(0, der[4]);
        assertArrayEquals(raw,EcdsaSignatureFormat.derToRawLowS(der));
    }

    @Test public void highSIsNormalizedAndRejectedByCanonicalValidator() throws Exception {
        byte[] raw = new byte[64];
        System.arraycopy(scalar(BigInteger.ONE),0,raw,0,32);
        BigInteger high = EcdsaSignatureFormat.CURVE_ORDER.subtract(BigInteger.ONE);
        System.arraycopy(scalar(high),0,raw,32,32);
        byte[] normalized=EcdsaSignatureFormat.derToRawLowS(EcdsaSignatureFormat.rawToDer(raw));
        assertArrayEquals(scalar(BigInteger.ONE),java.util.Arrays.copyOfRange(normalized,32,64));
        assertThrows(SignatureException.class,()->EcdsaSignatureFormat.requireCanonicalLowS(raw));
        EcdsaSignatureFormat.requireCanonicalLowS(normalized);
    }

    @Test public void zeroNegativeOversizeAndTrailingDataFail() {
        assertThrows(SignatureException.class,()->EcdsaSignatureFormat.rawToDer(new byte[64]));
        assertThrows(SignatureException.class,()->EcdsaSignatureFormat.derToRawLowS(
                new byte[]{0x30,0x06,0x02,0x01,0x01,0x02,0x01,(byte)0x80}));
        assertThrows(SignatureException.class,()->EcdsaSignatureFormat.derToRawLowS(
                new byte[]{0x30,0x06,0x02,0x01,0x01,0x02,0x01,0x01,0x00}));
        assertThrows(SignatureException.class,()->EcdsaSignatureFormat.rawToDer(new byte[63]));
    }
}
