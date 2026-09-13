package com.android.smarthome.mesh

import java.nio.ByteBuffer
import java.nio.charset.StandardCharsets
import java.security.SecureRandom
import java.util.Arrays
import javax.crypto.Cipher
import javax.crypto.Mac
import javax.crypto.spec.GCMParameterSpec
import javax.crypto.spec.SecretKeySpec

/**
 * Cryptographic sealer for SmartHome BLE Mesh Wi-Fi provisioning configuration.
 *
 * Implements HKDF-SHA256 key derivation and AES-256-GCM authenticated encryption:
 * - K_seal = HKDF-SHA256(IKM = oob [16B], salt = node_uuid [16B], info = "smarthome-wifi-seal-v1", L = 32)
 * - Payload wire format: [0x02 (1B)][nonce (12B)][ciphertext (NB)][tag (16B)]
 * - AAD: node_uuid (16B) -- must byte-for-byte match `dev_uuid` on the ESP32 node,
 *   otherwise GCM tag verification fails and the node rejects the configuration.
 *
 * All plaintext credential buffers are explicitly zeroized immediately after encryption.
 */
object MeshConfigSealer {

    const val VERSION: Byte = 0x02
    const val NONCE_LEN: Int = 12
    const val TAG_LEN: Int = 16
    const val OVERHEAD: Int = 1 + NONCE_LEN + TAG_LEN // 29 bytes
    const val OOB_LEN: Int = 16
    const val UUID_LEN: Int = 16
    const val KEY_LEN: Int = 32
    private const val HKDF_INFO = "smarthome-wifi-seal-v1"

    /*
     * The field bounds the node will actually accept, mirrored from
     * provisioning_parser.c's parse_field() calls and the app_config_t struct
     * in nvs_config.h. parse_field() takes a minimum length and a destination
     * size, and refuses anything whose length is < the minimum or >= the size
     * (it must also store the NUL), so the maxima below are size - 1.
     *
     * These are checked here, at the point the plaintext is assembled, because
     * the node cannot report which field was wrong: provisioning_parse_config()
     * returns a single bool and the handler logs one undifferentiated
     * "config parse failed". Without these requires, an over-long room id or
     * auth key produced a pairing attempt that simply timed out on the tablet
     * with no way to tell it apart from a node that was out of range.
     */
    const val MAX_SSID_LEN: Int = 32
    const val MIN_PASSWORD_LEN: Int = 8
    const val MAX_PASSWORD_LEN: Int = 63
    const val MIN_GATEWAY_IP_LEN: Int = 7
    const val MAX_GATEWAY_IP_LEN: Int = 15
    const val MAX_NODE_ID_LEN: Int = 63
    const val MAX_ROOM_ID_LEN: Int = 63
    const val MIN_AUTH_KEY_LEN: Int = 32
    const val MAX_AUTH_KEY_LEN: Int = 64

    /** provisioning_parse_config() rejects a plaintext longer than this outright. */
    const val MAX_PLAINTEXT_LEN: Int = 255

    private val secureRandom = SecureRandom()

    /**
     * Derives a 32-byte AES key using HKDF-SHA256 (RFC 5869).
     *
     * @param oobSecret 16-byte Static OOB authentication secret
     * @param nodeUuid 16-byte Mesh device UUID
     * @return 32-byte derived key
     */
    fun deriveKey(oobSecret: ByteArray, nodeUuid: ByteArray): ByteArray {
        require(oobSecret.size == OOB_LEN) { "OOB secret must be exactly $OOB_LEN bytes" }
        require(nodeUuid.size == UUID_LEN) { "Node UUID must be exactly $UUID_LEN bytes" }

        // HKDF-Extract: PRK = HMAC-SHA256(Key = salt (nodeUuid), Data = IKM (oobSecret))
        val hmacExtract = Mac.getInstance("HmacSHA256")
        hmacExtract.init(SecretKeySpec(nodeUuid, "HmacSHA256"))
        val prk = hmacExtract.doFinal(oobSecret)

        try {
            // HKDF-Expand (L=32): T(1) = HMAC-SHA256(Key = PRK, Data = info || 0x01)
            val hmacExpand = Mac.getInstance("HmacSHA256")
            hmacExpand.init(SecretKeySpec(prk, "HmacSHA256"))
            val infoBytes = HKDF_INFO.toByteArray(StandardCharsets.UTF_8)
            val expandInput = ByteArray(infoBytes.size + 1)
            System.arraycopy(infoBytes, 0, expandInput, 0, infoBytes.size)
            expandInput[infoBytes.size] = 0x01

            val t1 = hmacExpand.doFinal(expandInput)
            Arrays.fill(expandInput, 0.toByte())
            return t1.copyOf(KEY_LEN)
        } finally {
            Arrays.fill(prk, 0.toByte())
        }
    }

    /**
     * Encrypts and authenticates Wi-Fi provisioning configuration using AES-256-GCM.
     */
    fun sealConfig(
        key: ByteArray,
        nodeUuid: ByteArray,
        ssid: CharArray,
        password: CharArray,
        gatewayIp: String,
        nodeId: String,
        roomId: String,
        authKey: String
    ): ByteArray {
        require(key.size == KEY_LEN) { "Key must be $KEY_LEN bytes" }
        require(nodeUuid.size == UUID_LEN) { "Node UUID must be exactly $UUID_LEN bytes" }

        // Format plaintext: ssid\0password\0gatewayIp\0nodeId\0roomId\0authKey\0
        val ssidBytes = charsToUtf8(ssid)
        val passBytes = charsToUtf8(password)
        val gwBytes = gatewayIp.toByteArray(StandardCharsets.UTF_8)
        val nodeBytes = nodeId.toByteArray(StandardCharsets.UTF_8)
        val roomBytes = roomId.toByteArray(StandardCharsets.UTF_8)
        val authBytes = authKey.toByteArray(StandardCharsets.UTF_8)

        val ptLen = ssidBytes.size + 1 + passBytes.size + 1 + gwBytes.size + 1 +
                nodeBytes.size + 1 + roomBytes.size + 1 + authBytes.size + 1

        // Fail here, where the offending field can still be named, rather than
        // letting the node answer with an undifferentiated parse failure.
        try {
            require(ssidBytes.size in 1..MAX_SSID_LEN) {
                "ssid must be 1..$MAX_SSID_LEN bytes, was ${ssidBytes.size}"
            }
            require(passBytes.size in MIN_PASSWORD_LEN..MAX_PASSWORD_LEN) {
                "password must be $MIN_PASSWORD_LEN..$MAX_PASSWORD_LEN bytes, was ${passBytes.size}"
            }
            require(gwBytes.size in MIN_GATEWAY_IP_LEN..MAX_GATEWAY_IP_LEN) {
                "gatewayIp must be $MIN_GATEWAY_IP_LEN..$MAX_GATEWAY_IP_LEN bytes, was ${gwBytes.size}"
            }
            require(nodeBytes.size in 1..MAX_NODE_ID_LEN) {
                "nodeId must be 1..$MAX_NODE_ID_LEN bytes, was ${nodeBytes.size}"
            }
            require(roomBytes.size in 1..MAX_ROOM_ID_LEN) {
                "roomId must be 1..$MAX_ROOM_ID_LEN bytes, was ${roomBytes.size}"
            }
            require(authBytes.size in MIN_AUTH_KEY_LEN..MAX_AUTH_KEY_LEN) {
                "authKey must be $MIN_AUTH_KEY_LEN..$MAX_AUTH_KEY_LEN bytes, was ${authBytes.size}"
            }
            require(ptLen <= MAX_PLAINTEXT_LEN) {
                "sealed config plaintext is $ptLen bytes, node accepts at most $MAX_PLAINTEXT_LEN"
            }
        } catch (e: IllegalArgumentException) {
            // The credentials are already materialised; do not let them outlive the throw.
            Arrays.fill(ssidBytes, 0.toByte())
            Arrays.fill(passBytes, 0.toByte())
            throw e
        }
        val ptBuffer = ByteBuffer.allocate(ptLen)
        ptBuffer.put(ssidBytes).put(0.toByte())
        ptBuffer.put(passBytes).put(0.toByte())
        ptBuffer.put(gwBytes).put(0.toByte())
        ptBuffer.put(nodeBytes).put(0.toByte())
        ptBuffer.put(roomBytes).put(0.toByte())
        ptBuffer.put(authBytes).put(0.toByte())

        // Zeroize intermediate character conversions
        Arrays.fill(ssidBytes, 0.toByte())
        Arrays.fill(passBytes, 0.toByte())

        val plaintext = ptBuffer.array()

        try {
            val nonce = ByteArray(NONCE_LEN)
            secureRandom.nextBytes(nonce)

            // AAD = node_uuid (16B) -- binds the ciphertext to one specific node.
            val aad = nodeUuid.copyOf()

            val cipher = Cipher.getInstance("AES/GCM/NoPadding")
            val keySpec = SecretKeySpec(key, "AES")
            val gcmSpec = GCMParameterSpec(TAG_LEN * 8, nonce)
            cipher.init(Cipher.ENCRYPT_MODE, keySpec, gcmSpec)
            cipher.updateAAD(aad)

            val cipherWithTag = cipher.doFinal(plaintext)

            // Wire format: [0x02 (1B)][nonce (12B)][cipherWithTag (plaintext_len + 16B)]
            val output = ByteArray(1 + NONCE_LEN + cipherWithTag.size)
            output[0] = VERSION
            System.arraycopy(nonce, 0, output, 1, NONCE_LEN)
            System.arraycopy(cipherWithTag, 0, output, 1 + NONCE_LEN, cipherWithTag.size)

            return output
        } finally {
            Arrays.fill(plaintext, 0.toByte())
        }
    }

    /**
     * Decrypts and authenticates a sealed payload. Returns null if tampering / tag mismatch occurs.
     */
    fun unseal(key: ByteArray, nodeUuid: ByteArray, sealed: ByteArray): ByteArray? {
        if (key.size != KEY_LEN || nodeUuid.size != UUID_LEN ||
            sealed.size < OVERHEAD || sealed[0] != VERSION
        ) {
            return null
        }

        val nonce = ByteArray(NONCE_LEN)
        System.arraycopy(sealed, 1, nonce, 0, NONCE_LEN)

        val aad = nodeUuid.copyOf()

        val cipherWithTagLen = sealed.size - 1 - NONCE_LEN
        val cipherWithTag = ByteArray(cipherWithTagLen)
        System.arraycopy(sealed, 1 + NONCE_LEN, cipherWithTag, 0, cipherWithTagLen)

        return try {
            val cipher = Cipher.getInstance("AES/GCM/NoPadding")
            val keySpec = SecretKeySpec(key, "AES")
            val gcmSpec = GCMParameterSpec(TAG_LEN * 8, nonce)
            cipher.init(Cipher.DECRYPT_MODE, keySpec, gcmSpec)
            cipher.updateAAD(aad)
            cipher.doFinal(cipherWithTag)
        } catch (_: Exception) {
            null
        }
    }

    /**
     * UTF-8 encodes without letting the plaintext survive in an unreachable buffer:
     * `CharsetEncoder` is driven over a caller-owned array so every intermediate byte
     * can be wiped once it has been copied out.
     */
    private fun charsToUtf8(chars: CharArray): ByteArray {
        val encoder = StandardCharsets.UTF_8.newEncoder()
        val charBuffer = java.nio.CharBuffer.wrap(chars)
        val scratch = ByteArray((chars.size * encoder.maxBytesPerChar()).toInt().coerceAtLeast(1))
        val byteBuffer = java.nio.ByteBuffer.wrap(scratch)
        try {
            encoder.encode(charBuffer, byteBuffer, true).let { result ->
                if (result.isError) result.throwException()
            }
            encoder.flush(byteBuffer)
            return scratch.copyOf(byteBuffer.position())
        } finally {
            Arrays.fill(scratch, 0.toByte())
        }
    }
}
