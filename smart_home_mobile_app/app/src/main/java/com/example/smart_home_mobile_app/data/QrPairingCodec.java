package com.example.smart_home_mobile_app.data;

import java.nio.charset.StandardCharsets;
import java.util.Locale;

/**
 * Pure-JVM parser for the SmartHome node pairing QR wire format:
 * {@code SH1:<TYPE>:<NODEID>:<BASE32_OOB>}.
 *
 * <p>This is a byte-for-byte mirror of the gateway's {@code QrPairingCodec.kt} and the
 * firmware's {@code prov_qr.c} ({@code is_valid_node_id()} / PROV_QR_* limits). The
 * bounds must stay identical, otherwise the app would accept a payload the gateway or
 * node itself rejects later with no way for the user to tell why.</p>
 *
 * <p>The OOB secret is key material: never log it and drop the reference once the
 * provisioning request has been submitted.</p>
 */
public final class QrPairingCodec {

    /** Same bound as PROV_QR_MAX_NODEID_LEN in the firmware's prov_qr.h. */
    public static final int MAX_NODE_ID_LEN = 16;

    /** Byte length of the Static OOB value carried in the QR. */
    public static final int OOB_SECRET_LEN = 16;

    /** Base32 characters needed to encode {@link #OOB_SECRET_LEN} bytes (unpadded). */
    public static final int OOB_BASE32_LEN = 26;

    // Field bounds mirrored from MeshConfigSealer.kt / provisioning_parser.c. The node
    // cannot report which field was wrong, so the app fails fast with a specific message.
    public static final int MAX_SSID_BYTES = 32;
    public static final int MIN_PASSWORD_LEN = 8;
    public static final int MAX_PASSWORD_LEN = 63;
    public static final int MAX_ROOM_ID_BYTES = 63;

    private QrPairingCodec() {
    }

    /** Parsed contents of a SmartHome pairing QR code. */
    public static final class ParsedQrPayload {
        public final String nodeType; // "ACC" or "ENV"
        public final String nodeId;   // e.g. "NODE-ACCESS-01"
        public final byte[] oobSecret; // 16-byte Static OOB

        ParsedQrPayload(String nodeType, String nodeId, byte[] oobSecret) {
            this.nodeType = nodeType;
            this.nodeId = nodeId;
            this.oobSecret = oobSecret;
        }
    }

    /**
     * Parses and validates the SmartHome QR wire string.
     *
     * @return null for anything malformed. Never logs {@code qrText}: it carries the OOB secret.
     */
    public static ParsedQrPayload parseQrData(String qrText) {
        if (qrText == null || qrText.trim().isEmpty()) return null;
        String[] parts = qrText.trim().split(":");
        if (parts.length != 4) return null;
        if (!"SH1".equals(parts[0].toUpperCase(Locale.ROOT))) return null;

        String nodeType = parts[1].toUpperCase(Locale.ROOT);
        if (!"ACC".equals(nodeType) && !"ENV".equals(nodeType)) return null;

        String nodeId = parts[2];
        if (!isValidNodeId(nodeId)) return null;

        byte[] oobSecret = decodeBase32(parts[3]);
        if (oobSecret == null || oobSecret.length != OOB_SECRET_LEN) return null;

        return new ParsedQrPayload(nodeType, nodeId, oobSecret);
    }

    /**
     * Mirrors {@code is_valid_node_id()} in the firmware's prov_qr.c: 1..16 characters
     * from {@code [A-Z0-9-]}. Lowercase and underscore are rejected because the node's
     * qrcodegen falls back to byte mode and runs out of capacity for them.
     */
    public static boolean isValidNodeId(String nodeId) {
        if (nodeId == null || nodeId.isEmpty() || nodeId.length() > MAX_NODE_ID_LEN) {
            return false;
        }
        for (int i = 0; i < nodeId.length(); i++) {
            char c = nodeId.charAt(i);
            boolean ok = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
            if (!ok) return false;
        }
        return true;
    }

    /**
     * RFC 4648 Base32 decoder for the 16-byte OOB secret (26 characters, unpadded).
     *
     * <p>Rejects non-canonical encodings: the 2 leftover bits of a 26-character group
     * must be zero, so exactly one Base32 string maps to any given secret.</p>
     */
    public static byte[] decodeBase32(String encoded) {
        if (encoded == null) return null;
        String clean = encoded.trim().toUpperCase(Locale.ROOT);
        if (clean.length() != OOB_BASE32_LEN) return null;

        long buffer = 0L;
        int bitsLeft = 0;
        byte[] out = new byte[OOB_SECRET_LEN];
        int outIdx = 0;

        for (int i = 0; i < clean.length(); i++) {
            char c = clean.charAt(i);
            int value;
            if (c >= 'A' && c <= 'Z') {
                value = c - 'A';
            } else if (c >= '2' && c <= '7') {
                value = c - '2' + 26;
            } else {
                return null;
            }
            buffer = (buffer << 5) | value;
            bitsLeft += 5;
            if (bitsLeft >= 8) {
                bitsLeft -= 8;
                if (outIdx < OOB_SECRET_LEN) {
                    out[outIdx++] = (byte) ((buffer >> bitsLeft) & 0xFF);
                }
            }
        }

        if (outIdx != OOB_SECRET_LEN) return null;
        int paddingMask = (1 << bitsLeft) - 1;
        if ((buffer & paddingMask) != 0L) return null; // Non-canonical padding
        return out;
    }

    /** SSID bound in UTF-8 bytes, identical to the node's parse_field() check. */
    public static boolean isValidSsid(String ssid) {
        if (ssid == null || ssid.isEmpty()) return false;
        int bytes = ssid.getBytes(StandardCharsets.UTF_8).length;
        return bytes >= 1 && bytes <= MAX_SSID_BYTES;
    }

    /** Wi-Fi password bound in UTF-8 bytes: 8..63, matching the node firmware. */
    public static boolean isValidPassword(String password) {
        if (password == null) return false;
        int bytes = password.getBytes(StandardCharsets.UTF_8).length;
        return bytes >= MIN_PASSWORD_LEN && bytes <= MAX_PASSWORD_LEN;
    }

    /** Room id bound in UTF-8 bytes: 1..63, matching MeshConfigSealer.kt. */
    public static boolean isValidRoomId(String roomId) {
        if (roomId == null || roomId.trim().isEmpty()) return false;
        int bytes = roomId.getBytes(StandardCharsets.UTF_8).length;
        return bytes <= MAX_ROOM_ID_BYTES;
    }
}
