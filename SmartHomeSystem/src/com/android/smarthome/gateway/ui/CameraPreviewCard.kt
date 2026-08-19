package com.android.smarthome.gateway.ui

import android.graphics.Bitmap
import android.graphics.SurfaceTexture
import android.os.SystemClock
import android.view.TextureView
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import com.android.smarthome.camera.CameraAccessController
import com.android.smarthome.face.FaceObservation
import com.android.smarthome.video.OnnxInferenceService
import com.android.smarthome.video.YoloOutputDecoder

enum class CameraFeedMode(val labelVi: String, val labelEn: String) {
    CSI_AI("AI Cửa chính", "CSI AI"),
    RTSP_IP("IP Camera", "RTSP IP"),
    DUAL_PIP("Song song (PIP)", "Dual PIP")
}

@Composable
fun CameraPreviewCard(
    controller: CameraAccessController,
    status: String,
    detectedFace: FaceObservation? = null,
    faceLabel: String? = null,
    onEnrollClick: (() -> Unit)? = null,
    rtspBitmap: Bitmap? = null,
    rtspDetections: List<OnnxInferenceService.Detection> = emptyList()
) {
    var view: TextureView? = null
    var lastAnalysisTime by remember { mutableStateOf(0L) }
    var isEnabled by remember { mutableStateOf(controller.userCameraEnabled) }
    var feedMode by remember { mutableStateOf(CameraFeedMode.CSI_AI) }

    val powerColor by animateColorAsState(
        if (isEnabled) SmartHomeColors.Success else SmartHomeColors.Danger,
        label = "camera_power_color"
    )

    Box(
        Modifier
            .fillMaxWidth()
            .aspectRatio(16f / 9f)
            .background(Color(0xFF0F1115), RoundedCornerShape(20.dp))
            .border(1.dp, Color.White.copy(alpha = 0.08f), RoundedCornerShape(20.dp))
            .clip(RoundedCornerShape(20.dp)),
        contentAlignment = Alignment.BottomStart
    ) {
        if (isEnabled) {
            when (feedMode) {
                CameraFeedMode.CSI_AI -> {
                    // Local CSI AI Face Recognition View
                    CsiCameraSurface(
                        controller = controller,
                        onViewCreated = { view = it },
                        onFrame = { bmp -> controller.onFrameBitmap(bmp) },
                        detectedFace = detectedFace,
                        faceLabel = faceLabel,
                        modifier = Modifier.matchParentSize()
                    )
                }

                CameraFeedMode.RTSP_IP -> {
                    // RTSP Live Stream View
                    RtspLiveStreamSurface(
                        bitmap = rtspBitmap,
                        detections = rtspDetections,
                        modifier = Modifier.matchParentSize()
                    )
                }

                CameraFeedMode.DUAL_PIP -> {
                    // Main RTSP stream + PIP thumbnail of CSI Camera (or vice-versa)
                    RtspLiveStreamSurface(
                        bitmap = rtspBitmap,
                        detections = rtspDetections,
                        modifier = Modifier.matchParentSize()
                    )

                    // Floating PIP Thumbnail on Bottom-Right
                    Box(
                        Modifier
                            .align(Alignment.BottomEnd)
                            .padding(end = 12.dp, bottom = 12.dp)
                            .width(140.dp)
                            .aspectRatio(16f / 9f)
                            .clip(RoundedCornerShape(12.dp))
                            .background(Color.Black)
                            .border(1.5.dp, SmartHomeColors.Accent, RoundedCornerShape(12.dp))
                    ) {
                        CsiCameraSurface(
                            controller = controller,
                            onViewCreated = { view = it },
                            onFrame = { bmp -> controller.onFrameBitmap(bmp) },
                            detectedFace = detectedFace,
                            faceLabel = faceLabel,
                            modifier = Modifier.matchParentSize()
                        )
                    }
                }
            }
        } else {
            // Minimalist Standby View
            Column(
                Modifier.fillMaxSize(),
                horizontalAlignment = Alignment.CenterHorizontally,
                verticalArrangement = Arrangement.Center
            ) {
                CameraOffVectorIcon(Modifier.size(44.dp), Color.White.copy(alpha = 0.35f))
                Spacer(Modifier.height(10.dp))
                Text(
                    tr("Camera an ninh đang tạm tắt", "Security camera is in standby"),
                    color = Color.White.copy(alpha = 0.65f),
                    fontSize = 13.sp,
                    fontWeight = FontWeight.Medium
                )
                Spacer(Modifier.height(14.dp))
                Button(
                    onClick = {
                        controller.setUserCameraEnabled(true)
                        isEnabled = true
                    },
                    shape = RoundedCornerShape(14.dp),
                    colors = ButtonDefaults.buttonColors(containerColor = SmartHomeColors.Accent)
                ) {
                    Text(
                        tr("Bật Camera", "Turn On Camera"),
                        fontWeight = FontWeight.Bold,
                        fontSize = 12.sp,
                        color = SmartHomeColors.Background
                    )
                }
            }
        }

        // Top Control Header: Feed Mode Selector + Status Badge + Enroll Button + Power Switch
        Row(
            Modifier
                .fillMaxWidth()
                .align(Alignment.TopStart)
                .padding(12.dp),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            // Left: Mode Selector Tabs
            Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(6.dp)
            ) {
                CameraFeedMode.entries.forEach { mode ->
                    val isSelected = feedMode == mode
                    Box(
                        Modifier
                            .clip(RoundedCornerShape(10.dp))
                            .background(
                                if (isSelected) SmartHomeColors.Accent.copy(alpha = 0.9f)
                                else Color.Black.copy(alpha = 0.55f)
                            )
                            .border(
                                1.dp,
                                if (isSelected) SmartHomeColors.Accent else Color.White.copy(alpha = 0.15f),
                                RoundedCornerShape(10.dp)
                            )
                            .clickable { feedMode = mode }
                            .padding(horizontal = 8.dp, vertical = 4.dp)
                    ) {
                        Text(
                            tr(mode.labelVi, mode.labelEn),
                            color = if (isSelected) SmartHomeColors.Background else Color.White.copy(alpha = 0.8f),
                            fontSize = 10.sp,
                            fontWeight = if (isSelected) FontWeight.Bold else FontWeight.Medium
                        )
                    }
                }
            }

            // Right: Actions (Enroll + Camera Power Toggle)
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                if (isEnabled && feedMode != CameraFeedMode.RTSP_IP) {
                    onEnrollClick?.let { onEnroll ->
                        Box(
                            Modifier
                                .clip(RoundedCornerShape(12.dp))
                                .background(SmartHomeColors.Accent)
                                .clickable(onClick = onEnroll)
                                .padding(horizontal = 10.dp, vertical = 5.dp)
                        ) {
                            Text(
                                tr("📸 Đăng ký", "📸 Enroll"),
                                color = SmartHomeColors.Background,
                                fontSize = 11.sp,
                                fontWeight = FontWeight.Bold
                            )
                        }
                    }
                }

                // Power Toggle Button
                Box(
                    Modifier
                        .size(32.dp)
                        .clip(CircleShape)
                        .background(Color.Black.copy(alpha = 0.65f))
                        .border(1.dp, powerColor.copy(alpha = 0.6f), CircleShape)
                        .clickable {
                            val next = !isEnabled
                            controller.setUserCameraEnabled(next)
                            isEnabled = next
                        },
                    contentAlignment = Alignment.Center
                ) {
                    PowerIcon(Modifier.size(15.dp), powerColor)
                }
            }
        }

        // Bottom-Left Status Pill
        AnimatedVisibility(
            visible = isEnabled,
            enter = fadeIn(),
            exit = fadeOut(),
            modifier = Modifier.align(Alignment.BottomStart)
        ) {
            Box(
                Modifier
                    .clip(RoundedCornerShape(topEnd = 12.dp))
                    .background(Color.Black.copy(alpha = 0.75f))
                    .padding(horizontal = 12.dp, vertical = 6.dp)
            ) {
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    Box(
                        Modifier
                            .size(6.dp)
                            .clip(CircleShape)
                            .background(
                                if (status.contains("Nhận diện", true) || feedMode == CameraFeedMode.RTSP_IP)
                                    SmartHomeColors.Success
                                else SmartHomeColors.Accent
                            )
                    )
                    Text(
                        if (feedMode == CameraFeedMode.RTSP_IP) {
                            if (rtspBitmap != null) tr("RTSP: Đang phát trực tiếp 25 FPS", "RTSP: Live Stream 25 FPS")
                            else tr("RTSP: Đang kết nối...", "RTSP: Connecting...")
                        } else {
                            status
                        },
                        color = Color.White.copy(alpha = 0.9f),
                        fontSize = 11.sp,
                        fontWeight = FontWeight.Medium
                    )
                }
            }
        }
    }

    DisposableEffect(controller) {
        onDispose { view?.surfaceTexture?.let(controller::detachPreview) }
    }
}

@Composable
private fun CsiCameraSurface(
    controller: CameraAccessController,
    onViewCreated: (TextureView) -> Unit,
    onFrame: (Bitmap) -> Unit,
    detectedFace: FaceObservation?,
    faceLabel: String?,
    modifier: Modifier = Modifier
) {
    var lastAnalysisTime by remember { mutableStateOf(0L) }

    Box(modifier = modifier) {
        AndroidView(factory = { context ->
            TextureView(context).also { textureView ->
                onViewCreated(textureView)
                textureView.surfaceTextureListener = object : TextureView.SurfaceTextureListener {
                    override fun onSurfaceTextureAvailable(surface: SurfaceTexture, w: Int, h: Int) {
                        controller.attachPreview(surface)
                    }
                    override fun onSurfaceTextureSizeChanged(surface: SurfaceTexture, w: Int, h: Int) = Unit
                    override fun onSurfaceTextureUpdated(surface: SurfaceTexture) {
                        val now = SystemClock.elapsedRealtime()
                        if (now - lastAnalysisTime >= 100L) { // ~10 fps face recognition sampling
                            lastAnalysisTime = now
                            textureView.getBitmap(160, 120)?.let { bmp ->
                                onFrame(bmp)
                            }
                        }
                    }
                    override fun onSurfaceTextureDestroyed(surface: SurfaceTexture): Boolean {
                        controller.detachPreview(surface)
                        return true
                    }
                }
            }
        }, modifier = Modifier.matchParentSize())

        // Real-time Face Bounding Box & 5 Landmark Points Overlay
        detectedFace?.let { face ->
            Canvas(Modifier.matchParentSize()) {
                val scaleX = size.width / 160f
                val scaleY = size.height / 120f
                val left = face.x * scaleX
                val top = face.y * scaleY
                val boxWidth = face.width * scaleX
                val boxHeight = face.height * scaleY

                val isRecognized = faceLabel != null &&
                    !faceLabel.contains("Chưa đăng ký") &&
                    !faceLabel.contains("Unknown") &&
                    !faceLabel.contains("Giữ yên") &&
                    !faceLabel.contains("Không thể")

                val boxColor = if (isRecognized) Color(0xFF34C759) else Color(0xFFE3A857)
                val cornerLen = minOf(boxWidth, boxHeight) * 0.28f
                val strokeW = 3.5.dp.toPx()

                // Top-Left corner
                drawLine(boxColor, Offset(left, top), Offset(left + cornerLen, top), strokeWidth = strokeW, cap = StrokeCap.Round)
                drawLine(boxColor, Offset(left, top), Offset(left, top + cornerLen), strokeWidth = strokeW, cap = StrokeCap.Round)

                // Top-Right corner
                drawLine(boxColor, Offset(left + boxWidth, top), Offset(left + boxWidth - cornerLen, top), strokeWidth = strokeW, cap = StrokeCap.Round)
                drawLine(boxColor, Offset(left + boxWidth, top), Offset(left + boxWidth, top + cornerLen), strokeWidth = strokeW, cap = StrokeCap.Round)

                // Bottom-Left corner
                drawLine(boxColor, Offset(left, top + boxHeight), Offset(left + cornerLen, top + boxHeight), strokeWidth = strokeW, cap = StrokeCap.Round)
                drawLine(boxColor, Offset(left, top + boxHeight), Offset(left, top + boxHeight - cornerLen), strokeWidth = strokeW, cap = StrokeCap.Round)

                // Bottom-Right corner
                drawLine(boxColor, Offset(left + boxWidth, top + boxHeight), Offset(left + boxWidth - cornerLen, top + boxHeight), strokeWidth = strokeW, cap = StrokeCap.Round)
                drawLine(boxColor, Offset(left + boxWidth, top + boxHeight), Offset(left + boxWidth, top + boxHeight - cornerLen), strokeWidth = strokeW, cap = StrokeCap.Round)

                // 5 Facial landmarks dots
                val lm = face.landmarks()
                if (lm != null && lm.size >= 10) {
                    for (p in 0 until 5) {
                        val px = lm[p * 2].toFloat() * scaleX
                        val py = lm[p * 2 + 1].toFloat() * scaleY
                        drawCircle(boxColor, radius = 3.dp.toPx(), center = Offset(px, py))
                    }
                }
            }
        }
    }
}

@Composable
private fun RtspLiveStreamSurface(
    bitmap: Bitmap?,
    detections: List<OnnxInferenceService.Detection>,
    modifier: Modifier = Modifier
) {
    Box(
        modifier = modifier.background(Color.Black),
        contentAlignment = Alignment.Center
    ) {
        if (bitmap != null) {
            Image(
                bitmap = bitmap.asImageBitmap(),
                contentDescription = "RTSP Live Stream",
                modifier = Modifier.fillMaxSize(),
                contentScale = ContentScale.Crop
            )

            // Real-time YOLO Bounding Boxes Overlay
            Canvas(Modifier.fillMaxSize()) {
                val canvasW = size.width
                val canvasH = size.height
                val imgW = bitmap.width.toFloat()
                val imgH = bitmap.height.toFloat()

                val scale = maxOf(canvasW / imgW, canvasH / imgH)
                val dx = (canvasW - imgW * scale) / 2f
                val dy = (canvasH - imgH * scale) / 2f

                for (det in detections) {
                    val rect = det.boundingBox
                    val mappedLeft = rect.left * scale + dx
                    val mappedTop = rect.top * scale + dy
                    val mappedRight = rect.right * scale + dx
                    val mappedBottom = rect.bottom * scale + dy

                    val isFallen = det.className == YoloOutputDecoder.CLASS_NAME_FALLEN
                    val color = if (isFallen) Color(0xFFFF3B30) else Color(0xFF38BDF8)

                    drawRoundRect(
                        color = color,
                        topLeft = Offset(mappedLeft, mappedTop),
                        size = Size(mappedRight - mappedLeft, mappedBottom - mappedTop),
                        cornerRadius = androidx.compose.ui.geometry.CornerRadius(6.dp.toPx()),
                        style = Stroke(width = 3.dp.toPx())
                    )
                }
            }
        } else {
            Column(
                horizontalAlignment = Alignment.CenterHorizontally,
                verticalArrangement = Arrangement.Center
            ) {
                CameraApertureIcon(Modifier.size(36.dp), SmartHomeColors.Accent)
                Spacer(Modifier.height(10.dp))
                Text(
                    tr("Đang kết nối luồng RTSP...", "Connecting RTSP Stream..."),
                    color = SmartHomeColors.TextSecondary,
                    fontSize = 12.sp
                )
            }
        }
    }
}

@Composable
private fun PowerIcon(modifier: Modifier, color: Color) {
    Canvas(modifier) {
        val stroke = Stroke(width = size.minDimension * 0.12f, cap = StrokeCap.Round)
        drawArc(
            color = color,
            startAngle = 135f,
            sweepAngle = 270f,
            useCenter = false,
            topLeft = Offset(size.width * 0.15f, size.height * 0.15f),
            size = Size(size.width * 0.70f, size.height * 0.70f),
            style = stroke
        )
        drawLine(
            color = color,
            start = Offset(size.width * 0.50f, size.height * 0.08f),
            end = Offset(size.width * 0.50f, size.height * 0.48f),
            strokeWidth = stroke.width,
            cap = StrokeCap.Round
        )
    }
}

@Composable
private fun CameraOffVectorIcon(modifier: Modifier, color: Color) {
    Canvas(modifier) {
        val stroke = Stroke(width = size.minDimension * 0.08f, cap = StrokeCap.Round)
        drawRoundRect(
            color = color,
            topLeft = Offset(size.width * 0.12f, size.height * 0.28f),
            size = Size(size.width * 0.76f, size.height * 0.54f),
            cornerRadius = androidx.compose.ui.geometry.CornerRadius(6.dp.toPx()),
            style = stroke
        )
        drawCircle(
            color = color,
            radius = size.minDimension * 0.18f,
            center = Offset(size.width * 0.50f, size.height * 0.55f),
            style = stroke
        )
        drawLine(
            color = color,
            start = Offset(size.width * 0.15f, size.height * 0.20f),
            end = Offset(size.width * 0.85f, size.height * 0.88f),
            strokeWidth = stroke.width,
            cap = StrokeCap.Round
        )
    }
}
