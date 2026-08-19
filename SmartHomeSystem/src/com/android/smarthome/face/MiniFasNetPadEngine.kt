// src/com/android/smarthome/face/MiniFasNetPadEngine.kt
package com.android.smarthome.face

import android.content.Context
import android.graphics.Bitmap

class MiniFasNetPadEngine(context: Context) : AutoCloseable {
    private val v1se = OrtModelSession(
        context, "face/minifasnet_v1se.onnx",
        "ebab7f90c7833fbccd46d3a555410e78d969db5438e169b6524be444862b3676",
        "input", listOf("output"), longArrayOf(1, 3, 80, 80)
    )
    private val v2 = OrtModelSession(
        context, "face/minifasnet_v2.onnx",
        "b32929adc2d9c34b9486f8c4c7bc97c1b69bc0ea9befefc380e4faae4e463907",
        "input", listOf("output"), longArrayOf(1, 3, 80, 80)
    )

    fun liveScore(source: Bitmap, face: FaceObservation): Double {
        val scoreV1se = softmaxRealProbability(FaceImageUtils.scaledCrop(source, face, 4.0), v1se)
        val scoreV2 = softmaxRealProbability(FaceImageUtils.scaledCrop(source, face, 2.7), v2)
        return (scoreV1se + scoreV2) / 2.0
    }

    private fun softmaxRealProbability(crop: Bitmap, model: OrtModelSession): Double {
        try {
            val logits = model.run(FaceImageUtils.bgrNchw(crop) { value, _ -> value.toFloat() }).getValue("output")
            check(logits.size == 3) { "Unexpected MiniFASNet output size" }
            val exp = logits.map { kotlin.math.exp(it.toDouble()) }
            val sum = exp.sum()
            check(sum.isFinite() && sum > 0) { "Invalid MiniFASNet softmax" }
            return exp[1] / sum
        } finally {
            crop.recycle()
        }
    }

    override fun close() {
        v1se.close()
        v2.close()
    }
}
