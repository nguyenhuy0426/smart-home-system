package com.android.smarthome.face

import android.content.Context
import android.graphics.Bitmap

class ArcFaceRecognizer(context: Context) : AutoCloseable {
    private val model = OrtModelSession(
        context, "face/arcface_mnet.onnx",
        "9cc6e4a75f0e2bf0b1aed94578f144d15175f357bdc05e815e5c4a02b319eb4f",
        "input.1", listOf("516"), longArrayOf(1, 3, 112, 112)
    )

    fun extract(source: Bitmap, landmarks: DoubleArray): FloatArray {
        val aligned = FaceImageUtils.aligned112(source, landmarks)
        try {
            val raw = model.run(FaceImageUtils.rgbNchw(aligned) { value, _ -> (value - 127.5f) / 127.5f }).getValue("516")
            check(raw.size == 512) { "Unexpected ArcFace embedding size" }
            val norm = kotlin.math.sqrt(raw.sumOf { (it * it).toDouble() }).toFloat()
            check(norm > 1e-6f && norm.isFinite()) { "Invalid ArcFace embedding" }
            for (i in raw.indices) raw[i] /= norm
            return raw
        } finally {
            aligned.recycle()
        }
    }

    override fun close() = model.close()
}
