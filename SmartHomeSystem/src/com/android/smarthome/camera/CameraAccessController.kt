package com.android.smarthome.camera

import android.Manifest
import android.annotation.SuppressLint
import android.content.Context
import android.content.pm.PackageManager
import android.graphics.Bitmap
import android.graphics.SurfaceTexture
import android.hardware.camera2.*
import android.os.Handler
import android.os.HandlerThread
import android.os.SystemClock
import android.util.Log
import android.view.Surface
import java.util.concurrent.Executors
import java.util.concurrent.RejectedExecutionException
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean

class CameraAccessController(
    context: Context,
    private val frameListener: (YuvFrame) -> Unit = {},
    private val statusListener: (String) -> Unit = {}
) : AutoCloseable {

    companion object {
        private const val TAG = "CameraAccessController"
        private const val RECONNECT_DELAY_MS = 1500L
    }

    private val appContext = context.applicationContext
    private val manager = appContext.getSystemService(Context.CAMERA_SERVICE) as CameraManager
    private val policy = CameraLifecyclePolicy()
    private val cameraThread = HandlerThread("Camera2Pipeline").apply { start() }
    private val cameraHandler = Handler(cameraThread.looper)
    private val analysisExecutor = Executors.newSingleThreadExecutor { r ->
        Thread(r, "CameraAnalysisThread").apply { priority = Thread.NORM_PRIORITY + 1 }
    }

    private val frameInFlight = AtomicBoolean(false)
    private var homeVisible = false
    private var displayInteractive = true
    private var meshWake = false
    private var meshWakeDeadline = 0L

    @Volatile
    var userCameraEnabled: Boolean = true
        private set

    private var texture: SurfaceTexture? = null
    private var previewSurface: Surface? = null
    private var device: CameraDevice? = null
    private var session: CameraCaptureSession? = null

    fun attachPreview(surfaceTexture: SurfaceTexture) {
        cameraHandler.post {
            texture = surfaceTexture
            reconcile()
        }
    }

    fun detachPreview(surfaceTexture: SurfaceTexture) {
        cameraHandler.post {
            if (texture === surfaceTexture) {
                texture = null
                closeResources()
            }
            reconcile()
        }
    }

    fun onFrameBitmap(bitmap: Bitmap) {
        if (!homeVisible || !displayInteractive || !userCameraEnabled) return
        if (!frameInFlight.compareAndSet(false, true)) return
        try {
            val yuv = YuvFrame.fromBitmap(bitmap)
            analysisExecutor.execute {
                try {
                    frameListener(yuv)
                } catch (e: Exception) {
                    Log.w(TAG, "Error in frame analysis listener", e)
                } finally {
                    frameInFlight.set(false)
                }
            }
        } catch (_: RejectedExecutionException) {
            frameInFlight.set(false)
        } catch (e: Exception) {
            frameInFlight.set(false)
            Log.w(TAG, "Error creating YuvFrame from bitmap", e)
        }
    }

    fun setHomeVisible(visible: Boolean) {
        homeVisible = visible
        if (!visible) meshWake = false
        cameraHandler.post(::reconcile)
    }

    fun setDisplayInteractive(interactive: Boolean) {
        displayInteractive = interactive
        cameraHandler.post(::reconcile)
    }

    fun setUserCameraEnabled(enabled: Boolean) {
        userCameraEnabled = enabled
        cameraHandler.post(::reconcile)
    }

    fun toggleCamera() {
        setUserCameraEnabled(!userCameraEnabled)
    }

    fun wakeFromMesh(durationMillis: Long = 15_000L) {
        require(durationMillis in 1_000L..30_000L)
        meshWake = true
        meshWakeDeadline = SystemClock.elapsedRealtime() + durationMillis
        cameraHandler.post(::reconcile)
        cameraHandler.postDelayed(::reconcile, durationMillis + 1L)
    }

    private fun reconcile() {
        val surfaceReady = texture != null
        val permission = appContext.checkSelfPermission(Manifest.permission.CAMERA) ==
            PackageManager.PERMISSION_GRANTED
        val reason = if (meshWake) CameraLifecyclePolicy.OpenReason.MESH_WAKE
            else CameraLifecyclePolicy.OpenReason.HOME
        val isDesired = homeVisible && userCameraEnabled
        val action = policy.evaluate(CameraLifecyclePolicy.Inputs(
            isDesired, displayInteractive, surfaceReady, permission,
            SystemClock.elapsedRealtime(), meshWakeDeadline, reason
        ))
        when (action) {
            CameraLifecyclePolicy.Action.OPEN -> openCamera()
            CameraLifecyclePolicy.Action.CLOSE -> closeResources()
            CameraLifecyclePolicy.Action.NONE -> Unit
        }
        if (!permission) statusListener("Yêu cầu cấp quyền Camera")
        else if (!userCameraEnabled) statusListener("Camera đang tắt")
        else if (!homeVisible || !displayInteractive) statusListener("Camera nghỉ (Standby)")
    }

    @SuppressLint("MissingPermission")
    private fun openCamera() {
        try {
            val selected = selectCamera() ?: throw IllegalStateException("No BSP Camera2 device")
            statusListener("Đang khởi động camera...")
            manager.openCamera(selected, object : CameraDevice.StateCallback() {
                override fun onOpened(camera: CameraDevice) {
                    if (policy.state() != CameraLifecyclePolicy.State.OPENING) {
                        camera.close()
                        return
                    }
                    device = camera
                    createSession(camera)
                }
                override fun onDisconnected(camera: CameraDevice) {
                    Log.w(TAG, "Camera onDisconnected")
                    camera.close()
                    device = null
                    policy.onOpenFailed()
                    statusListener("Camera bị ngắt kết nối")
                    if (userCameraEnabled && homeVisible && displayInteractive) {
                        cameraHandler.postDelayed(::reconcile, RECONNECT_DELAY_MS)
                    }
                }
                override fun onError(camera: CameraDevice, error: Int) {
                    Log.e(TAG, "Camera onError code: $error")
                    camera.close()
                    device = null
                    policy.onOpenFailed()
                    statusListener("Tự động kết nối lại camera...")
                    if (userCameraEnabled && homeVisible && displayInteractive) {
                        cameraHandler.postDelayed(::reconcile, RECONNECT_DELAY_MS)
                    }
                }
            }, cameraHandler)
        } catch (e: Exception) {
            Log.e(TAG, "Error opening camera", e)
            policy.onOpenFailed()
            closeResources()
            statusListener("Đang kết nối lại...")
            if (userCameraEnabled && homeVisible && displayInteractive) {
                cameraHandler.postDelayed(::reconcile, RECONNECT_DELAY_MS)
            }
        }
    }

    private fun selectCamera(): String? {
        val ids = manager.cameraIdList
        return ids.firstOrNull { id ->
            val facing = manager.getCameraCharacteristics(id).get(CameraCharacteristics.LENS_FACING)
            facing == CameraCharacteristics.LENS_FACING_BACK ||
                facing == CameraCharacteristics.LENS_FACING_EXTERNAL
        } ?: ids.firstOrNull()
    }

    private fun createSession(camera: CameraDevice) {
        val surfaceTexture = texture ?: run {
            closeResources()
            return
        }
        surfaceTexture.setDefaultBufferSize(640, 480)
        val preview = Surface(surfaceTexture)
        previewSurface = preview

        val characteristics = manager.getCameraCharacteristics(camera.id)
        val afModes = characteristics.get(CameraCharacteristics.CONTROL_AF_AVAILABLE_MODES) ?: intArrayOf()

        camera.createCaptureSession(listOf(preview),
            object : CameraCaptureSession.StateCallback() {
                override fun onConfigured(active: CameraCaptureSession) {
                    if (policy.state() != CameraLifecyclePolicy.State.OPENING) {
                        active.close()
                        return
                    }
                    session = active
                    val request = camera.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW).apply {
                        addTarget(preview)
                        if (afModes.contains(CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_VIDEO)) {
                            set(CaptureRequest.CONTROL_AF_MODE, CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_VIDEO)
                        } else if (afModes.contains(CaptureRequest.CONTROL_AF_MODE_AUTO)) {
                            set(CaptureRequest.CONTROL_AF_MODE, CaptureRequest.CONTROL_AF_MODE_AUTO)
                        }
                    }.build()
                    active.setRepeatingRequest(request, null, cameraHandler)
                    policy.onOpened()
                    statusListener("Nhận diện khuôn mặt")
                }
                override fun onConfigureFailed(active: CameraCaptureSession) {
                    Log.e(TAG, "CameraCaptureSession onConfigureFailed")
                    active.close()
                    policy.onOpenFailed()
                    closeResources()
                    statusListener("Tự động thử lại...")
                    if (userCameraEnabled && homeVisible && displayInteractive) {
                        cameraHandler.postDelayed(::reconcile, RECONNECT_DELAY_MS)
                    }
                }
            }, cameraHandler)
    }

    private fun closeResources() {
        try { session?.stopRepeating() } catch (_: Exception) {}
        session?.close(); session = null
        device?.close(); device = null
        previewSurface?.release(); previewSurface = null
        frameInFlight.set(false)
        policy.onClosed()
        if (!userCameraEnabled) {
            statusListener("Camera đang tắt")
        } else {
            statusListener("Camera nghỉ (Standby)")
        }
    }

    override fun close() {
        cameraHandler.post(::closeResources)
        cameraThread.quitSafely()
        analysisExecutor.shutdown()
        if (!analysisExecutor.awaitTermination(2, TimeUnit.SECONDS)) analysisExecutor.shutdownNow()
    }
}
