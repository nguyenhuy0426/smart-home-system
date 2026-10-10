package com.android.smarthome.security

import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import java.nio.charset.StandardCharsets
import java.security.KeyStore
import java.security.MessageDigest
import java.security.spec.MGF1ParameterSpec
import java.util.Arrays
import javax.crypto.Cipher
import javax.crypto.spec.OAEPParameterSpec
import javax.crypto.spec.PSource

/**
 * Owns the gateway-only private key used for phone-to-gateway Wi-Fi provisioning.
 *
 * The public key may be placed in RTDB; the private key is non-exportable and stays in
 * Android Keystore. Ciphertexts are bound to a single home and request id by OAEP label.
 */
class ProvisioningKeyManager {
    data class PublicInfo(val version: Int, val keyId: String, val publicKeyBase64: String)

    fun publicInfo(): PublicInfo {
        val entry = keyStore().getEntry(KEY_ALIAS, null) as? KeyStore.PrivateKeyEntry
            ?: generate().let { keyStore().getEntry(KEY_ALIAS, null) as KeyStore.PrivateKeyEntry }
        val encoded = entry.certificate.publicKey.encoded
        val digest = MessageDigest.getInstance("SHA-256").digest(encoded)
        try {
            return PublicInfo(
                version = 1,
                keyId = Base64.encodeToString(digest, Base64.URL_SAFE or Base64.NO_PADDING or Base64.NO_WRAP),
                publicKeyBase64 = Base64.encodeToString(encoded, Base64.NO_WRAP)
            )
        } finally {
            Arrays.fill(digest, 0)
        }
    }

    fun decryptPassword(homeId: String, requestId: String, expectedKeyId: String,
                        ciphertextBase64: String): CharArray {
        require(ciphertextBase64.length in 1..2048) { "Invalid provisioning ciphertext" }
        val info = publicInfo()
        require(expectedKeyId == info.keyId) { "Provisioning key has rotated; submit again" }
        val encrypted = Base64.decode(ciphertextBase64, Base64.NO_WRAP)
        try {
            require(encrypted.size in 1..1024) { "Invalid provisioning ciphertext size" }
            val privateKey = (keyStore().getEntry(KEY_ALIAS, null) as KeyStore.PrivateKeyEntry).privateKey
            val cipher = Cipher.getInstance("RSA/ECB/OAEPWithSHA-256AndMGF1Padding")
            cipher.init(Cipher.DECRYPT_MODE, privateKey, oaepSpec(homeId, requestId))
            val plain = cipher.doFinal(encrypted)
            try {
                return String(plain, StandardCharsets.UTF_8).toCharArray()
            } finally {
                Arrays.fill(plain, 0)
            }
        } finally {
            Arrays.fill(encrypted, 0)
        }
    }

    private fun generate() {
        val generator = java.security.KeyPairGenerator.getInstance(
            KeyProperties.KEY_ALGORITHM_RSA, "AndroidKeyStore"
        )
        generator.initialize(
            KeyGenParameterSpec.Builder(
                KEY_ALIAS,
                KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT
            )
                .setKeySize(3072)
                .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_RSA_OAEP)
                .setDigests(KeyProperties.DIGEST_SHA256)
                .build()
        )
        generator.generateKeyPair()
    }

    private fun keyStore(): KeyStore = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }

    private fun oaepSpec(homeId: String, requestId: String): OAEPParameterSpec {
        val label = "sh-provision-v1|$homeId|$requestId".toByteArray(StandardCharsets.UTF_8)
        return OAEPParameterSpec("SHA-256", "MGF1", MGF1ParameterSpec.SHA256,
            PSource.PSpecified(label))
    }

    private companion object {
        const val KEY_ALIAS = "smarthome.provisioning.rsa.v1"
    }
}
