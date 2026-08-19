package com.android.smarthome.face

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Matrix
import android.graphics.Paint
import com.android.smarthome.camera.YuvFrame
import java.nio.FloatBuffer
import kotlin.math.max
import kotlin.math.min

internal object FaceImageUtils {
    fun bitmap(frame: YuvFrame): Bitmap {
        val pixels = IntArray(frame.width * frame.height)
        for (y in 0 until frame.height) for (x in 0 until frame.width) {
            val yy = frame.y[y * frame.width + x].toInt() and 255
            val uv = (y / 2) * (frame.width / 2) + x / 2
            val u = (frame.u[uv].toInt() and 255) - 128
            val v = (frame.v[uv].toInt() and 255) - 128
            val r = (yy + 1.402 * v).toInt().coerceIn(0,255)
            val g = (yy - .344136 * u - .714136 * v).toInt().coerceIn(0,255)
            val b = (yy + 1.772 * u).toInt().coerceIn(0,255)
            pixels[y * frame.width + x] = Color.rgb(r,g,b)
        }
        return Bitmap.createBitmap(pixels, frame.width, frame.height, Bitmap.Config.ARGB_8888)
    }

    fun aligned112(source: Bitmap, landmarks: DoubleArray): Bitmap {
        val target = Bitmap.createBitmap(112,112,Bitmap.Config.ARGB_8888)
        val sourcePoints = floatArrayOf(
            landmarks[0].toFloat(), landmarks[1].toFloat(),
            landmarks[2].toFloat(), landmarks[3].toFloat(),
            landmarks[4].toFloat(), landmarks[5].toFloat()
        )
        val targetPoints = floatArrayOf(38.2946f,51.6963f,73.5318f,51.5014f,56.0252f,71.7366f)
        val transform = Matrix().apply { check(setPolyToPoly(sourcePoints,0,targetPoints,0,3)) }
        Canvas(target).drawBitmap(source, transform, Paint(Paint.FILTER_BITMAP_FLAG))
        return target
    }

    fun scaledCrop(source: Bitmap, face: FaceObservation, scale: Double): Bitmap {
        val srcW = source.width
        val srcH = source.height
        val boxW = face.width.toDouble()
        val boxH = face.height.toDouble()
        val effectiveScale = minOf((srcH - 1) / boxH, (srcW - 1) / boxW, scale)
        val newWidth = boxW * effectiveScale
        val newHeight = boxH * effectiveScale
        val centerX = face.x + boxW / 2
        val centerY = face.y + boxH / 2
        val left = max(0, (centerX - newWidth / 2).toInt())
        val top = max(0, (centerY - newHeight / 2).toInt())
        val right = min(srcW - 1, (centerX + newWidth / 2).toInt())
        val bottom = min(srcH - 1, (centerY + newHeight / 2).toInt())
        require(right > left && bottom > top)
        val crop = Bitmap.createBitmap(source, left, top, right - left + 1, bottom - top + 1)
        return Bitmap.createScaledBitmap(crop, 80, 80, true).also { if (it !== crop) crop.recycle() }
    }

    fun bgrNchw(bitmap: Bitmap, normalize: (Int, Int) -> Float): FloatBuffer {
        val pixels = IntArray(bitmap.width * bitmap.height)
        bitmap.getPixels(pixels,0,bitmap.width,0,0,bitmap.width,bitmap.height)
        val plane = pixels.size; val output = FloatBuffer.allocate(plane * 3)
        for (i in pixels.indices) {
            output.put(i, normalize(Color.blue(pixels[i]), 0))
            output.put(plane+i, normalize(Color.green(pixels[i]), 1))
            output.put(2*plane+i, normalize(Color.red(pixels[i]), 2))
        }
        output.rewind(); return output
    }

    fun rgbNchw(bitmap: Bitmap, normalize: (Int, Int) -> Float): FloatBuffer {
        val pixels = IntArray(bitmap.width * bitmap.height)
        bitmap.getPixels(pixels, 0, bitmap.width, 0, 0, bitmap.width, bitmap.height)
        val plane = pixels.size
        val output = FloatBuffer.allocate(plane * 3)
        for (i in pixels.indices) {
            output.put(i, normalize(Color.red(pixels[i]), 0))
            output.put(plane + i, normalize(Color.green(pixels[i]), 1))
            output.put(2 * plane + i, normalize(Color.blue(pixels[i]), 2))
        }
        output.rewind()
        return output
    }
}
