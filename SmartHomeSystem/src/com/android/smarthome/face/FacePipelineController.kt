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
    @Volatile var enrollmentActive: (() -> Boolean)? = null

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
    private var wasEnrollmentActive = false
    private var evidenceEmitted = false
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


            val enrolling = enrollmentActive?.invoke() == true
            if (enrolling != wasEnrollmentActive) {
                reset()
                wasEnrollmentActive = enrolling
            }

            val now = face.timestampMillis
            val bitmap = FaceImageUtils.bitmap(frame)
            try {
                val embedding = recognizer.extract(bitmap, face.landmarks())
                val padScore = pad.liveScore(bitmap, face)

                if (enrolling) {
                    processEnrollmentSample(tracked.trackId, face, embedding, padScore, now)
                    return
                }

                val match = credentials.match(embedding)
                if (match == null) {
                    listener.onFaceDetected(face, "Khuôn mặt: Chưa đăng ký", 0f)
                    listener.onStatus("Khuôn mặt chưa đăng ký (Unknown)")
                    reset()
                    return
                }

                candidate = match
                listener.onFaceDetected(face, "Đang xác minh người thật", 0f)

                when (consensus.observe(tracked.trackId, match.identityId, match.score, padScore, now)) {
                    TemporalConsensus.Result.DENY -> deny("Phát hiện ảnh/màn hình giả mạo")
                    TemporalConsensus.Result.EXPIRED -> deny("Xác minh người thật quá thời gian")
                    TemporalConsensus.Result.PAD_READY -> {
                        if (padScore < manifest.padRealThreshold()) deny("Phát hiện ảnh/màn hình giả mạo")
                        else processChallenge(tracked.trackId, face, match, now)
                    }
                    TemporalConsensus.Result.GRANT -> {
                        publishVerified(face, match)
                    }
                    else -> listener.onStatus("Đang kiểm tra chống giả mạo...")
                }
            } finally {
                bitmap.recycle()
            }
        } catch (e: Exception) {
            Log.e("FacePipelineController", "Error in face processing frame", e)
            deny()
        }
    }

    private fun processEnrollmentSample(
        trackId: Long,
        face: FaceObservation,
        embedding: FloatArray,
        padScore: Double,
        now: Long
    ) {
        listener.onFaceDetected(face, "Đăng ký: kiểm tra người thật", 0f)
        when (consensus.observe(trackId, 1L, 1.0, padScore, now)) {
            TemporalConsensus.Result.DENY -> deny("Từ chối đăng ký từ ảnh/màn hình")
            TemporalConsensus.Result.EXPIRED -> deny("Xác minh đăng ký quá thời gian")
            TemporalConsensus.Result.PAD_READY -> {
                if (padScore < manifest.padRealThreshold()) {
                    deny("Từ chối đăng ký từ ảnh/màn hình")
                    return
                }
                val passed = observeChallenge(trackId, face, now)
                if (passed && consensus.completeChallenge(trackId, 1L, now) == TemporalConsensus.Result.GRANT) {
                    listener.onStatus("Đã xác minh người thật, đang thu mẫu...")
                }
            }
            TemporalConsensus.Result.GRANT -> {
                if (padScore < manifest.padRealThreshold()) {
                    deny("Mất tín hiệu người thật trong khi đăng ký")
                    return
                }
                enrollmentSink?.invoke(face, embedding)
            }
            else -> listener.onStatus("Đăng ký: đang kiểm tra chống giả mạo...")
        }
    }

    private fun processChallenge(
        trackId: Long,
        face: FaceObservation,
        match: FaceCredentialRepository.Match,
        now: Long
    ) {
        if (observeChallenge(trackId, face, now)) {
            when (consensus.completeChallenge(trackId, match.identityId, now)) {
                TemporalConsensus.Result.GRANT -> publishVerified(face, match)
                else -> deny("Thử thách chuyển động không hợp lệ")
            }
        }
    }

    private fun observeChallenge(trackId: Long, face: FaceObservation, now: Long): Boolean {
        if (challenge == null) {
            challengeDirection = if (random.nextBoolean()) HeadTurnChallenge.Direction.LEFT
                else HeadTurnChallenge.Direction.RIGHT
            challenge = HeadTurnChallenge(challengeDirection!!, 4_000, .12, .20)
        }
        val direction = if (challengeDirection == HeadTurnChallenge.Direction.LEFT) "trái" else "phải"
        return when (challenge!!.observe(trackId, face.landmarks(), now)) {
            HeadTurnChallenge.Result.PASSED -> true
            HeadTurnChallenge.Result.DENIED -> { deny("Khuôn mặt thay đổi trong thử thách"); false }
            HeadTurnChallenge.Result.EXPIRED -> { deny("Không hoàn tất quay mặt"); false }
            HeadTurnChallenge.Result.WAITING -> {
                listener.onStatus("Hãy nhìn thẳng, quay mặt sang $direction rồi nhìn thẳng lại")
                false
            }
        }
    }

    private fun publishVerified(face: FaceObservation, match: FaceCredentialRepository.Match) {
        val scorePercent = (match.score * 100.0).coerceIn(0.0, 100.0)
        val label = "User #${match.identityId} (${String.format("%.1f", scorePercent)}%)"
        listener.onFaceDetected(face, label, match.score.toFloat())
        listener.onStatus(if (authorizing) "✅ Đã xác thực - Mở cửa" else "✅ Đã xác thực (Test Mode)")
        if (!evidenceEmitted) {
            evidenceEmitted = true
            listener.onVerifiedEvidence(match.identityId, authorizing)
        }
    }

    private fun deny(reason: String = "Không thể xác thực khuôn mặt") {
        listener.onStatus(reason)
        listener.onDenied()
        reset()
    }
    private fun reset() {
        consensus = newConsensus()
        challenge = null
        challengeDirection = null
        candidate = null
        evidenceEmitted = false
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
