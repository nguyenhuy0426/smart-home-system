package com.android.smarthome.face

import android.content.Context
import ai.onnxruntime.OnnxTensor
import ai.onnxruntime.OrtEnvironment
import ai.onnxruntime.OrtSession
import java.nio.FloatBuffer
import java.security.MessageDigest

/** Close-safe single-input ORT session with mandatory asset integrity and contracts. */
internal class OrtModelSession(
    context: Context,
    asset: String,
    expectedSha256: String,
    private val inputName: String,
    private val outputNames: List<String>,
    private val inputShape: LongArray
) : AutoCloseable {
    private val environment = OrtEnvironment.getEnvironment()
    private val session: OrtSession

    init {
        val bytes = context.assets.open(asset).use { it.readBytes() }
        val actual = MessageDigest.getInstance("SHA-256").digest(bytes)
            .joinToString("") { "%02x".format(it) }
        check(actual == expectedSha256) { "Model integrity failure: $asset" }
        OrtSession.SessionOptions().use { options ->
            options.setIntraOpNumThreads(2)
            options.setInterOpNumThreads(1)
            session = environment.createSession(bytes, options)
        }
        try {
            check(session.inputNames == setOf(inputName)) { "$asset input names changed" }
            check(session.outputNames == outputNames.toSet()) { "$asset output names changed" }
        } catch (error: Throwable) {
            session.close()
            throw error
        }
    }

    @Synchronized
    fun run(buffer: FloatBuffer): Map<String, FloatArray> {
        buffer.rewind()
        OnnxTensor.createTensor(environment, buffer, inputShape).use { tensor ->
            session.run(mapOf(inputName to tensor)).use { results ->
                return outputNames.associateWith { name ->
                    val output = results.get(name).orElseThrow {
                        IllegalStateException("Missing model output $name")
                    } as? OnnxTensor ?: error("Output $name is not a tensor")
                    val values = FloatArray(output.floatBuffer.remaining())
                    output.floatBuffer.get(values)
                    values
                }
            }
        }
    }

    override fun close() = session.close()
}
