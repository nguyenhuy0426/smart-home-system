package com.android.smarthome.camera;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;

import java.nio.charset.StandardCharsets;
import org.junit.Test;

public final class QrPairingCodecTest {

    @Test
    public void testBase32DecodeRFCVector() {
        // "MZXW6YTBOJUW4ZY=" is Base32 for "foobar"
        // 26 characters of Base32 encodes 130 bits (16 bytes = 128 bits + 2 padding bits)
        // Let's test a known 26-character Base32 string
        String base32 = "MZXW6YTBOJUW4ZY3IFBEGRCFI4";
        byte[] decoded = QrPairingCodec.INSTANCE.decodeBase32(base32);
        assertNotNull(decoded);
        assertEquals(16, decoded.length);
    }

    @Test
    public void testBase32DecodeRejectsInvalid() {
        // Invalid characters (0, 1, 8, 9 are not in RFC 4648 standard base32)
        assertNull(QrPairingCodec.INSTANCE.decodeBase32("01234567890123456789012345"));
        // Invalid length (< 26)
        assertNull(QrPairingCodec.INSTANCE.decodeBase32("MZXW6YTB"));
        // Invalid length (> 26)
        assertNull(QrPairingCodec.INSTANCE.decodeBase32("MZXW6YTBOJUW4ZY3IFBEGRCFI4A"));
    }

    @Test
    public void testParseQrDataValidAccess() {
        String qr = "SH1:ACC:NODE-ACCESS-01:MZXW6YTBOJUW4ZY3IFBEGRCFI4";
        ParsedQrPayload payload = QrPairingCodec.INSTANCE.parseQrData(qr);
        assertNotNull(payload);
        assertEquals("ACC", payload.getNodeType());
        assertEquals("NODE-ACCESS-01", payload.getNodeId());
        assertEquals(16, payload.getOobSecret().length);
    }

    @Test
    public void testParseQrDataValidEnvironment() {
        String qr = "SH1:ENV:NODE-ENV-01:MZXW6YTBOJUW4ZY3IFBEGRCFI4";
        ParsedQrPayload payload = QrPairingCodec.INSTANCE.parseQrData(qr);
        assertNotNull(payload);
        assertEquals("ENV", payload.getNodeType());
        assertEquals("NODE-ENV-01", payload.getNodeId());
        assertEquals(16, payload.getOobSecret().length);
    }

    @Test
    public void testParseQrDataRejectsInvalid() {
        assertNull(QrPairingCodec.INSTANCE.parseQrData(null));
        assertNull(QrPairingCodec.INSTANCE.parseQrData(""));
        assertNull(QrPairingCodec.INSTANCE.parseQrData("INVALID_PREFIX"));
        assertNull(QrPairingCodec.INSTANCE.parseQrData("SH2:ACC:NODE-01:MZXW6YTBOJUW4ZY3IFBEGRCFI4"));
        assertNull(QrPairingCodec.INSTANCE.parseQrData("SH1:UNKNOWN:NODE-01:MZXW6YTBOJUW4ZY3IFBEGRCFI4"));
        assertNull(QrPairingCodec.INSTANCE.parseQrData("SH1:ACC:NODE-01"));
        assertNull(QrPairingCodec.INSTANCE.parseQrData("SH1:ACC::MZXW6YTBOJUW4ZY3IFBEGRCFI4"));
    }

    /**
     * The node-id length boundary, pinned on the gateway side too.
     *
     * The firmware's PROV_QR_MAX_LEN was hardcoded to 49 while PROV_QR_MAX_NODEID_LEN
     * said 16, so a 15- or 16-character id was accepted by the node's validator and then
     * refused by its length guard: the node simply never rendered a QR. The firmware
     * bound is now derived from PROV_QR_MAX_NODEID_LEN; this test keeps the parser here
     * accepting exactly the range the node can now emit, so the two halves cannot drift
     * apart again from this side either.
     */
    @Test
    public void testParseQrDataAcceptsFullLengthNodeId() {
        String oob = "MZXW6YTBOJUW4ZY3IFBEGRCFI4";
        for (int len = 1; len <= QrPairingCodec.MAX_NODE_ID_LEN; len++) {
            StringBuilder nodeId = new StringBuilder();
            for (int i = 0; i < len; i++) {
                nodeId.append('A');
            }
            String qr = "SH1:ACC:" + nodeId + ":" + oob;
            ParsedQrPayload payload = QrPairingCodec.INSTANCE.parseQrData(qr);
            assertNotNull("node id of length " + len + " must parse", payload);
            assertEquals(nodeId.toString(), payload.getNodeId());
        }

        // One past the bound is rejected.
        StringBuilder tooLong = new StringBuilder();
        for (int i = 0; i <= QrPairingCodec.MAX_NODE_ID_LEN; i++) {
            tooLong.append('A');
        }
        assertNull(QrPairingCodec.INSTANCE.parseQrData("SH1:ACC:" + tooLong + ":" + oob));
    }
}
