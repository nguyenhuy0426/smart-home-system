// src/com/android/smarthome/security/FaceEnrollmentController.kt
package com.android.smarthome.security

import android.content.Context
import android.util.Log
import com.android.smarthome.face.FaceCredentialRepository
import com.android.smarthome.face.FaceEnrollmentSession
import com.android.smarthome.face.FaceObservation
import com.android.smarthome.mesh.BleMeshService
import com.android.smarthome.mesh.MeshMessages
import com.android.smarthome.mesh.MeshVendorCodec

class FaceEnrollmentController(
    context: Context,
    private val credentials: FaceCredentialRepository,
    private val status: (String) -> Unit
) : AutoCloseable {
    private val appContext = context.applicationContext
    private var mesh: BleMeshService? = null
    @Volatile private var session: FaceEnrollmentSession? = null
    @Volatile private var activeRequestId: ByteArray? = null

    private val vendorListener: (Int, Int, Any) -> Unit = { source, opcode, message ->
        if (opcode == MeshVendorCodec.OP_FACE_ENROLLMENT && message is MeshMessages.Enrollment) {
            handleEnrollment(source, message)
        }
    }

    fun startLocalEnrollment(identityId: Long = (credentials.identities().maxOrNull() ?: 0L) + 1L) {
        session = FaceEnrollmentSession(identityId, TARGET_SAMPLES, FaceEnrollmentSession.DEFAULT_TIMEOUT_MILLIS)
        status("📸 Đang quét đăng ký: ID $identityId (Nhìn thẳng camera)")
        Log.i("FaceEnrollmentController", "Started local face enrollment for identity $identityId")
    }

    fun isEnrollmentActive(): Boolean = session != null

    fun onSample(observation: FaceObservation, embedding: FloatArray) {
        val active = session ?: return
        when (active.onSample(embedding, observation.timestampMillis)) {
            FaceEnrollmentSession.Result.READY -> {
                credentials.replace(active.identityId(), active.samples())
                status("✅ Đăng ký thành công khuôn mặt ID ${active.identityId()}!")
                Log.i("FaceEnrollmentController", "Face enrollment complete for ID ${active.identityId()}")
                session = null
                activeRequestId = null
            }
            FaceEnrollmentSession.Result.EXPIRED -> {
                status("Hết thời gian đăng ký khuôn mặt")
                session = null
                activeRequestId = null
            }
            FaceEnrollmentSession.Result.WAITING -> {
                status("📸 Đang ghi nhận đặc trưng khuôn mặt...")
            }
        }
    }

    private fun handleEnrollment(source: Int, message: MeshMessages.Enrollment) {
        when (message.action) {
            MeshMessages.Enrollment.ACTION_START -> {
                val identityId = (credentials.identities().maxOrNull() ?: 0L) + 1L
                session = FaceEnrollmentSession(identityId, TARGET_SAMPLES, FaceEnrollmentSession.DEFAULT_TIMEOUT_MILLIS)
                activeRequestId = message.requestId()
                status("Enrollment started: $identityId")
                mesh?.sendVendor(
                    source, MeshVendorCodec.OP_FACE_ENROLLMENT,
                    MeshVendorCodec.encodeEnrollment(
                        MeshMessages.Enrollment(MeshMessages.Enrollment.ACTION_ACCEPTED, message.requestId())
                    )
                )
            }
            MeshMessages.Enrollment.ACTION_CANCEL -> {
                if (activeRequestId?.contentEquals(message.requestId()) == true) {
                    session = null
                    activeRequestId = null
                    status("Enrollment cancelled")
                }
            }
            else -> Unit
        }
    }

    @Synchronized fun attach(service: BleMeshService?) {
        mesh?.removeVendorListener(vendorListener)
        mesh = service
        service?.addVendorListener(vendorListener)
    }

    override fun close() = attach(null)

    private companion object {
        const val TARGET_SAMPLES = 5
    }
}
