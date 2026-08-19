package com.android.smarthome.gateway.ui

import android.widget.Toast
import androidx.compose.animation.*
import androidx.compose.animation.core.*
import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.rotate
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.*
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.android.smarthome.security.OAuthBackendHandler
import org.json.JSONObject

@Composable
fun SettingsScreen(
    state: SmartHomeController.State,
    controller: SmartHomeController,
    onTestRtspStream: ((String) -> Unit)? = null,
    onSaveRtspConfig: ((String, String, String) -> Unit)? = null,
    onScanBleToggle: ((Boolean) -> Unit)? = null,
    onProvisionBleNode: ((String) -> Unit)? = null
) {
    val context = LocalContext.current
    var isScanningBle by remember { mutableStateOf(false) }

    // RTSP Configuration State from CameraConfigStore & Secrets
    val storedConfig = remember { com.android.smarthome.video.CameraConfigStore.loadConfig(context) }
    var rtspUrl by remember { mutableStateOf(storedConfig.url) }
    var rtspPort by remember { mutableStateOf(storedConfig.port.toString()) }
    var rtspAuthKey by remember { mutableStateOf(storedConfig.authKey) }
    var useRemoteRtsp by remember { mutableStateOf(storedConfig.useRemote) }

    // Mock/Live Discovered BLE Nodes list
    val bleNodes = remember {
        mutableStateListOf(
            BleDiscoveredNode("0x0001", "ESP32-S3 Môi trường (Node 1)", "C4:4F:33:18:9A:2B", -58, "Provisioned (Active)"),
            BleDiscoveredNode("0x0002", "ESP32-S3 Khóa cửa/RFID (Node 2)", "C4:4F:33:18:9B:4C", -64, "Provisioned (Active)"),
            BleDiscoveredNode("0x0003", "ESP32-CAM Camera IP (Node 3)", "C4:4F:33:18:9C:6D", -72, "Standby RTSP"),
            BleDiscoveredNode("0x0004", "Node Chưa cấu hình (Unprovisioned)", "30:AE:A4:05:81:10", -83, "Unprovisioned")
        )
    }

    LazyColumn(
        Modifier
            .fillMaxSize()
            .padding(18.dp),
        verticalArrangement = Arrangement.spacedBy(18.dp)
    ) {
        // Top Header
        item {
            Row(
                Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Column {
                    Text(
                        tr("CẤU HÌNH & TÙY CHỈNH HỆ THỐNG", "SYSTEM CONFIGURATION & PREFERENCES"),
                        color = SmartHomeColors.Accent,
                        fontSize = 11.sp,
                        fontWeight = FontWeight.Bold,
                        letterSpacing = 1.2.sp
                    )
                    Text(
                        tr("Cài Đặt Gateway AOSP", "AOSP Gateway Settings"),
                        color = SmartHomeColors.TextPrimary,
                        fontSize = 20.sp,
                        fontWeight = FontWeight.Bold
                    )
                }

                Box(
                    Modifier
                        .clip(RoundedCornerShape(12.dp))
                        .background(SmartHomeColors.CardAlt)
                        .padding(horizontal = 12.dp, vertical = 6.dp)
                ) {
                    Text(
                        "AOSP Android 15 · RPi4",
                        color = SmartHomeColors.TextSecondary,
                        fontSize = 11.sp,
                        fontWeight = FontWeight.Medium
                    )
                }
            }
        }

        // Section 1: Theme Switcher
        item {
            SettingsSectionCard(
                title = tr("GIAO DIỆN & THEME", "APPEARANCE & THEME"),
                subtitle = tr("Tùy chỉnh màu sắc, phong cách hiển thị và hiệu ứng mờ kính Liquid Glass", "Customize visual identity, themes, and Apple liquid glassmorphism")
            ) {
                Column(verticalArrangement = Arrangement.spacedBy(16.dp)) {
                    // Theme Selector Grid
                    Row(
                        Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(10.dp)
                    ) {
                        AppThemeMode.entries.forEach { themeMode ->
                            val isSelected = ThemeManager.currentTheme == themeMode
                            val primaryColor = when (themeMode) {
                                AppThemeMode.GOLD_DARKEN_LIQUID -> Color(0xFFF59E0B)
                                AppThemeMode.OBSIDIAN_DARK -> Color(0xFFFFFFFF)
                                AppThemeMode.NEON_CYBERPUNK -> Color(0xFFFF007F)
                                AppThemeMode.APPLE_LIGHT -> Color(0xFF007AFF)
                            }
                            val bgPreview = when (themeMode) {
                                AppThemeMode.GOLD_DARKEN_LIQUID -> Color(0xFF000000)
                                AppThemeMode.OBSIDIAN_DARK -> Color(0xFF0A0A0A)
                                AppThemeMode.NEON_CYBERPUNK -> Color(0xFF0A0414)
                                AppThemeMode.APPLE_LIGHT -> Color(0xFFF4F6F9)
                            }

                            Box(
                                Modifier
                                    .weight(1f)
                                    .clip(RoundedCornerShape(16.dp))
                                    .background(bgPreview)
                                    .border(
                                        if (isSelected) 2.dp else 1.dp,
                                        if (isSelected) primaryColor else SmartHomeColors.Stroke,
                                        RoundedCornerShape(16.dp)
                                    )
                                    .clickable {
                                        ThemeManager.setTheme(themeMode)
                                    }
                                    .padding(12.dp)
                            ) {
                                Column(
                                    horizontalAlignment = Alignment.CenterHorizontally,
                                    verticalArrangement = Arrangement.spacedBy(8.dp),
                                    modifier = Modifier.fillMaxWidth()
                                ) {
                                    Row(
                                        horizontalArrangement = Arrangement.spacedBy(4.dp),
                                        verticalAlignment = Alignment.CenterVertically
                                    ) {
                                        Box(Modifier.size(12.dp).clip(CircleShape).background(primaryColor))
                                        Box(Modifier.size(12.dp).clip(CircleShape).background(primaryColor.copy(alpha = 0.4f)))
                                        Box(Modifier.size(12.dp).clip(CircleShape).background(Color.White.copy(alpha = 0.2f)))
                                    }
                                    Text(
                                        tr(themeMode.titleVi, themeMode.titleEn),
                                        color = if (themeMode == AppThemeMode.APPLE_LIGHT) Color(0xFF0F172A) else Color.White,
                                        fontSize = 11.sp,
                                        fontWeight = if (isSelected) FontWeight.Bold else FontWeight.Medium,
                                        maxLines = 1
                                    )
                                    if (isSelected) {
                                        Box(
                                            Modifier
                                                .clip(RoundedCornerShape(6.dp))
                                                .background(primaryColor.copy(alpha = 0.2f))
                                                .padding(horizontal = 6.dp, vertical = 2.dp)
                                        ) {
                                            Text(
                                                tr("Đang chọn", "Active"),
                                                color = primaryColor,
                                                fontSize = 9.sp,
                                                fontWeight = FontWeight.Bold
                                            )
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // Liquid Glass Transparency Slider
                    Column(
                        Modifier
                            .fillMaxWidth()
                            .clip(RoundedCornerShape(16.dp))
                            .background(SmartHomeColors.CardAlt)
                            .border(1.dp, SmartHomeColors.Stroke, RoundedCornerShape(16.dp))
                            .padding(16.dp),
                        verticalArrangement = Arrangement.spacedBy(10.dp)
                    ) {
                        Row(
                            Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.SpaceBetween,
                            verticalAlignment = Alignment.CenterVertically
                        ) {
                            Column {
                                Text(
                                    tr("ĐỘ TRONG SUỐT KÍNH LIQUID GLASS", "LIQUID GLASS OPACITY"),
                                    color = SmartHomeColors.TextPrimary,
                                    fontSize = 12.sp,
                                    fontWeight = FontWeight.Bold
                                )
                                Text(
                                    tr("Tăng giảm độ mờ trong suốt của các panel giao diện (Hiệu ứng Apple Liquid Glass)", "Adjust translucent glassmorphism blur and transparency"),
                                    color = SmartHomeColors.TextSecondary,
                                    fontSize = 11.sp
                                )
                            }
                            Box(
                                Modifier
                                    .clip(RoundedCornerShape(8.dp))
                                    .background(SmartHomeColors.Accent.copy(alpha = 0.15f))
                                    .border(1.dp, SmartHomeColors.Accent.copy(alpha = 0.3f), RoundedCornerShape(8.dp))
                                    .padding(horizontal = 10.dp, vertical = 4.dp)
                            ) {
                                val percent = (ThemeManager.glassOpacity * 100).toInt()
                                Text(
                                    "$percent%",
                                    color = SmartHomeColors.Accent,
                                    fontSize = 12.sp,
                                    fontWeight = FontWeight.Bold
                                )
                            }
                        }

                        Row(
                            Modifier.fillMaxWidth(),
                            verticalAlignment = Alignment.CenterVertically,
                            horizontalArrangement = Arrangement.spacedBy(12.dp)
                        ) {
                            Text(
                                tr("Trong suốt (40%)", "Translucent (40%)"),
                                color = SmartHomeColors.TextMuted,
                                fontSize = 11.sp
                            )
                            Slider(
                                value = ThemeManager.glassOpacity,
                                onValueChange = { ThemeManager.updateGlassOpacity(it) },
                                valueRange = 0.40f..1.0f,
                                modifier = Modifier.weight(1f),
                                colors = SliderDefaults.colors(
                                    thumbColor = SmartHomeColors.Accent,
                                    activeTrackColor = SmartHomeColors.Accent,
                                    inactiveTrackColor = SmartHomeColors.Stroke
                                )
                            )
                            Text(
                                tr("Đục đặc (100%)", "Solid (100%)"),
                                color = SmartHomeColors.TextMuted,
                                fontSize = 11.sp
                            )
                        }
                    }
                }
            }
        }

        // Section 2: RTSP Camera Configuration (NAT Port / IP Camera)
        item {
            SettingsSectionCard(
                title = tr("CẤU HÌNH CAMERA RTSP & NAT PORT IP", "RTSP CAMERA & NAT PORT CONFIGURATION"),
                subtitle = tr("Nhập liên kết RTSP camera qua IP nội mạng hoặc NAT port DDNS để xem trực tiếp", "Input local or NAT-forwarded RTSP link to decode video stream")
            ) {
                Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                    // RTSP URL input
                    OutlinedTextField(
                        value = rtspUrl,
                        onValueChange = { rtspUrl = it },
                        label = { Text(tr("Địa chỉ luồng RTSP (RTSP Stream URL)", "RTSP Stream URL")) },
                        placeholder = { Text("rtsp://192.168.1.150:554/live hoặc rtsp://my-ddns.org:8554/stream") },
                        modifier = Modifier.fillMaxWidth(),
                        shape = RoundedCornerShape(14.dp),
                        colors = OutlinedTextFieldDefaults.colors(
                            focusedBorderColor = SmartHomeColors.Accent,
                            unfocusedBorderColor = SmartHomeColors.Stroke,
                            focusedTextColor = SmartHomeColors.TextPrimary,
                            unfocusedTextColor = SmartHomeColors.TextPrimary
                        ),
                        singleLine = true
                    )

                    Row(
                        Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(10.dp)
                    ) {
                        OutlinedTextField(
                            value = rtspPort,
                            onValueChange = { rtspPort = it },
                            label = { Text(tr("Cổng RTSP (Port)", "RTSP Port")) },
                            modifier = Modifier.weight(1f),
                            shape = RoundedCornerShape(14.dp),
                            colors = OutlinedTextFieldDefaults.colors(
                                focusedBorderColor = SmartHomeColors.Accent,
                                unfocusedBorderColor = SmartHomeColors.Stroke,
                                focusedTextColor = SmartHomeColors.TextPrimary,
                                unfocusedTextColor = SmartHomeColors.TextPrimary
                            ),
                            singleLine = true
                        )

                        OutlinedTextField(
                            value = rtspAuthKey,
                            onValueChange = { rtspAuthKey = it },
                            label = { Text(tr("Khóa xác thực (Tùy chọn)", "Auth Key / Token (Optional)")) },
                            modifier = Modifier.weight(2f),
                            shape = RoundedCornerShape(14.dp),
                            colors = OutlinedTextFieldDefaults.colors(
                                focusedBorderColor = SmartHomeColors.Accent,
                                unfocusedBorderColor = SmartHomeColors.Stroke,
                                focusedTextColor = SmartHomeColors.TextPrimary,
                                unfocusedTextColor = SmartHomeColors.TextPrimary
                            ),
                            singleLine = true
                        )
                    }

                    // Action buttons (Test Stream & Save)
                    Row(
                        Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(10.dp)
                    ) {
                        Button(
                            onClick = {
                                onTestRtspStream?.invoke(rtspUrl)
                                Toast.makeText(
                                    context,
                                    tr("Đang kết nối thử nghiệm luồng RTSP...", "Testing RTSP stream connection..."),
                                    Toast.LENGTH_SHORT
                                ).show()
                            },
                            modifier = Modifier
                                .weight(1f)
                                .height(44.dp),
                            shape = RoundedCornerShape(12.dp),
                            colors = ButtonDefaults.buttonColors(containerColor = SmartHomeColors.AccentSoft)
                        ) {
                            Text(
                                tr("▶ Kiểm tra luồng video", "▶ Test Stream"),
                                color = SmartHomeColors.Accent,
                                fontWeight = FontWeight.Bold,
                                fontSize = 12.sp
                            )
                        }

                        Button(
                            onClick = {
                                val portInt = rtspPort.toIntOrNull() ?: 554
                                com.android.smarthome.video.CameraConfigStore.saveConfig(
                                    context = context,
                                    url = rtspUrl,
                                    port = portInt,
                                    authKey = rtspAuthKey,
                                    useRemote = useRemoteRtsp
                                )
                                onSaveRtspConfig?.invoke(rtspUrl, rtspPort, rtspAuthKey)
                                Toast.makeText(
                                    context,
                                    tr("Đã lưu cấu hình RTSP thành công!", "RTSP configuration saved successfully!"),
                                    Toast.LENGTH_SHORT
                                ).show()
                            },
                            modifier = Modifier
                                .weight(1f)
                                .height(44.dp),
                            shape = RoundedCornerShape(12.dp),
                            colors = ButtonDefaults.buttonColors(containerColor = SmartHomeColors.Accent)
                        ) {
                            Text(
                                tr("💾 Lưu cấu hình Camera", "💾 Save Configuration"),
                                color = SmartHomeColors.Background,
                                fontWeight = FontWeight.Bold,
                                fontSize = 12.sp
                            )
                        }
                    }
                }
            }
        }

        // Section 3: BLE Mesh & Node Configuration
        item {
            SettingsSectionCard(
                title = tr("KẾT NỐI BLE MESH & NODE THIẾT BỊ", "BLE MESH & HARDWARE NODES"),
                subtitle = tr("Quét và quản lý các node ESP32 (Môi trường, Khóa cửa vân tay, Camera)", "Scan and manage ESP32 nodes over BLE Mesh")
            ) {
                Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                    Row(
                        Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Text(
                            "${tr("Danh sách Node phát hiện", "Discovered Nodes")} (${bleNodes.size})",
                            color = SmartHomeColors.TextPrimary,
                            fontSize = 13.sp,
                            fontWeight = FontWeight.Bold
                        )

                        // Scan Toggle Button
                        Button(
                            onClick = {
                                val next = !isScanningBle
                                isScanningBle = next
                                onScanBleToggle?.invoke(next)
                                Toast.makeText(
                                    context,
                                    if (next) tr("Bắt đầu quét thiết bị BLE Mesh...", "Scanning BLE Mesh nodes...")
                                    else tr("Đã dừng quét BLE", "BLE scan stopped"),
                                    Toast.LENGTH_SHORT
                                ).show()
                            },
                            shape = RoundedCornerShape(12.dp),
                            colors = ButtonDefaults.buttonColors(
                                containerColor = if (isScanningBle) SmartHomeColors.Danger else SmartHomeColors.Accent
                            ),
                            contentPadding = PaddingValues(horizontal = 14.dp, vertical = 6.dp)
                        ) {
                            Row(
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(6.dp)
                            ) {
                                if (isScanningBle) {
                                    RadarPulseIcon(Modifier.size(14.dp), Color.White)
                                }
                                Text(
                                    if (isScanningBle) tr("Dừng quét", "Stop Scan") else tr("🔍 Quét BLE", "🔍 Scan BLE"),
                                    fontSize = 11.sp,
                                    fontWeight = FontWeight.Bold,
                                    color = if (isScanningBle) Color.White else SmartHomeColors.Background
                                )
                            }
                        }
                    }

                    // Discovered Node List
                    Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        bleNodes.forEach { node ->
                            DiscoveredNodeRow(node = node, onConnect = {
                                onProvisionBleNode?.invoke(node.mac)
                                Toast.makeText(context, "${tr("Đang kết nối với ", "Connecting to ")}${node.name}", Toast.LENGTH_SHORT).show()
                            })
                        }
                    }
                }
            }
        }

        // Section 4: Language Selection & AOSP System Synchronization
        item {
            SettingsSectionCard(
                title = tr("NGÔN NGỮ & ĐỒNG BỘ HỆ THỐNG AOSP", "LANGUAGE & AOSP SYSTEM SYNC"),
                subtitle = tr("Tự động đồng bộ theo ngôn ngữ hệ điều hành AOSP hoặc chọn thủ công", "Auto-sync with AOSP system locale or override manually")
            ) {
                Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                    AppLanguage.entries.forEach { lang ->
                        val isSelected = LanguageManager.currentLanguageMode == lang
                        Row(
                            Modifier
                                .fillMaxWidth()
                                .clip(RoundedCornerShape(14.dp))
                                .background(if (isSelected) SmartHomeColors.AccentSoft else SmartHomeColors.CardAlt)
                                .border(
                                    1.dp,
                                    if (isSelected) SmartHomeColors.Accent else SmartHomeColors.Stroke,
                                    RoundedCornerShape(14.dp)
                                )
                                .clickable {
                                    LanguageManager.setLanguage(lang)
                                }
                                .padding(horizontal = 16.dp, vertical = 12.dp),
                            horizontalArrangement = Arrangement.SpaceBetween,
                            verticalAlignment = Alignment.CenterVertically
                        ) {
                            Column {
                                Text(
                                    tr(lang.displayNameVi, lang.displayNameEn),
                                    color = SmartHomeColors.TextPrimary,
                                    fontSize = 13.sp,
                                    fontWeight = if (isSelected) FontWeight.Bold else FontWeight.Medium
                                )
                                if (lang == AppLanguage.AUTO) {
                                    Text(
                                        "${tr("Hiện tại đang nhận:", "Currently detected:")} ${LanguageManager.currentLocaleName}",
                                        color = SmartHomeColors.TextSecondary,
                                        fontSize = 11.sp
                                    )
                                }
                            }

                            RadioButton(
                                selected = isSelected,
                                onClick = { LanguageManager.setLanguage(lang) },
                                colors = RadioButtonDefaults.colors(
                                    selectedColor = SmartHomeColors.Accent,
                                    unselectedColor = SmartHomeColors.TextMuted
                                )
                            )
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun SettingsSectionCard(
    title: String,
    subtitle: String,
    content: @Composable ColumnScope.() -> Unit
) {
    Box(
        Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(22.dp))
            .background(SmartHomeColors.BackgroundSoft)
            .border(1.dp, SmartHomeColors.Stroke, RoundedCornerShape(22.dp))
            .padding(6.dp)
    ) {
        Box(
            Modifier
                .fillMaxWidth()
                .clip(RoundedCornerShape(18.dp))
                .background(SmartHomeColors.Card)
                .border(1.dp, SmartHomeColors.Stroke.copy(alpha = 0.6f), RoundedCornerShape(18.dp))
                .padding(18.dp)
        ) {
            Column(verticalArrangement = Arrangement.spacedBy(14.dp)) {
                Column(verticalArrangement = Arrangement.spacedBy(2.dp)) {
                    Text(
                        title,
                        color = SmartHomeColors.Accent,
                        fontSize = 11.sp,
                        fontWeight = FontWeight.Bold,
                        letterSpacing = 0.8.sp
                    )
                    Text(
                        subtitle,
                        color = SmartHomeColors.TextSecondary,
                        fontSize = 12.sp
                    )
                }
                content()
            }
        }
    }
}

data class BleDiscoveredNode(
    val address: String,
    val name: String,
    val mac: String,
    val rssi: Int,
    val status: String
)

@Composable
private fun DiscoveredNodeRow(
    node: BleDiscoveredNode,
    onConnect: () -> Unit
) {
    Row(
        Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(14.dp))
            .background(SmartHomeColors.CardAlt)
            .border(1.dp, SmartHomeColors.Stroke, RoundedCornerShape(14.dp))
            .padding(12.dp),
        horizontalArrangement = Arrangement.SpaceBetween,
        verticalAlignment = Alignment.CenterVertically
    ) {
        Row(
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(10.dp)
        ) {
            // Signal RSSI Bars
            RssiSignalBars(rssi = node.rssi, modifier = Modifier.size(24.dp))

            Column {
                Text(
                    node.name,
                    color = SmartHomeColors.TextPrimary,
                    fontSize = 12.sp,
                    fontWeight = FontWeight.Bold
                )
                Text(
                    "MAC: ${node.mac} · Addr: ${node.address} · RSSI: ${node.rssi} dBm",
                    color = SmartHomeColors.TextSecondary,
                    fontSize = 10.sp,
                    fontFamily = FontFamily.Monospace
                )
            }
        }

        Box(
            Modifier
                .clip(RoundedCornerShape(10.dp))
                .background(if (node.status.contains("Active")) SmartHomeColors.Success.copy(alpha = 0.15f) else SmartHomeColors.Accent.copy(alpha = 0.15f))
                .border(1.dp, if (node.status.contains("Active")) SmartHomeColors.Success.copy(alpha = 0.4f) else SmartHomeColors.Accent.copy(alpha = 0.4f), RoundedCornerShape(10.dp))
                .clickable(onClick = onConnect)
                .padding(horizontal = 10.dp, vertical = 5.dp)
        ) {
            Text(
                node.status,
                color = if (node.status.contains("Active")) SmartHomeColors.Success else SmartHomeColors.Accent,
                fontSize = 10.sp,
                fontWeight = FontWeight.Bold
            )
        }
    }
}

@Composable
private fun RssiSignalBars(rssi: Int, modifier: Modifier) {
    val level = when {
        rssi >= -60 -> 4
        rssi >= -75 -> 3
        rssi >= -85 -> 2
        else -> 1
    }

    val successColor = SmartHomeColors.Success
    Canvas(modifier) {
        val barWidth = size.width * 0.18f
        val gap = size.width * 0.08f
        val maxHeight = size.height

        for (i in 0 until 4) {
            val barHeight = maxHeight * ((i + 1) / 4f)
            val isFilled = (i + 1) <= level
            val x = i * (barWidth + gap)
            val y = maxHeight - barHeight

            drawRoundRect(
                color = if (isFilled) successColor else Color.White.copy(alpha = 0.2f),
                topLeft = Offset(x, y),
                size = Size(barWidth, barHeight),
                cornerRadius = androidx.compose.ui.geometry.CornerRadius(2.dp.toPx())
            )
        }
    }
}

@Composable
private fun RadarPulseIcon(modifier: Modifier, color: Color) {
    val infiniteTransition = rememberInfiniteTransition(label = "pulse")
    val angle by infiniteTransition.animateFloat(
        initialValue = 0f,
        targetValue = 360f,
        animationSpec = infiniteRepeatable(
            animation = tween(1200, easing = LinearEasing),
            repeatMode = RepeatMode.Restart
        ),
        label = "radar_angle"
    )

    Canvas(modifier.rotate(angle)) {
        drawCircle(
            color = color.copy(alpha = 0.3f),
            radius = size.minDimension / 2f,
            style = Stroke(width = 1.5.dp.toPx())
        )
        drawLine(
            color = color,
            start = Offset(size.width / 2f, size.height / 2f),
            end = Offset(size.width, size.height / 2f),
            strokeWidth = 2.dp.toPx(),
            cap = StrokeCap.Round
        )
    }
}
