package com.android.smarthome.gateway.ui

import android.graphics.Bitmap
import android.graphics.SurfaceTexture
import android.os.SystemClock
import android.view.TextureView
import androidx.compose.foundation.layout.Box
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.ui.Modifier
import androidx.compose.ui.viewinterop.AndroidView
import com.android.smarthome.camera.CameraAccessController
import com.android.smarthome.camera.ParsedQrPayload
import com.android.smarthome.camera.QrCodeScanner
import java.util.concurrent.Executors
import java.util.concurrent.RejectedExecutionException
import java.util.concurrent.atomic.AtomicBoolean

/** ~5 QR decode attempts per second; ZXing TRY_HARDER is far too slow to run per frame. */
private const val QR_SCAN_INTERVAL_MS = 200L

/** Matches the preview buffer configured in [CameraAccessController]. */
private const val QR_SCAN_WIDTH = 640
private const val QR_SCAN_HEIGHT = 480

/**
 * Live preview from the tablet's own camera, decoding SmartHome pairing QR codes.
 *
 * Bound to [CameraAccessController] on purpose. The QR is printed on the node's own
 * display and held up to the tablet, so the gateway's RTSP frame -- which shows whatever
 * the doorway IP camera sees -- can never contain it.
 *
 * Decoding runs on a dedicated worker and is throttled to [QR_SCAN_INTERVAL_MS]. Frames
 * arriving while a decode is in flight are dropped rather than queued, so a slow decode
 * cannot build a backlog. [onDecoded] fires at most once per composition.
 */
@Composable
fun QrCameraPreview(
    controller: CameraAccessController,
    onDecoded: (ParsedQrPayload) -> Unit,
    modifier: Modifier = Modifier,
) {
    val decoder = remember { Executors.newSingleThreadExecutor() }
    val decodeInFlight = remember { AtomicBoolean(false) }
    val settled = remember { AtomicBoolean(false) }
    val callback by rememberUpdatedState(onDecoded)
    val lastScanMs = remember { longArrayOf(0L) }
    val attached = remember { arrayOfNulls<SurfaceTexture>(1) }

    DisposableEffect(Unit) {
        onDispose {
            settled.set(true)
            decoder.shutdownNow()
            attached[0]?.let { controller.detachPreview(it) }
            attached[0] = null
        }
    }

    Box(modifier = modifier) {
        AndroidView(
            factory = { context ->
                TextureView(context).also { view ->
                    view.surfaceTextureListener = object : TextureView.SurfaceTextureListener {
                        override fun onSurfaceTextureAvailable(surface: SurfaceTexture, w: Int, h: Int) {
                            attached[0] = surface
                            controller.attachPreview(surface)
                        }

                        override fun onSurfaceTextureSizeChanged(surface: SurfaceTexture, w: Int, h: Int) = Unit

                        override fun onSurfaceTextureUpdated(surface: SurfaceTexture) {
                            if (settled.get()) return
                            val now = SystemClock.elapsedRealtime()
                            if (now - lastScanMs[0] < QR_SCAN_INTERVAL_MS) return
                            if (!decodeInFlight.compareAndSet(false, true)) return
                            lastScanMs[0] = now
                            val frame = view.getBitmap(QR_SCAN_WIDTH, QR_SCAN_HEIGHT)
                            if (frame == null) {
                                decodeInFlight.set(false)
                                return
                            }
                            try {
                                decoder.execute { decodeFrame(frame, view, settled, decodeInFlight) { callback(it) } }
                            } catch (_: RejectedExecutionException) {
                                frame.recycle()
                                decodeInFlight.set(false)
                            }
                        }

                        override fun onSurfaceTextureDestroyed(surface: SurfaceTexture): Boolean {
                            if (attached[0] === surface) attached[0] = null
                            controller.detachPreview(surface)
                            return true
                        }
                    }
                }
            },
            modifier = Modifier.matchParentSize()
        )
    }
}

/**
 * Decodes one preview frame off the UI thread and, on a hit, delivers the parsed payload
 * back on the UI thread. The bitmap is recycled here -- it is a per-frame copy owned by
 * this call, not the surface's buffer.
 */
private fun decodeFrame(
    frame: Bitmap,
    view: TextureView,
    settled: AtomicBoolean,
    decodeInFlight: AtomicBoolean,
    deliver: (ParsedQrPayload) -> Unit,
) {
    try {
        val payload = QrCodeScanner.parseQrData(QrCodeScanner.scanBitmap(frame)) ?: return
        if (!settled.compareAndSet(false, true)) return
        view.post { deliver(payload) }
    } finally {
        frame.recycle()
        decodeInFlight.set(false)
    }
}
