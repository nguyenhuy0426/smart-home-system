package com.android.smarthome.camera

/**
 * Parsed contents of a SmartHome pairing QR code.
 *
 * [oobSecret] is the node's 16-byte Static OOB value. Treat it as key material: never log
 * it, and zeroize the array once provisioning has consumed it.
 */
data class ParsedQrPayload(
    val nodeType: String, // "ACC" or "ENV"
    val nodeId: String,   // e.g. "NODE-ACCESS-01"
    val oobSecret: ByteArray // 16 bytes Static OOB
) {
    override fun equals(other: Any?): Boolean {
        if (this === other) return true
        if (javaClass != other?.javaClass) return false
        other as ParsedQrPayload
        return nodeType == other.nodeType &&
                nodeId == other.nodeId &&
                oobSecret.contentEquals(other.oobSecret)
    }

    override fun hashCode(): Int {
        var result = nodeType.hashCode()
        result = 31 * result + nodeId.hashCode()
        result = 31 * result + oobSecret.contentHashCode()
        return result
    }
}

/**
 * The `SH1:<TYPE>:<NODEID>:<BASE32_OOB>` pairing wire format, split out from
 * [QrCodeScanner] deliberately.
 *
 * [QrCodeScanner] needs `android.graphics.Bitmap` and ZXing to turn a camera frame into a
 * string, and neither exists inside the `java_test_host` JVM that runs
 * `SmartHomeSystemUnitTests`. Turning that string into a payload is pure logic, and it is
 * the half that must stay byte-compatible with the firmware's `prov_qr.c` -- so it lives
 * here, where the unit tests can actually compile against it. Folding it back into
 * [QrCodeScanner] would silently drop this parser out of the test build again.
 */
object QrPairingCodec {

    /** Same bound as PROV_QR_MAX_NODEID_LEN in the firmware's prov_qr.h. */
    const val MAX_NODE_ID_LEN = 16

    /** Byte length of the Static OOB value carried in the QR. */
    const val OOB_SECRET_LEN = 16

    /** Base32 characters needed to encode [OOB_SECRET_LEN] bytes. */
    const val OOB_BASE32_LEN = 26

    /**
     * Parses and validates the SmartHome QR wire string:
     * `SH1:<TYPE>:<NODEID>:<BASE32_OOB>`
     *
     * Example: `SH1:ACC:NODE-ACCESS-01:MZXW6YTBOJUW4ZY3IFBEGRCFI4`
     *
     * @return null for anything malformed. Never logs [qrText]: it carries the OOB secret.
     */
    fun parseQrData(qrText: String?): ParsedQrPayload? {
        if (qrText.isNullOrBlank()) return null
        val parts = qrText.trim().split(":")
        if (parts.size != 4) return null
        if (parts[0] != "SH1") return null

        val nodeType = parts[1].uppercase()
        if (nodeType != "ACC" && nodeType != "ENV") return null

        val nodeId = parts[2]
        if (!isValidNodeId(nodeId)) return null

        val oobSecret = decodeBase32(parts[3]) ?: return null
        if (oobSecret.size != OOB_SECRET_LEN) return null

        return ParsedQrPayload(nodeType, nodeId, oobSecret)
    }

    /**
     * Mirrors `is_valid_node_id()` in the firmware's prov_qr.c: 1..16 characters from
     * `[A-Z0-9-]`. The limits must match, otherwise the app would accept a NODEID the
     * node itself can never print, and the accept-anything check would let a malformed
     * or over-long identifier through to the BLE name comparison.
     */
    fun isValidNodeId(nodeId: String): Boolean {
        if (nodeId.isEmpty() || nodeId.length > MAX_NODE_ID_LEN) return false
        return nodeId.all { it in 'A'..'Z' || it in '0'..'9' || it == '-' }
    }

    /**
     * RFC 4648 Base32 decoder for the 16-byte OOB secret (26 characters, unpadded).
     *
     * Rejects non-canonical encodings: the 2 leftover bits of a 26-character group must
     * be zero, so exactly one Base32 string maps to any given secret.
     */
    fun decodeBase32(encoded: String): ByteArray? {
        val clean = encoded.trim().uppercase()
        if (clean.length != OOB_BASE32_LEN) return null

        var buffer = 0L
        var bitsLeft = 0
        val out = ByteArray(OOB_SECRET_LEN)
        var outIdx = 0

        for (c in clean) {
            val v = when (c) {
                in 'A'..'Z' -> c - 'A'
                in '2'..'7' -> c - '2' + 26
                else -> return null
            }
            buffer = (buffer shl 5) or v.toLong()
            bitsLeft += 5
            if (bitsLeft >= 8) {
                bitsLeft -= 8
                if (outIdx < OOB_SECRET_LEN) {
                    out[outIdx++] = ((buffer shr bitsLeft) and 0xFF).toByte()
                }
            }
        }

        if (outIdx != OOB_SECRET_LEN) return null
        val paddingMask = (1 shl bitsLeft) - 1
        if ((buffer and paddingMask.toLong()) != 0L) return null // Non-canonical padding

        return out
    }
}
