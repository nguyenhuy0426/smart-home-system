// src/com/android/smarthome/face/FacePipelineController.kt
package com.android.smarthome.face

import android.content.Context
import android.util.Log
import com.android.smarthome.camera.YuvFrame
import java.security.SecureRandom

class FacePipelineController(
    context: Context,
    private val credentials: FaceCredentialRepository,
    private val manifest: FaceModelManifest,
    private val listener: Listener
) : AutoCloseable {
    interface Listener {
        fun onStatus(status: String)
        fun onFaceDetected(observation: FaceObservation?, identityName: String?, confidence: Float)
        fun onVerifiedEvidence(identityId: Long, authorizing: Boolean)
        fun onDenied()
    }

    @Volatile var enrollmentSink: ((FaceObservation, FloatArray) -> Unit)? = null

    private val appContext = context.applicationContext
    private val authorizing = manifest.faceUnlockEnabled()
    private val detectorDelegate = lazy { YuNetDetector(appContext) }
    private val recognizerDelegate = lazy { ArcFaceRecognizer(appContext) }
    private val padDelegate = lazy { MiniFasNetPadEngine(appContext) }
    private val detector by detectorDelegate
    private val recognizer by recognizerDelegate
    private val pad by padDelegate
    private val tracker = FaceTracker(.30, 500)
    private val quality = FaceQualityGate(24, 10.0, 15.0, 240.0, 40.0, 35.0, 35.0, .45)
    private var consensus = newConsensus()
    private var challenge: HeadTurnChallenge? = null
    private var challengeDirection: HeadTurnChallenge.Direction? = null
    private var candidate: FaceCredentialRepository.Match? = null
    private val random = SecureRandom()

    @Synchronized fun onFrame(frame: YuvFrame) {
        try {
            val faces = detector.detect(frame, scoreThreshold = .45)
            if (faces.isEmpty()) {
                listener.onFaceDetected(null, null, 0f)
                return
            }
            val tracked = tracker.update(faces, frame.timestampNanos / 1_000_000L)
            if (tracked.multipleFaces) {
                listener.onFaceDetected(faces.firstOrNull(), "Phát hiện nhiều người", 0f)
                deny()
                return
            }
            val face = tracked.observation ?: run {
                listener.onFaceDetected(null, null, 0f)
                return
            }
            if (tracked.changed) { reset(); return }
            if (quality.evaluate(face) != FaceQualityGate.Reason.PASS) {
                listener.onFaceDetected(face, "Giữ yên khuôn mặt", 0f)
                listener.onStatus("Vui lòng nhìn thẳng và giữ yên")
                return
            }

            val now = face.timestampMillis
            val bitmap = FaceImageUtils.bitmap(frame)
            try {
                val embedding = recognizer.extract(bitmap, face.landmarks())
                enrollmentSink?.invoke(face, embedding)

                val match = credentials.match(embedding)
                if (match == null) {
                    listener.onFaceDetected(face, "Khuôn mặt: Chưa đăng ký", 0f)
                    listener.onStatus("Khuôn mặt chưa đăng ký (Unknown)")
                    reset()
                    return
                }

                candidate = match
                val padScore = pad.liveScore(bitmap, face)
                val padReal = padScore >= manifest.padRealThreshold()
                val scorePercent = (match.score * 100.0).coerceIn(0.0, 100.0)
                val label = "User #${match.identityId} (${String.format("%.1f", scorePercent)}%)"

                listener.onFaceDetected(face, label, match.score.toFloat())
                listener.onStatus("Đã nhận diện $label")

                when (consensus.observe(tracked.trackId, match.identityId, match.score, padScore, now)) {
                    TemporalConsensus.Result.DENY, TemporalConsensus.Result.EXPIRED -> deny()
                    TemporalConsensus.Result.PAD_READY -> listener.onStatus("Chuẩn bị quay mặt")
                    TemporalConsensus.Result.GRANT -> {
                        listener.onStatus(if (authorizing) "✅ Đã xác thực - Mở cửa" else "✅ Đã xác thực (Test Mode)")
                        listener.onVerifiedEvidence(match.identityId, authorizing)
                    }
                    else -> Unit
                }
            } finally {
                bitmap.recycle()
            }
        } catch (e: Exception) {
            Log.e("FacePipelineController", "Error in face processing frame", e)
            deny()
        }
    }

    private fun deny() {
        listener.onStatus("Không thể xác thực khuôn mặt")
        listener.onDenied()
        reset()
    }
    private fun reset() {
        consensus = newConsensus()
        challenge = null
        challengeDirection = null
        candidate = null
    }
    private fun newConsensus() = TemporalConsensus(
        manifest.identityEnterThreshold(), manifest.identityKeepThreshold(), manifest.padRealThreshold(),
        manifest.padSamplesMin(), manifest.padSamplesMax(), manifest.padWindowMsMin(), manifest.padWindowMsMax()
    )
    override fun close() {
        if (detectorDelegate.isInitialized()) detector.close()
        if (recognizerDelegate.isInitialized()) recognizer.close()
        if (padDelegate.isInitialized()) pad.close()
    }
}
