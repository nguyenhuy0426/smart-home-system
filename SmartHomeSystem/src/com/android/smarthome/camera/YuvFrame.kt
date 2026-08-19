package com.android.smarthome.camera

import android.graphics.Bitmap
import android.media.Image
import android.os.SystemClock

/** Fixed 160x120 YUV420 analysis copy; no camera Image escapes the callback. */
data class YuvFrame(
    val width: Int,
    val height: Int,
    val timestampNanos: Long,
    val y: ByteArray,
    val u: ByteArray,
    val v: ByteArray
) {
    companion object {
        const val WIDTH = 160
        const val HEIGHT = 120

        fun fromBitmap(bitmap: Bitmap): YuvFrame {
            val scaled = if (bitmap.width == WIDTH && bitmap.height == HEIGHT) bitmap
                else Bitmap.createScaledBitmap(bitmap, WIDTH, HEIGHT, false)
            val width = WIDTH
            val height = HEIGHT
            val pixels = IntArray(width * height)
            scaled.getPixels(pixels, 0, width, 0, 0, width, height)
            val y = ByteArray(width * height)
            val u = ByteArray((width / 2) * (height / 2))
            val v = ByteArray((width / 2) * (height / 2))

            for (j in 0 until height) {
                for (i in 0 until width) {
                    val p = pixels[j * width + i]
                    val r = (p shr 16) and 0xFF
                    val g = (p shr 8) and 0xFF
                    val b = p and 0xFF
                    val yVal = (66 * r + 129 * g + 25 * b + 128 shr 8) + 16
                    y[j * width + i] = yVal.coerceIn(0, 255).toByte()

                    if (j % 2 == 0 && i % 2 == 0) {
                        val uVal = (-38 * r - 74 * g + 112 * b + 128 shr 8) + 128
                        val vVal = (112 * r - 94 * g - 18 * b + 128 shr 8) + 128
                        val uvIndex = (j / 2) * (width / 2) + (i / 2)
                        u[uvIndex] = uVal.coerceIn(0, 255).toByte()
                        v[uvIndex] = vVal.coerceIn(0, 255).toByte()
                    }
                }
            }
            return YuvFrame(width, height, SystemClock.elapsedRealtimeNanos(), y, u, v)
        }

        fun fromImage(image: Image): YuvFrame {
            require(image.format == android.graphics.ImageFormat.YUV_420_888)
            val y = samplePlane(image.planes[0], image.width, image.height, WIDTH, HEIGHT)
            val u = samplePlane(image.planes[1], image.width / 2, image.height / 2, WIDTH / 2, HEIGHT / 2)
            val v = samplePlane(image.planes[2], image.width / 2, image.height / 2, WIDTH / 2, HEIGHT / 2)
            return YuvFrame(WIDTH, HEIGHT, image.timestamp, y, u, v)
        }

        private fun samplePlane(
            plane: Image.Plane,
            sourceWidth: Int,
            sourceHeight: Int,
            targetWidth: Int,
            targetHeight: Int
        ): ByteArray {
            val source = plane.buffer.duplicate()
            val output = ByteArray(targetWidth * targetHeight)
            for (targetY in 0 until targetHeight) {
                val sourceY = targetY * sourceHeight / targetHeight
                for (targetX in 0 until targetWidth) {
                    val sourceX = targetX * sourceWidth / targetWidth
                    val index = sourceY * plane.rowStride + sourceX * plane.pixelStride
                    output[targetY * targetWidth + targetX] = source.get(index)
                }
            }
            return output
        }
    }
}
