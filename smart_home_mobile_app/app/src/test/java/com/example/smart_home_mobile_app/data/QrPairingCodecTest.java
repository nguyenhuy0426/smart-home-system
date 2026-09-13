package com.example.smart_home_mobile_app.data;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

import org.junit.Test;

/**
 * Mirrors the gateway's SmartHomeSystemUnitTests for QrPairingCodec.kt: the parser must
 * stay byte-compatible with the firmware's prov_qr.c and the gateway's acceptance rules.
 */
public class QrPairingCodecTest {

    /** 16 zero bytes encode to 26 'A' characters (canonical, leftover bits zero). */
    private static final String ZERO_OOB_BASE32 =
            "AAAAAAAAAAAAAAAAAAAAAAAAAA";

    @Test
    public void decodeBase32_zeroVector_yieldsSixteenZeroBytes() {
        byte[] decoded = QrPairingCodec.decodeBase32(ZERO_OOB_BASE32);
        assertNotNull(decoded);
        assertEquals(16, decoded.length);
        assertArrayEquals(new byte[16], decoded);
    }

    @Test
    public void decodeBase32_wrongLength_isRejected() {
        assertNull(QrPairingCodec.decodeBase32(null));
        assertNull(QrPairingCodec.decodeBase32(""));
        assertNull(QrPairingCodec.decodeBase32("AAAA"));
        assertNull(QrPairingCodec.decodeBase32(ZERO_OOB_BASE32.substring(0, 25)));
        assertNull(QrPairingCodec.decodeBase32(ZERO_OOB_BASE32 + "A"));
    }

    @Test
    public void decodeBase32_nonBase32Character_isRejected() {
        // '1', '8', '9', '0' are not in the Base32 alphabet.
        assertNull(QrPairingCodec.decodeBase32("AAAA1111AAAAAAAAAAAAAAAAAA"));
        assertNull(QrPairingCodec.decodeBase32("AAAA8888AAAAAAAAAAAAAAAAAA"));
        assertNull(QrPairingCodec.decodeBase32("AAAA!!!!AAAAAAAAAAAAAAAAAA"));
    }

    @Test
    public void decodeBase32_nonCanonicalPadding_isRejected() {
        // Last character 'B' sets a leftover bit beyond the 128 data bits.
        String nonCanonical = ZERO_OOB_BASE32.substring(0, 25) + "B";
        assertNull(QrPairingCodec.decodeBase32(nonCanonical));
    }

    @Test
    public void parseQrData_validAccPayload_isAccepted() {
        QrPairingCodec.ParsedQrPayload payload =
                QrPairingCodec.parseQrData("SH1:ACC:NODE-ACCESS-01:" + ZERO_OOB_BASE32);
        assertNotNull(payload);
        assertEquals("ACC", payload.nodeType);
        assertEquals("NODE-ACCESS-01", payload.nodeId);
        assertEquals(16, payload.oobSecret.length);
        assertArrayEquals(new byte[16], payload.oobSecret);
    }

    @Test
    public void parseQrData_validEnvPayloadLowercaseType_isUppercased() {
        QrPairingCodec.ParsedQrPayload payload =
                QrPairingCodec.parseQrData("  sh1:env:NODE-ENV-01:" + ZERO_OOB_BASE32 + "  ");
        assertNotNull(payload);
        assertEquals("ENV", payload.nodeType);
        assertEquals("NODE-ENV-01", payload.nodeId);
    }

    @Test
    public void parseQrData_malformedInput_isRejected() {
        assertNull(QrPairingCodec.parseQrData(null));
        assertNull(QrPairingCodec.parseQrData(""));
        assertNull(QrPairingCodec.parseQrData("   "));
        assertNull(QrPairingCodec.parseQrData("SH1:ACC:NODE-01")); // 3 parts
        assertNull(QrPairingCodec.parseQrData("SH2:ACC:NODE-01:" + ZERO_OOB_BASE32)); // prefix
        assertNull(QrPairingCodec.parseQrData("SH1:XYZ:NODE-01:" + ZERO_OOB_BASE32)); // type
        assertNull(QrPairingCodec.parseQrData("SH1:ACC:node-01:" + ZERO_OOB_BASE32)); // lowercase id
        assertNull(QrPairingCodec.parseQrData("SH1:ACC:NODE_01:" + ZERO_OOB_BASE32)); // underscore
        assertNull(QrPairingCodec.parseQrData(
                "SH1:ACC:NODE-ACCESS-012345:" + ZERO_OOB_BASE32)); // id too long
        assertNull(QrPairingCodec.parseQrData("SH1:ACC:NODE-01:AAAAAAAAA")); // bad base32
    }

    @Test
    public void isValidNodeId_matchesFirmwareRules() {
        assertTrue(QrPairingCodec.isValidNodeId("NODE-ACCESS-01"));
        assertTrue(QrPairingCodec.isValidNodeId("A"));
        assertTrue(QrPairingCodec.isValidNodeId("0123456789ABCDEF")); // 16 chars
        assertFalse(QrPairingCodec.isValidNodeId(null));
        assertFalse(QrPairingCodec.isValidNodeId(""));
        assertFalse(QrPairingCodec.isValidNodeId("0123456789ABCDEF0")); // 17 chars
        assertFalse(QrPairingCodec.isValidNodeId("NODE-01_"));
        assertFalse(QrPairingCodec.isValidNodeId("node-01"));
        assertFalse(QrPairingCodec.isValidNodeId("NODE 01"));
    }

    @Test
    public void isValidSsid_boundariesInUtf8Bytes() {
        assertFalse(QrPairingCodec.isValidSsid(null));
        assertFalse(QrPairingCodec.isValidSsid(""));
        assertTrue(QrPairingCodec.isValidSsid("MyWiFi"));
        assertTrue(QrPairingCodec.isValidSsid(repeat("a", 32))); // 32 bytes
        assertFalse(QrPairingCodec.isValidSsid(repeat("a", 33))); // 33 bytes
        assertTrue(QrPairingCodec.isValidSsid(repeat("à", 16)));  // 32 bytes (2 B/char)
        assertFalse(QrPairingCodec.isValidSsid(repeat("à", 17))); // 34 bytes
    }

    @Test
    public void isValidPassword_boundaries() {
        assertFalse(QrPairingCodec.isValidPassword(null));
        assertFalse(QrPairingCodec.isValidPassword(""));
        assertFalse(QrPairingCodec.isValidPassword(repeat("p", 7)));
        assertTrue(QrPairingCodec.isValidPassword(repeat("p", 8)));
        assertTrue(QrPairingCodec.isValidPassword(repeat("p", 63)));
        assertFalse(QrPairingCodec.isValidPassword(repeat("p", 64)));
    }

    @Test
    public void isValidRoomId_boundaries() {
        assertFalse(QrPairingCodec.isValidRoomId(null));
        assertFalse(QrPairingCodec.isValidRoomId(""));
        assertFalse(QrPairingCodec.isValidRoomId("   "));
        assertTrue(QrPairingCodec.isValidRoomId("room_living"));
        assertTrue(QrPairingCodec.isValidRoomId(repeat("r", 63)));
        assertFalse(QrPairingCodec.isValidRoomId(repeat("r", 64)));
    }

    private static String repeat(String value, int count) {
        StringBuilder builder = new StringBuilder(value.length() * count);
        for (int i = 0; i < count; i++) {
            builder.append(value);
        }
        return builder.toString();
    }
}
