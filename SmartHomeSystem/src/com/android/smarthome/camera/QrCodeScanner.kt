package com.android.smarthome.camera

import android.graphics.Bitmap
import com.google.zxing.*
import com.google.zxing.common.HybridBinarizer
import java.util.*

/**
 * High-performance, in-process QR Code Scanner using ZXing Core.
 *
 * Designed for offline AOSP environments without Google Play Services or ML Kit.
 * Operates directly on the Y-plane (luminance) for zero RGB conversion overhead.
 */
object QrCodeScanner {

    private val reader = MultiFormatReader().apply {
        val hints = EnumMap<DecodeHintType, Any>(DecodeHintType::class.java).apply {
            put(DecodeHintType.POSSIBLE_FORMATS, listOf(BarcodeFormat.QR_CODE))
            put(DecodeHintType.TRY_HARDER, java.lang.Boolean.TRUE)
            put(DecodeHintType.CHARACTER_SET, "UTF-8")
        }
        setHints(hints)
    }

    /**
     * Scans a YUV frame Y-plane for a QR code.
     */
    @Synchronized
    fun scanYuv(yPlane: ByteArray, width: Int, height: Int): String? {
        if (yPlane.size < width * height) return null
        return try {
            val source = PlanarYUVLuminanceSource(
                yPlane, width, height, 0, 0, width, height, false
            )
            val bitmap = BinaryBitmap(HybridBinarizer(source))
            val result = reader.decodeWithState(bitmap)
            result.text
        } catch (_: NotFoundException) {
            null
        } catch (_: ChecksumException) {
            null
        } catch (_: FormatException) {
            null
        } catch (_: Exception) {
            null
        } finally {
            reader.reset()
        }
    }

    /**
     * Scans a YuvFrame object directly.
     */
    fun scanYuvFrame(frame: YuvFrame): String? {
        return scanYuv(frame.y, frame.width, frame.height)
    }

    /**
     * Scans an Android Bitmap for a QR code.
     */
    @Synchronized
    fun scanBitmap(bitmap: Bitmap): String? {
        val width = bitmap.width
        val height = bitmap.height
        val pixels = IntArray(width * height)
        bitmap.getPixels(pixels, 0, width, 0, 0, width, height)

        return try {
            val source = RGBLuminanceSource(width, height, pixels)
            val binaryBitmap = BinaryBitmap(HybridBinarizer(source))
            val result = reader.decodeWithState(binaryBitmap)
            result.text
        } catch (_: Exception) {
            null
        } finally {
            reader.reset()
        }
    }

    /**
     * Parses the `SH1:` pairing wire string. Delegates to [QrPairingCodec], which holds
     * the pure-JVM half so `SmartHomeSystemUnitTests` can compile against it without
     * android.graphics or ZXing on the classpath.
     */
    fun parseQrData(qrText: String?): ParsedQrPayload? = QrPairingCodec.parseQrData(qrText)
}
