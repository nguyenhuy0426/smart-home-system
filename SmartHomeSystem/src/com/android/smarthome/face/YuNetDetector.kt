package com.android.smarthome.face

import android.content.Context
import com.android.smarthome.camera.YuvFrame
import java.nio.FloatBuffer
import kotlin.math.atan2
import kotlin.math.exp
import kotlin.math.max
import kotlin.math.min
import kotlin.math.sqrt

class YuNetDetector(context: Context) : AutoCloseable {
    private val outputs = listOf("cls_8","cls_16","cls_32","obj_8","obj_16","obj_32",
        "bbox_8","bbox_16","bbox_32","kps_8","kps_16","kps_32")
    private val model = OrtModelSession(
        context, "face/yunet_2026may_dynamic.onnx",
        "ebafce4e3c118d6554634be5c27ab333b4c047a9a8c3faf1d7cf93101c22f0f0",
        "input", outputs, longArrayOf(1,3,128,160)
    )

    fun detect(frame: YuvFrame, scoreThreshold: Double = .40, nmsThreshold: Double = .35): List<FaceObservation> {
        val tensors = model.run(preprocess(frame))
        val candidates = mutableListOf<FaceObservation>()
        intArrayOf(8, 16, 32).forEachIndexed { level, stride ->
            val cls = tensors.getValue("cls_$stride")
            val obj = tensors.getValue("obj_$stride")
            val boxes = tensors.getValue("bbox_$stride")
            val points = tensors.getValue("kps_$stride")
            val gridWidth = 160 / stride
            val gridHeight = 128 / stride
            val expected = gridWidth * gridHeight
            check(cls.size == expected && obj.size == expected && boxes.size == expected * 4
                    && points.size == expected * 10) { "YuNet output level $level changed" }
            for (index in 0 until expected) {
                val score = sqrt(max(0f, cls[index]) * max(0f, obj[index])).toDouble()
                if (score < scoreThreshold) continue
                val gx = index % gridWidth
                val gy = index / gridWidth
                val cx = (gx + boxes[index * 4]) * stride
                val cy = (gy + boxes[index * 4 + 1]) * stride - 4f
                val w = exp(boxes[index * 4 + 2]) * stride
                val h = exp(boxes[index * 4 + 3]) * stride

                val x1 = (cx - w / 2f).coerceIn(0f, 159f)
                val y1 = (cy - h / 2f).coerceIn(0f, 119f)
                val x2 = (cx + w / 2f).coerceIn(0f, 160f)
                val y2 = (cy + h / 2f).coerceIn(0f, 120f)
                val boxWidth = x2 - x1
                val boxHeight = y2 - y1
                if (boxWidth < 4 || boxHeight < 4) continue

                val landmarks = DoubleArray(10)
                for (point in 0 until 5) {
                    landmarks[point * 2] = ((gx + points[index * 10 + point * 2]) * stride)
                        .coerceIn(0f, 159f).toDouble()
                    landmarks[point * 2 + 1] = ((gy + points[index * 10 + point * 2 + 1]) * stride - 4f)
                        .coerceIn(0f, 119f).toDouble()
                }
                val quality = quality(frame, x1, y1, x2, y2, landmarks)
                candidates += FaceObservation(
                    frame.timestampNanos / 1_000_000L,
                    x1, y1, boxWidth, boxHeight, score, landmarks, quality.blur, quality.luma,
                    quality.yaw, 0.0, quality.roll, 0.0, 0.0
                )
            }
        }
        return nms(candidates, nmsThreshold).take(4)
    }

    private fun preprocess(frame: YuvFrame): FloatBuffer {
        val plane = 128 * 160; val output = FloatBuffer.allocate(plane * 3)
        for (y in 0 until 120) for (x in 0 until 160) {
            val yy = frame.y[y * 160 + x].toInt() and 255
            val uv = (y / 2) * 80 + x / 2
            val u = (frame.u[uv].toInt() and 255) - 128
            val v = (frame.v[uv].toInt() and 255) - 128
            val r = (yy + 1.402 * v).toInt().coerceIn(0, 255)
            val g = (yy - .344136 * u - .714136 * v).toInt().coerceIn(0, 255)
            val b = (yy + 1.772 * u).toInt().coerceIn(0, 255)
            val index = (y + 4) * 160 + x
            output.put(index, b.toFloat()); output.put(plane + index, g.toFloat())
            output.put(2 * plane + index, r.toFloat())
        }
        output.rewind(); return output
    }

    private data class Quality(val blur: Double, val luma: Double, val yaw: Double, val roll: Double)
    private fun quality(frame: YuvFrame, x1: Float, y1: Float, x2: Float, y2: Float, lm: DoubleArray): Quality {
        val left = max(1, x1.toInt()); val top = max(1, y1.toInt()); val right = min(159, x2.toInt()); val bottom = min(119, y2.toInt())
        var sum = 0.0; var count = 0; var lapSum = 0.0; var lapSq = 0.0
        for (y in top until bottom step 2) for (x in left until right step 2) {
            val value = frame.y[y * 160 + x].toInt() and 255; sum += value; count++
            val lap = 4 * value - (frame.y[(y - 1) * 160 + x].toInt() and 255) - (frame.y[(y + 1) * 160 + x].toInt() and 255) - (frame.y[y * 160 + x - 1].toInt() and 255) - (frame.y[y * 160 + x + 1].toInt() and 255)
            lapSum += lap; lapSq += lap.toDouble() * lap
        }
        val blur = if (count == 0) 0.0 else lapSq / count - (lapSum / count) * (lapSum / count)
        val eyeDistance = max(1.0, kotlin.math.abs(lm[2] - lm[0]))
        val yaw = ((lm[4] - (lm[0] + lm[2]) / 2) / eyeDistance) * 60.0
        val roll = Math.toDegrees(atan2(lm[3] - lm[1], lm[2] - lm[0]))
        return Quality(blur, if (count == 0) 0.0 else sum / count, yaw, roll)
    }

    private fun nms(values: List<FaceObservation>, threshold: Double): List<FaceObservation> {
        val sorted = values.sortedByDescending { it.detectionScore }; val kept = mutableListOf<FaceObservation>()
        for (value in sorted) if (kept.none { it.iou(value) > threshold }) kept += value
        return kept
    }

    override fun close() = model.close()
}
