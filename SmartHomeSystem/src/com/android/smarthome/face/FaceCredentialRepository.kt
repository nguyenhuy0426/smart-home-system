// src/com/android/smarthome/face/FaceCredentialRepository.kt
package com.android.smarthome.face

import android.content.Context
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.DataInputStream
import java.io.DataOutputStream
import java.security.KeyStore
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

class FaceCredentialRepository(
    context: Context,
    private val policy: FaceMatchPolicy,
    private val modelHash: ByteArray
) {
    data class Match(val identityId: Long, val score: Double)

    private val file = context.filesDir.resolve("face_credentials_v2.bin")
    private val keyAlias = "smarthome_face_credentials_aes_v2"
    @Volatile private var entries: Map<Long, FloatArray> = load()

    init {
        require(modelHash.size == 32)
    }

    fun identities(): Set<Long> = entries.keys.toSet()

    fun match(candidate: FloatArray): Match? {
        if (candidate.size != 512) return null
        val candidates = entries.map { (id, stored) -> FaceMatchPolicy.Candidate(id, cosine(candidate, stored)) }
        val best = policy.evaluate(candidates) ?: return null
        return Match(best.identityId, best.score)
    }

    @Synchronized
    fun replace(identityId: Long, samples: List<FloatArray>) {
        require(identityId > 0 && samples.size in 3..8 && samples.all { it.size == 512 })
        val mean = FloatArray(512)
        samples.forEach { sample -> for (i in mean.indices) mean[i] += sample[i] / samples.size }
        normalize(mean)
        val updated = entries.toMutableMap().apply { put(identityId, mean) }
        require(updated.size <= 32)
        persist(updated)
        entries = updated.mapValues { it.value.clone() }
    }

    private fun persist(values: Map<Long, FloatArray>) {
        val plain = ByteArrayOutputStream().use { bytes ->
            DataOutputStream(bytes).use { output ->
                output.writeInt(2)
                output.write(modelHash)
                output.writeInt(values.size)
                values.toSortedMap().forEach { (id, embedding) ->
                    output.writeLong(id)
                    embedding.forEach(output::writeFloat)
                }
            }
            bytes.toByteArray()
        }
        val cipher = Cipher.getInstance("AES/GCM/NoPadding")
        cipher.init(Cipher.ENCRYPT_MODE, key())
        val nonce = cipher.iv
        cipher.updateAAD(modelHash)
        val encrypted = cipher.doFinal(plain)
        plain.fill(0)
        val temp = file.resolveSibling(file.name + ".tmp")
        temp.outputStream().use { it.write(byteArrayOf(1)); it.write(nonce); it.write(encrypted); it.fdSync() }
        check(temp.renameTo(file)) { "Atomic face credential replace failed" }
    }

    private fun load(): Map<Long, FloatArray> {
        if (!file.isFile) return emptyMap()
        return try {
            val encoded = file.readBytes()
            require(encoded.size > 29 && encoded[0].toInt() == 1)
            val nonce = encoded.copyOfRange(1, 13)
            val cipher = Cipher.getInstance("AES/GCM/NoPadding")
            cipher.init(Cipher.DECRYPT_MODE, key(), GCMParameterSpec(128, nonce))
            cipher.updateAAD(modelHash)
            val plain = cipher.doFinal(encoded, 13, encoded.size - 13)
            DataInputStream(ByteArrayInputStream(plain)).use { input ->
                require(input.readInt() == 2)
                val hash = ByteArray(32)
                input.readFully(hash)
                require(hash.contentEquals(modelHash))
                val count = input.readInt()
                require(count in 0..32)
                buildMap {
                    repeat(count) {
                        val id = input.readLong()
                        require(id > 0 && !containsKey(id))
                        val embedding = FloatArray(512) { input.readFloat() }
                        normalize(embedding)
                        put(id, embedding)
                    }
                    require(input.available() == 0)
                }
            }.also { plain.fill(0) }
        } catch (_: Exception) {
            emptyMap()
        }
    }

    private fun key(): SecretKey {
        val store = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }
        (store.getKey(keyAlias, null) as? SecretKey)?.let { return it }
        return KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore").run {
            init(
                KeyGenParameterSpec.Builder(keyAlias, KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
                    .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                    .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                    .setKeySize(256)
                    .build()
            )
            generateKey()
        }
    }

    private fun cosine(a: FloatArray, b: FloatArray): Double {
        val dot = a.indices.sumOf { (a[it] * b[it]).toDouble() }
        val normA = kotlin.math.sqrt(a.sumOf { (it * it).toDouble() })
        return if (normA > 1e-8) dot / normA else 0.0
    }

    private fun normalize(value: FloatArray) {
        val norm = kotlin.math.sqrt(value.sumOf { (it * it).toDouble() })
        require(norm > 1e-8 && norm.isFinite())
        for (i in value.indices) value[i] = (value[i] / norm).toFloat()
    }

    private fun java.io.FileOutputStream.fdSync() = fd.sync()
}
