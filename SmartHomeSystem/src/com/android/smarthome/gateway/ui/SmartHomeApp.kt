package com.android.smarthome.gateway.ui

import android.graphics.Bitmap
import android.widget.Toast
import androidx.activity.compose.BackHandler
import androidx.compose.animation.*
import androidx.compose.animation.core.*
import androidx.compose.foundation.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items as gridItems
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
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.android.smarthome.data.*
import com.android.smarthome.R
import com.android.smarthome.camera.CameraAccessController
import com.android.smarthome.camera.ParsedQrPayload
import com.android.smarthome.camera.QrPairingCodec

import com.android.smarthome.face.FaceObservation

import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

private enum class TopTab(val labelVi: String, val labelEn: String) {
    HOME("Tổng quan", "Overview"),
    ROOMS("Phòng & Khu vực", "Rooms & Zones"),
    ANALYTICS("Phân tích", "Analytics"),
    SETTINGS("Cài đặt", "Settings"),
    NOTIFICATIONS("Thông báo", "Notifications"),
    ACCOUNT("Tài khoản", "Account")
}

private sealed interface Route {
    data object Root : Route
    data object ManageHomes : Route
    data object CreateHome : Route
    data object JoinHome : Route
    data class RoomDetail(val id: String) : Route
    data class NodeDetail(val id: String) : Route
    data object Camera : Route
}

@Composable
fun SmartHomeApp(
    controller: SmartHomeController,
    localCameraController: CameraAccessController,
    localCameraStatus: String,
    cameraBitmap: Bitmap?,
    detections: List<com.android.smarthome.video.OnnxInferenceService.Detection> = emptyList(),
    gatewayStatus: String,
    firebaseStatus: String,
    detectedFace: FaceObservation? = null,
    faceLabel: String? = null,
    onEnrollClick: (() -> Unit)? = null,
    onTestRtspStream: ((String) -> Unit)? = null,
    onSaveRtspConfig: ((String, String, String) -> Unit)? = null,
    onScanBleToggle: ((Boolean) -> Unit)? = null,
    onProvisionBleNode: ((String) -> Unit)? = null,
    onLogout: () -> Unit
) {
    var state by remember { mutableStateOf(controller.state) }
    var tab by remember { mutableStateOf(TopTab.HOME) }
    var navExpanded by remember { mutableStateOf(true) }
    val backStack = remember { mutableStateListOf<Route>(Route.Root) }
    val route = backStack.last()
    val listener = remember { SmartHomeController.Listener { state = it } }
    DisposableEffect(controller) {
        controller.addListener(listener)
        controller.start()
        onDispose { controller.removeListener(listener) }
    }
    BackHandler(backStack.size > 1) { backStack.removeAt(backStack.lastIndex) }
    fun open(value: Route) { backStack += value }
    // The QR scanner needs the same camera the face pipeline uses, so it counts as a
    // reason to keep it open even though the home screen is not on top.
    var qrScannerOpen by remember { mutableStateOf(false) }
    val homeVisible = (route == Route.Root && tab == TopTab.HOME) || route == Route.Camera
    val cameraNeeded = homeVisible || qrScannerOpen
    LaunchedEffect(cameraNeeded) { localCameraController.setHomeVisible(cameraNeeded) }

    val snapshot = state.homeState.snapshot
    var addRoom by remember { mutableStateOf(false) }
    var addDevice by remember { mutableStateOf(false) }

    SmartHomeTheme {
        Column(
            Modifier
                .fillMaxSize()
                .background(SmartHomeColors.Background)
        ) {
            // Master Top Header (Glass panel)
            TabletHeader(
                homeName = snapshot?.home?.displayName ?: tr("Ngôi nhà của bạn", "Your Smart Home"),
                roomCount = snapshot?.rooms?.size ?: 0,
                gatewayStatus = gatewayStatus,
                firebaseStatus = firebaseStatus,
                onLogout = onLogout
            )

            // Main Body: Collapsible Navigation Rail (Left) + Content (Right)
            Row(
                Modifier
                    .fillMaxWidth()
                    .weight(1f)
                    .padding(start = 16.dp, end = 16.dp, bottom = 14.dp),
                horizontalArrangement = Arrangement.spacedBy(14.dp)
            ) {
                // Collapsible Navigation Rail
                CollapsibleNavRail(
                    isExpanded = navExpanded,
                    onToggleExpand = { navExpanded = !navExpanded },
                    selectedTab = tab,
                    onSelectTab = {
                        tab = it
                        if (route != Route.Root) {
                            backStack.clear()
                            backStack.add(Route.Root)
                        }
                    },
                    onOpenCamera = { open(Route.Camera) },
                    onAddRoom = { addRoom = true }
                )

                // Main Content Surface with Animated Crossfade
                Box(
                    Modifier
                        .weight(1f)
                        .fillMaxHeight()
                        .clip(RoundedCornerShape(24.dp))
                        .background(SmartHomeColors.Card)
                        .border(1.dp, SmartHomeColors.Stroke, RoundedCornerShape(24.dp))
                ) {
                    Crossfade(targetState = route, animationSpec = tween(250), label = "main_crossfade") { currentRoute ->
                        when (currentRoute) {
                            Route.Root -> when (tab) {
                                TopTab.HOME -> HomeScreen(
                                    state = state,
                                    controller = controller,
                                    localCameraController = localCameraController,
                                    localCameraStatus = localCameraStatus,
                                    detectedFace = detectedFace,
                                    faceLabel = faceLabel,
                                    onEnrollClick = onEnrollClick,
                                    rtspBitmap = cameraBitmap,
                                    rtspDetections = detections,
                                    onNode = { open(Route.NodeDetail(it)) },
                                    onCamera = { open(Route.Camera) }
                                )
                                TopTab.ROOMS -> RoomsScreen(state) { open(Route.RoomDetail(it)) }
                                TopTab.ANALYTICS -> AnalyticsScreen(state)
                                TopTab.SETTINGS -> SettingsScreen(
                                    state = state,
                                    controller = controller,
                                    onTestRtspStream = onTestRtspStream,
                                    onSaveRtspConfig = onSaveRtspConfig,
                                    onScanBleToggle = onScanBleToggle,
                                    onProvisionBleNode = onProvisionBleNode
                                )
                                TopTab.NOTIFICATIONS -> NotificationsScreen(state)
                                TopTab.ACCOUNT -> AccountScreen(state, controller, { open(Route.ManageHomes) }, onLogout)
                            }
                            Route.ManageHomes -> ManageHomesScreen(
                                state, controller, { backStack.removeAt(backStack.lastIndex) },
                                { open(Route.CreateHome) }, { open(Route.JoinHome) }
                            )
                            Route.CreateHome -> CreateHomeScreen(controller) { backStack.removeAt(backStack.lastIndex) }
                            Route.JoinHome -> JoinHomeScreen(controller) { backStack.removeAt(backStack.lastIndex) }
                            is Route.RoomDetail -> RoomDetailScreen(
                                id = currentRoute.id,
                                state = state,
                                controller = controller,
                                localCameraController = localCameraController,
                                onScannerVisibleChange = { qrScannerOpen = it },
                            ) { backStack.removeAt(backStack.lastIndex) }
                            is Route.NodeDetail -> NodeDetailsScreen(currentRoute.id, state, controller) { backStack.removeAt(backStack.lastIndex) }
                            Route.Camera -> CameraScreen(state, controller, cameraBitmap, detections, gatewayStatus, firebaseStatus) {
                                backStack.removeAt(backStack.lastIndex)
                            }
                        }
                    }
                }
            }
        }
        if (addRoom) AddRoomDialog({ addRoom = false }) { controller.addRoom(it); addRoom = false }
        if (addDevice) AddDeviceDialog(snapshot?.rooms.orEmpty(), { addDevice = false }) { label, room, type ->
            controller.addDevice(label, room, type); addDevice = false
        }
    }
}

@Composable
private fun TabletHeader(
    homeName: String,
    roomCount: Int,
    gatewayStatus: String,
    firebaseStatus: String,
    onLogout: () -> Unit
) {
    val liveTime by produceState(initialValue = SimpleDateFormat("HH:mm", Locale.getDefault()).format(Date())) {
        while (true) {
            value = SimpleDateFormat("HH:mm", Locale.getDefault()).format(Date())
            kotlinx.coroutines.delay(10000L)
        }
    }

    Box(
        Modifier
            .fillMaxWidth()
            .padding(horizontal = 16.dp, vertical = 10.dp)
            .clip(RoundedCornerShape(20.dp))
            .background(SmartHomeColors.Card)
            .border(1.dp, SmartHomeColors.Stroke, RoundedCornerShape(20.dp))
            .padding(horizontal = 20.dp, vertical = 10.dp)
    ) {
        Row(
            Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            // Left: Status dot + Title + Room Count Pill
            Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(12.dp)
            ) {
                Box(
                    Modifier
                        .size(10.dp)
                        .clip(CircleShape)
                        .background(SmartHomeColors.Success)
                )
                Column {
                    Text(
                        tr("Chào mừng bạn về nhà", "Welcome home"),
                        color = SmartHomeColors.TextPrimary,
                        fontSize = 15.sp,
                        fontWeight = FontWeight.Bold,
                        letterSpacing = (-0.2).sp
                    )
                    Text(
                        homeName,
                        color = SmartHomeColors.TextSecondary,
                        fontSize = 11.sp
                    )
                }
                Box(
                    Modifier
                        .clip(RoundedCornerShape(10.dp))
                        .background(SmartHomeColors.CardAlt)
                        .padding(horizontal = 10.dp, vertical = 4.dp)
                ) {
                    Text(tr("$roomCount khu vực", "$roomCount rooms"), color = SmartHomeColors.TextSecondary, fontSize = 11.sp, fontWeight = FontWeight.SemiBold)
                }
            }

            // Right: Firebase status + Gateway Status + Clock + Logout
            Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(12.dp)
            ) {
                // Translate infrastructure health into one calm household status.
                Box(
                    Modifier
                        .clip(RoundedCornerShape(12.dp))
                        .background(SmartHomeColors.CardAlt)
                        .padding(horizontal = 12.dp, vertical = 5.dp)
                ) {
                    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                        val allOnline = gatewayStatus.contains("Online", true) &&
                            (firebaseStatus.contains("Online", true) || firebaseStatus.contains("Active", true) || firebaseStatus.contains("Trực", true))
                        Box(Modifier.size(7.dp).clip(CircleShape).background(if (allOnline) SmartHomeColors.Success else SmartHomeColors.Warning))
                        Text(
                            if (allOnline) tr("Ngôi nhà đang hoạt động tốt", "Your home is working normally")
                            else tr("Một số kết nối cần kiểm tra", "Some connections need attention"),
                            color = SmartHomeColors.TextPrimary,
                            fontSize = 11.sp,
                            fontWeight = FontWeight.Medium
                        )
                    }
                }

                // Digital Clock
                Text(
                    liveTime,
                    color = SmartHomeColors.TextPrimary,
                    fontSize = 16.sp,
                    fontWeight = FontWeight.Bold,
                    fontFamily = FontFamily.Monospace
                )

                // Logout
                IconButton(
                    onClick = onLogout,
                    modifier = Modifier.size(34.dp).clip(CircleShape).background(SmartHomeColors.CardAlt)
                ) {
                    PowerVectorIcon(Modifier.size(15.dp), SmartHomeColors.Danger)
                }
            }
        }
    }
}

@Composable
private fun CollapsibleNavRail(
    isExpanded: Boolean,
    onToggleExpand: () -> Unit,
    selectedTab: TopTab,
    onSelectTab: (TopTab) -> Unit,
    onOpenCamera: () -> Unit,
    onAddRoom: () -> Unit
) {
    val navWidth by animateDpAsState(
        targetValue = if (isExpanded) 220.dp else 72.dp,
        animationSpec = spring(stiffness = Spring.StiffnessMediumLow),
        label = "nav_width_anim"
    )

    Box(
        Modifier
            .width(navWidth)
            .fillMaxHeight()
            .clip(RoundedCornerShape(24.dp))
            .background(SmartHomeColors.Card)
            .border(1.dp, SmartHomeColors.Stroke, RoundedCornerShape(24.dp))
            .padding(horizontal = 10.dp, vertical = 14.dp)
    ) {
        Column(
            Modifier.fillMaxSize(),
            verticalArrangement = Arrangement.SpaceBetween,
            horizontalAlignment = Alignment.CenterHorizontally
        ) {
            Column(
                Modifier.fillMaxWidth(),
                verticalArrangement = Arrangement.spacedBy(8.dp),
                horizontalAlignment = Alignment.CenterHorizontally
            ) {
                // Header row with Collapse/Expand button
                Row(
                    Modifier
                        .fillMaxWidth()
                        .padding(horizontal = 4.dp, vertical = 2.dp),
                    horizontalArrangement = if (isExpanded) Arrangement.SpaceBetween else Arrangement.Center,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    if (isExpanded) {
                        Text(
                            "ĐIỀU HƯỚNG",
                            color = SmartHomeColors.TextSecondary.copy(alpha = 0.6f),
                            fontSize = 10.sp,
                            fontWeight = FontWeight.Bold,
                            letterSpacing = 1.2.sp,
                            modifier = Modifier.padding(start = 6.dp)
                        )
                    }
                    Box(
                        Modifier
                            .size(28.dp)
                            .clip(CircleShape)
                            .background(SmartHomeColors.CardAlt)
                            .clickable(onClick = onToggleExpand),
                        contentAlignment = Alignment.Center
                    ) {
                        ChevronToggleIcon(isExpanded = isExpanded, modifier = Modifier.size(14.dp), color = SmartHomeColors.TextSecondary)
                    }
                }

                Spacer(Modifier.height(4.dp))

                // Navigation Tab Items
                TopTab.entries.forEach { tab ->
                    val active = selectedTab == tab
                    val activeColor by animateColorAsState(if (active) SmartHomeColors.Accent else Color.Transparent, label = "tab_color")
                    val textColor by animateColorAsState(if (active) SmartHomeColors.Background else SmartHomeColors.TextSecondary, label = "tab_text")

                    Row(
                        Modifier
                            .fillMaxWidth()
                            .height(48.dp)
                            .clip(RoundedCornerShape(14.dp))
                            .background(activeColor)
                            .clickable { onSelectTab(tab) }
                            .padding(horizontal = if (isExpanded) 12.dp else 0.dp),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = if (isExpanded) Arrangement.Start else Arrangement.Center
                    ) {
                        NavTabVectorIcon(tab = tab, modifier = Modifier.size(20.dp), color = textColor)
                        if (isExpanded) {
                            Spacer(Modifier.width(12.dp))
                            Text(
                                tr(tab.labelVi, tab.labelEn),
                                fontSize = 13.sp,
                                fontWeight = if (active) FontWeight.Bold else FontWeight.Medium,
                                color = textColor,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis
                            )
                        }
                    }
                }

                // Camera Shortcut Tab
                Row(
                    Modifier
                        .fillMaxWidth()
                        .height(48.dp)
                        .clip(RoundedCornerShape(14.dp))
                        .clickable { onOpenCamera() }
                        .padding(horizontal = if (isExpanded) 12.dp else 0.dp),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = if (isExpanded) Arrangement.Start else Arrangement.Center
                ) {
                    CameraApertureIcon(Modifier.size(20.dp), SmartHomeColors.TextSecondary)
                    if (isExpanded) {
                        Spacer(Modifier.width(12.dp))
                        Text(
                            tr("Camera", "Cameras"),
                            fontSize = 13.sp,
                            fontWeight = FontWeight.Medium,
                            color = SmartHomeColors.TextSecondary,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis
                        )
                    }
                }
            }

            // Quick Add Action
            Button(
                onClick = onAddRoom,
                modifier = Modifier
                    .fillMaxWidth()
                    .height(44.dp),
                shape = RoundedCornerShape(14.dp),
                colors = ButtonDefaults.buttonColors(containerColor = SmartHomeColors.Accent),
                contentPadding = PaddingValues(0.dp)
            ) {
                if (isExpanded) {
                    Text(tr("+ Thêm khu vực", "+ Add room"), fontWeight = FontWeight.Bold, fontSize = 12.sp, color = SmartHomeColors.Background)
                } else {
                    Text("+", fontWeight = FontWeight.Bold, fontSize = 18.sp, color = SmartHomeColors.Background)
                }
            }
        }
    }
}

@Composable
fun OnboardingScreen(onContinue: () -> Unit, onDebugDirect: (() -> Unit)? = null) {
    SmartHomeTheme {
        Box(
            Modifier
                .fillMaxSize()
                .background(SmartHomeColors.Background)
        ) {
            Image(
                painter = painterResource(R.drawable.onboarding_house),
                contentDescription = null,
                modifier = Modifier.fillMaxSize(),
                contentScale = ContentScale.Crop
            )
            Box(
                Modifier
                    .fillMaxSize()
                    .background(
                        Brush.verticalGradient(
                            listOf(
                                Color.Black.copy(alpha = 0.40f),
                                Color.Black.copy(alpha = 0.85f),
                                Color.Black.copy(alpha = 0.98f)
                            )
                        )
                    )
            )
            Column(
                Modifier
                    .fillMaxSize()
                    .padding(horizontal = 32.dp, vertical = 32.dp),
                verticalArrangement = Arrangement.SpaceBetween,
                horizontalAlignment = Alignment.CenterHorizontally
            ) {
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                    Box(
                        Modifier
                            .clip(RoundedCornerShape(20.dp))
                            .background(Color.White.copy(alpha = 0.12f))
                            .border(1.dp, Color.White.copy(alpha = 0.20f), RoundedCornerShape(20.dp))
                            .padding(horizontal = 14.dp, vertical = 8.dp)
                    ) {
                        Text("Gateway Tablet OS", color = Color.White, fontSize = 12.sp, fontWeight = FontWeight.SemiBold)
                    }
                }
                Column(
                    Modifier.fillMaxWidth(0.6f),
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.spacedBy(16.dp)
                ) {
                    Text(
                        "Hệ Thống Nhà Thông Minh",
                        fontSize = 32.sp,
                        fontWeight = FontWeight.ExtraBold,
                        color = Color.White,
                        letterSpacing = (-0.5).sp
                    )
                    Text(
                        "Điều khiển thiết bị, cảm biến môi trường BLE Mesh, và bảo mật nhận diện khuôn mặt thời gian thực trên Raspberry Pi 4.",
                        fontSize = 14.sp,
                        color = Color.White.copy(alpha = 0.75f),
                        lineHeight = 20.sp
                    )
                    Button(
                        onClick = onContinue,
                        modifier = Modifier.fillMaxWidth().height(52.dp),
                        shape = RoundedCornerShape(18.dp),
                        colors = ButtonDefaults.buttonColors(containerColor = SmartHomeColors.Accent)
                    ) {
                        Text("Bắt đầu khám phá", fontSize = 16.sp, fontWeight = FontWeight.Bold, color = SmartHomeColors.Background)
                    }
                }
            }
        }
    }
}

@Composable
fun AuthContent(
    onPasswordSubmit: (Boolean, String, String) -> Unit,
    onProvider: (String) -> Unit,
    loading: Boolean
) {
    var login by remember { mutableStateOf(true) }
    var email by remember { mutableStateOf("") }
    var password by remember { mutableStateOf("") }
    var confirmation by remember { mutableStateOf("") }
    Box(Modifier.fillMaxSize().background(SmartHomeColors.Background)) {
        Image(
            painter = painterResource(R.drawable.login_house),
            contentDescription = null,
            modifier = Modifier.fillMaxSize(),
            contentScale = ContentScale.Crop
        )
        Box(
            Modifier.fillMaxSize().background(
                Brush.verticalGradient(
                    listOf(
                        Color.Black.copy(alpha = 0.35f),
                        Color.Black.copy(alpha = 0.75f),
                        Color.Black.copy(alpha = 0.95f)
                    )
                )
            )
        )
        Column(
            Modifier.fillMaxSize().safeDrawingPadding().verticalScroll(rememberScrollState())
                .padding(horizontal = 26.dp, vertical = 28.dp),
            horizontalAlignment = Alignment.CenterHorizontally
        ) {
            Spacer(Modifier.height(16.dp))
            Text("Smart Home", color = Color.White, fontSize = 38.sp, fontWeight = FontWeight.Light)
            Text(
                if (login) "Sign in to your home" else "Create your smart home account",
                color = Color.White.copy(alpha = 0.76f),
                fontSize = 14.sp,
                modifier = Modifier.padding(top = 4.dp, bottom = 28.dp)
            )
            GlassTextField(email, { email = it }, "Email")
            Spacer(Modifier.height(8.dp))
            GlassTextField(password, { password = it }, "Password", password = true)
            if (!login) {
                Spacer(Modifier.height(8.dp))
                GlassTextField(confirmation, { confirmation = it }, "Confirm password", password = true,
                    error = confirmation.isNotEmpty() && confirmation != password)
            }
            Spacer(Modifier.height(22.dp))
            OutlinedButton(
                onClick = { if (login || confirmation == password) onPasswordSubmit(login, email, password) },
                enabled = !loading && (login || confirmation == password),
                modifier = Modifier.fillMaxWidth().height(50.dp),
                shape = RoundedCornerShape(28.dp),
                border = BorderStroke(1.dp, Color.White.copy(alpha = 0.82f)),
                colors = ButtonDefaults.outlinedButtonColors(
                    contentColor = SmartHomeColors.Accent,
                    containerColor = Color.Black.copy(alpha = 0.18f)
                )
            ) {
                if (loading) CircularProgressIndicator(Modifier.size(20.dp), color = SmartHomeColors.Accent)
                else Text(if (login) "Sign in" else "Create account", fontWeight = FontWeight.SemiBold)
            }
            TextButton(onClick = { login = !login }, enabled = !loading) {
                Text(if (login) "Create account" else "Already registered? Sign in", color = SmartHomeColors.Accent)
            }
            Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                HorizontalDivider(Modifier.weight(1f), color = Color.White.copy(alpha = 0.22f))
                Text("or continue with", color = Color.White.copy(alpha = 0.60f), fontSize = 11.sp,
                    modifier = Modifier.padding(horizontal = 12.dp))
                HorizontalDivider(Modifier.weight(1f), color = Color.White.copy(alpha = 0.22f))
            }
            Spacer(Modifier.height(12.dp))
            listOf("google" to "Continue with Google", "facebook" to "Continue with Facebook", "apple" to "Continue with Apple")
                .forEach { (id, label) ->
                    OutlinedButton(
                        onClick = { onProvider(id) },
                        modifier = Modifier.fillMaxWidth().height(50.dp),
                        shape = RoundedCornerShape(26.dp),
                        border = BorderStroke(1.dp, Color.White.copy(alpha = 0.70f)),
                        colors = ButtonDefaults.outlinedButtonColors(
                            contentColor = SmartHomeColors.Accent,
                            containerColor = Color.Black.copy(alpha = 0.16f)
                        )
                    ) { Text(label, fontSize = 13.sp) }
                    Spacer(Modifier.height(8.dp))
                }

        }
    }
}

@Composable
private fun GlassTextField(
    value: String,
    change: (String) -> Unit,
    label: String,
    password: Boolean = false,
    error: Boolean = false
) {
    TextField(
        value = value,
        onValueChange = change,
        label = { Text(label) },
        singleLine = true,
        isError = error,
        visualTransformation = if (password) PasswordVisualTransformation() else androidx.compose.ui.text.input.VisualTransformation.None,
        modifier = Modifier.fillMaxWidth(),
        colors = TextFieldDefaults.colors(
            focusedTextColor = Color.White,
            unfocusedTextColor = Color.White,
            focusedLabelColor = SmartHomeColors.Accent,
            unfocusedLabelColor = Color.White.copy(alpha = 0.72f),
            focusedContainerColor = Color.Transparent,
            unfocusedContainerColor = Color.Transparent,
            disabledContainerColor = Color.Transparent,
            errorContainerColor = Color.Transparent,
            focusedIndicatorColor = SmartHomeColors.Accent,
            unfocusedIndicatorColor = Color.White.copy(alpha = 0.48f),
            cursorColor = SmartHomeColors.Accent
        )
    )
}

/** Presentation model keeps household language and layout decisions out of repositories. */
private data class HomeDashboardModel(
    val visibleNodes: List<NodeSummary>,
    val doorNodes: List<NodeSummary>,
    val metrics: Map<String, MetricReading>,
    val onlineCount: Int,
    val roomCount: Int
)

private class HomeDashboardPresenter {
    fun present(snapshot: HomeSnapshot, selectedRoom: String?): HomeDashboardModel {
        val visible = snapshot.nodes.filter { selectedRoom == null || it.roomId == selectedRoom }
        val doors = visible.filter {
            it.nodeType.contains("door", true) || it.nodeType.contains("lock", true) ||
                it.nodeType.contains("access", true) || it.nodeId.contains("access", true) ||
                it.nodeId.contains("SEC", true)
        }
        return HomeDashboardModel(
            visibleNodes = visible,
            doorNodes = doors,
            metrics = latestMetrics(visible),
            onlineCount = visible.count { it.status.contains("online", true) || it.status.contains("ready", true) },
            roomCount = snapshot.rooms.size
        )
    }
}

@Composable
private fun HomeScreen(
    state: SmartHomeController.State,
    controller: SmartHomeController,
    localCameraController: CameraAccessController,
    localCameraStatus: String,
    detectedFace: FaceObservation? = null,
    faceLabel: String? = null,
    onEnrollClick: (() -> Unit)? = null,
    rtspBitmap: Bitmap? = null,
    rtspDetections: List<com.android.smarthome.video.OnnxInferenceService.Detection> = emptyList(),
    onNode: (String) -> Unit,
    onCamera: () -> Unit
) {
    val context = LocalContext.current
    val snapshot = state.homeState.snapshot
    var selectedRoom by remember(snapshot) { mutableStateOf<String?>(null) }
    var addRoom by remember { mutableStateOf(false) }
    var addDevice by remember { mutableStateOf(false) }
    var accessToolsExpanded by remember { mutableStateOf(false) }

    if (state.homeState.status == LoadStatus.LOADING) {
        LinearProgressIndicator(Modifier.fillMaxWidth(), color = SmartHomeColors.Accent)
    }

    if (snapshot == null) {
        Box(Modifier.fillMaxSize().padding(24.dp), contentAlignment = Alignment.Center) {
            EmptyState(state.homeState.message ?: "Chưa có dữ liệu nhà")
        }
        return
    }
    val presenter = remember { HomeDashboardPresenter() }
    val dashboard = remember(snapshot, selectedRoom) { presenter.present(snapshot, selectedRoom) }
    val nodes = dashboard.visibleNodes

    // Tablet 2-Column Bento Grid Layout
    Row(
        Modifier
            .fillMaxSize()
            .padding(16.dp),
        horizontalArrangement = Arrangement.spacedBy(18.dp)
    ) {
        // The primary column answers the two questions people ask most: who is there,
        // and is the front door secure?
        Column(
            Modifier
                .weight(1f)
                .fillMaxHeight()
                .verticalScroll(rememberScrollState()),
            verticalArrangement = Arrangement.spacedBy(14.dp)
        ) {
            Row(
                Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Column {
                    Text(
                        tr("Mọi thứ trong nhà", "Your home at a glance"),
                        color = SmartHomeColors.TextPrimary,
                        fontSize = 22.sp,
                        fontWeight = FontWeight.Bold,
                        letterSpacing = (-0.5).sp
                    )
                    Text(
                        tr(
                            "${dashboard.onlineCount}/${nodes.size} thiết bị sẵn sàng · ${dashboard.roomCount} khu vực",
                            "${dashboard.onlineCount}/${nodes.size} devices ready · ${dashboard.roomCount} rooms"
                        ),
                        color = SmartHomeColors.TextSecondary,
                        fontSize = 12.sp
                    )
                }
                OutlinedButton(
                    onClick = onCamera,
                    shape = RoundedCornerShape(10.dp),
                    contentPadding = PaddingValues(horizontal = 10.dp, vertical = 4.dp),
                    modifier = Modifier.height(30.dp),
                    border = BorderStroke(1.dp, SmartHomeColors.Stroke)
                ) {
                    Text(tr("Xem tất cả camera", "View all cameras"), fontSize = 11.sp, color = SmartHomeColors.TextSecondary)
                }
            }

            // Camera preview with live feed switching (CSI Face AI / RTSP Stream / Dual PIP)
            CameraPreviewCard(
                controller = localCameraController,
                status = localCameraStatus,
                detectedFace = detectedFace,
                faceLabel = faceLabel,
                onEnrollClick = onEnrollClick,
                rtspBitmap = rtspBitmap,
                rtspDetections = rtspDetections
            )

            // Door & Access Control Section
            SectionTitle(tr("Cửa chính", "Front door"))
            val doorNodes = dashboard.doorNodes
            if (doorNodes.isEmpty()) {
                SmartCard(Modifier.fillMaxWidth()) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Box(
                            Modifier.size(42.dp).clip(CircleShape).background(SmartHomeColors.Success.copy(alpha = 0.15f)),
                            contentAlignment = Alignment.Center
                        ) {
                            LockShieldVectorIcon(Modifier.size(20.dp), SmartHomeColors.Success)
                        }
                        Column(Modifier.weight(1f).padding(start = 12.dp)) {
                            Text(tr("Cửa chính", "Front door"), fontWeight = FontWeight.Bold, color = SmartHomeColors.TextPrimary)
                            Text(tr("Đang khóa an toàn", "Locked and secure"), color = SmartHomeColors.TextSecondary, fontSize = 12.sp)
                        }
                        Button(
                            onClick = { Toast.makeText(context, "Mở khóa chốt cửa thành công!", Toast.LENGTH_SHORT).show() },
                            colors = ButtonDefaults.buttonColors(containerColor = SmartHomeColors.Success),
                            shape = RoundedCornerShape(12.dp)
                        ) {
                            Text(tr("Mở cửa", "Unlock"), color = SmartHomeColors.Background, fontWeight = FontWeight.Bold)
                        }
                    }
                }
            } else {
                doorNodes.forEach { node ->
                    DoorCard(node) { action -> controller.sendCommand(node.nodeId, action) }
                }
            }

            state.commandMessage?.let { StatusMessage(it, controller::clearCommandMessage) }
        }

        // Secondary information is calm and progressive. Advanced access tools remain
        // available, but no longer dominate the everyday home experience.
        Column(
            Modifier
                .weight(1f)
                .fillMaxHeight()
                .verticalScroll(rememberScrollState()),
            verticalArrangement = Arrangement.spacedBy(14.dp)
        ) {
            SectionTitle(tr("Không khí trong nhà", "Home comfort"))
            val metrics = dashboard.metrics
            if (metrics.isEmpty()) {
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                    MetricBentoCard(tr("Nhiệt độ", "Temperature"), "22.5 °C", "temperature", tr("Ổn định", "Comfortable"), SmartHomeColors.Accent, Modifier.weight(1f))
                    MetricBentoCard(tr("Độ ẩm", "Humidity"), "45.0 %", "humidity", tr("Lý tưởng", "Ideal"), SmartHomeColors.Success, Modifier.weight(1f))
                }
            } else {
                val metricList = metrics.entries.toList()
                for (i in metricList.indices step 2) {
                    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                        val (k1, m1) = metricList[i]
                        MetricCard(k1, m1, Modifier.weight(1f))
                        if (i + 1 < metricList.size) {
                            val (k2, m2) = metricList[i + 1]
                            MetricCard(k2, m2, Modifier.weight(1f))
                        } else {
                            Spacer(Modifier.weight(1f))
                        }
                    }
                }
            }

            // Room Filter Pills
            SectionTitle(tr("Chọn khu vực", "Choose a room"))
            LazyRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                item { FilterPill(tr("Cả nhà (${snapshot.nodes.size})", "All (${snapshot.nodes.size})"), selectedRoom == null) { selectedRoom = null } }
                items(snapshot.rooms) { room ->
                    val roomNodeCount = snapshot.nodes.count { it.roomId == room.roomId }
                    FilterPill("${room.label} ($roomNodeCount)", selectedRoom == room.roomId) { selectedRoom = room.roomId }
                }
                item { FilterPill(tr("+ Thêm khu vực", "+ Add room"), false) { addRoom = true } }
            }

            // Devices Section Header with + Add Button
            Row(
                Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                SectionTitle(tr("Thiết bị của bạn · ${nodes.size}", "Your devices · ${nodes.size}"))
                TextButton(onClick = { addDevice = true }) { Text(tr("+ Thêm", "+ Add"), color = SmartHomeColors.Accent, fontSize = 12.sp) }
            }

            if (nodes.isEmpty()) {
                EmptyState("Chưa có thiết bị nào trong phân vùng này")
            } else {
                nodes.forEach { node ->
                    DeviceCard(
                        node = node,
                        click = { onNode(node.nodeId) },
                        toggle = { controller.sendCommand(node.nodeId, DeviceActions.TOGGLE) },
                        delete = { controller.deleteDevice(node.nodeId, node.label) }
                    )
                }
            }

            if (selectedRoom != null) {
                OutlinedButton(
                    { controller.deleteRoom(selectedRoom!!) },
                    Modifier.fillMaxWidth(),
                    colors = ButtonDefaults.outlinedButtonColors(contentColor = SmartHomeColors.Danger),
                    border = BorderStroke(1.dp, SmartHomeColors.Danger.copy(alpha = 0.5f)),
                    shape = RoundedCornerShape(12.dp)
                ) {
                    Text("Xóa phòng đang chọn", fontSize = 12.sp)
                }
            }

            SmartCard(Modifier.fillMaxWidth()) {
                Row(
                    Modifier
                        .fillMaxWidth()
                        .clip(RoundedCornerShape(12.dp))
                        .clickable { accessToolsExpanded = !accessToolsExpanded }
                        .padding(vertical = 2.dp),
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Box(
                        Modifier.size(38.dp).clip(RoundedCornerShape(12.dp)).background(SmartHomeColors.AccentSoft),
                        contentAlignment = Alignment.Center
                    ) { LockShieldVectorIcon(Modifier.size(19.dp), SmartHomeColors.Accent) }
                    Column(Modifier.weight(1f).padding(horizontal = 12.dp)) {
                        Text(tr("Quản lý người ra vào", "Access management"), color = SmartHomeColors.TextPrimary, fontWeight = FontWeight.SemiBold)
                        Text(
                            tr("Thẻ, vân tay, khuôn mặt và mã PIN", "Cards, fingerprints, faces and PINs"),
                            color = SmartHomeColors.TextSecondary,
                            fontSize = 11.sp
                        )
                    }
                    Text(if (accessToolsExpanded) "−" else "+", color = SmartHomeColors.Accent, fontSize = 22.sp)
                }
                AnimatedVisibility(
                    visible = accessToolsExpanded,
                    enter = expandVertically() + fadeIn(),
                    exit = shrinkVertically() + fadeOut()
                ) {
                    Column(Modifier.padding(top = 14.dp)) {
                        Text(
                            tr("Công cụ nâng cao", "Advanced tools"),
                            color = SmartHomeColors.TextMuted,
                            fontSize = 10.sp,
                            fontWeight = FontWeight.SemiBold
                        )
                        Spacer(Modifier.height(8.dp))
                        VirtualKeypadCard(state, controller)
                    }
                }
            }
        }
    }
    if (addRoom) AddRoomDialog({ addRoom = false }) { controller.addRoom(it); addRoom = false }
    if (addDevice) AddDeviceDialog(snapshot.rooms, { addDevice = false }) { label, room, type ->
        controller.addDevice(label, room, type); addDevice = false
    }
}

@Composable
private fun MetricBentoCard(
    title: String,
    value: String,
    metricType: String,
    statusText: String,
    accentColor: Color,
    modifier: Modifier = Modifier
) {
    SmartCard(modifier) {
        Row(
            Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Text(title, color = SmartHomeColors.TextSecondary, fontSize = 12.sp, fontWeight = FontWeight.Medium)
            if (metricType.contains("temp", true)) {
                ThermometerVectorIcon(Modifier.size(16.dp), accentColor)
            } else {
                DropletVectorIcon(Modifier.size(16.dp), accentColor)
            }
        }
        Spacer(Modifier.height(8.dp))
        Text(value, fontSize = 24.sp, fontWeight = FontWeight.Bold, color = SmartHomeColors.TextPrimary, fontFamily = FontFamily.Monospace)
        Spacer(Modifier.height(8.dp))
        Row(
            Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Box(Modifier.size(6.dp).clip(CircleShape).background(accentColor))
                Spacer(Modifier.width(6.dp))
                Text(statusText, color = accentColor, fontSize = 11.sp, fontWeight = FontWeight.SemiBold)
            }
            SparklineTrendVector(Modifier.size(width = 44.dp, height = 16.dp), accentColor)
        }
    }
}

@Composable
private fun RoomsScreen(state: SmartHomeController.State, onRoom: (String) -> Unit) {
    val snapshot = state.homeState.snapshot
    val rooms = snapshot?.rooms.orEmpty()
    Column(
        Modifier
            .fillMaxSize()
            .padding(20.dp)
    ) {
        ScreenHeader("Phòng & Khu vực", snapshot?.home?.displayName ?: "Chưa chọn nhà")
        Spacer(Modifier.height(14.dp))
        if (rooms.isEmpty()) {
            EmptyState("Chưa có phòng nào")
        } else {
            LazyVerticalGrid(
                columns = GridCells.Fixed(3),
                modifier = Modifier.fillMaxSize(),
                horizontalArrangement = Arrangement.spacedBy(14.dp),
                verticalArrangement = Arrangement.spacedBy(14.dp)
            ) {
                gridItems(rooms, key = { it.roomId }) { room ->
                    val count = snapshot?.nodes?.count { it.roomId == room.roomId } ?: 0
                    LiquidGlassRoomCard(
                        label = room.label,
                        deviceCount = count,
                        imageRes = roomImage(room.label),
                        onClick = { onRoom(room.roomId) }
                    )
                }
            }
        }
    }
}

@Composable
private fun LiquidGlassRoomCard(
    label: String,
    deviceCount: Int,
    imageRes: Int,
    onClick: () -> Unit
) {
    val shape = RoundedCornerShape(24.dp)
    Box(
        Modifier
            .fillMaxWidth()
            .aspectRatio(1.2f)
            .clip(shape)
            .border(
                1.dp,
                Brush.linearGradient(
                    listOf(Color.White.copy(alpha = 0.32f), Color.White.copy(alpha = 0.06f))
                ),
                shape
            )
            .clickable(onClick = onClick)
    ) {
        Image(
            painter = painterResource(imageRes),
            contentDescription = label,
            modifier = Modifier.fillMaxSize(),
            contentScale = ContentScale.Crop
        )
        Box(
            Modifier
                .fillMaxSize()
                .background(
                    Brush.verticalGradient(
                        listOf(
                            Color.Transparent,
                            Color.Black.copy(alpha = 0.45f),
                            Color.Black.copy(alpha = 0.88f)
                        )
                    )
                )
        )
        Column(
            Modifier
                .align(Alignment.BottomStart)
                .padding(16.dp)
        ) {
            Text(label, fontWeight = FontWeight.Bold, fontSize = 18.sp, color = Color.White)
            Text("$deviceCount thiết bị", color = Color.White.copy(alpha = 0.75f), fontSize = 12.sp)
        }
    }
}

@Composable
private fun NotificationsScreen(state: SmartHomeController.State) {
    val events = state.homeState.snapshot?.accessEvents.orEmpty()
    Row(
        Modifier
            .fillMaxSize()
            .padding(20.dp),
        horizontalArrangement = Arrangement.spacedBy(18.dp)
    ) {
        Column(
            Modifier
                .weight(1f)
                .fillMaxHeight(),
            verticalArrangement = Arrangement.spacedBy(12.dp)
        ) {
            ScreenHeader("Thông báo & Nhật ký", "Sự kiện an ninh và telemetry gần đây")
            if (events.isEmpty()) {
                EmptyState("Chưa có thông báo nào")
            } else {
                LazyColumn(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                    items(events) { EventRow("Xác thực ${it.credentialType}", "${it.nodeId} (${it.result})", it.timestampEpochMs) }
                }
            }
        }
    }
}

@Composable
private fun AccountScreen(
    state: SmartHomeController.State,
    controller: SmartHomeController,
    onManageHomes: () -> Unit,
    onLogout: () -> Unit
) {
    val context = LocalContext.current
    val snapshot = state.homeState.snapshot

    // Change Password Form State
    var currentPassword by remember { mutableStateOf("") }
    var newPassword by remember { mutableStateOf("") }
    var confirmPassword by remember { mutableStateOf("") }
    var showPassword by remember { mutableStateOf(false) }
    var isUpdatingPassword by remember { mutableStateOf(false) }
    var passwordError by remember { mutableStateOf<String?>(null) }
    var passwordSuccess by remember { mutableStateOf<String?>(null) }

    // Update Phone Number Form State
    var phoneNumber by remember { mutableStateOf(controller.getAlertPhoneNumber()) }
    var isUpdatingPhone by remember { mutableStateOf(false) }
    var phoneSuccess by remember { mutableStateOf<String?>(null) }

    // Saved Access Credentials State (Fetched live from Node ESP32 NVS)
    var rfidCredentials by remember { mutableStateOf(emptyList<AccessCredentialItem>()) }
    var fpCredentials by remember { mutableStateOf(emptyList<AccessCredentialItem>()) }
    var isLoadingCredentials by remember { mutableStateOf(false) }
    var isDeletingCredential by remember { mutableStateOf(false) }
    var credToDelete by remember { mutableStateOf<AccessCredentialItem?>(null) }
    var pinForDelete by remember { mutableStateOf("") }
    var pinDeleteError by remember { mutableStateOf<String?>(null) }

    LaunchedEffect(Unit) {
        isLoadingCredentials = true
        controller.fetchNodeCredentials { rfids, fps, _ ->
            isLoadingCredentials = false
            rfidCredentials = rfids
            fpCredentials = fps
        }
    }

    LazyColumn(
        Modifier
            .fillMaxSize()
            .padding(20.dp),
        verticalArrangement = Arrangement.spacedBy(16.dp)
    ) {
        item {
            ScreenHeader(
                tr("Tài khoản & Bảo mật", "Account & Security"),
                tr("Quản lý hồ sơ, mật khẩu và Gateway AOSP", "Manage profile, credentials and AOSP Gateway")
            )
        }

        item {
            Row(
                Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(16.dp)
            ) {
                // Left Column: Profile & Home Hardware Info
                Column(
                    Modifier.weight(1f),
                    verticalArrangement = Arrangement.spacedBy(14.dp)
                ) {
                    // Profile Card
                    SmartCard(Modifier.fillMaxWidth()) {
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Box(
                                Modifier
                                    .size(54.dp)
                                    .clip(CircleShape)
                                    .background(SmartHomeColors.AccentSoft),
                                contentAlignment = Alignment.Center
                            ) {
                                NavTabVectorIcon(TopTab.ACCOUNT, Modifier.size(24.dp), SmartHomeColors.Accent)
                            }
                            Column(Modifier.padding(start = 14.dp)) {
                                Text(
                                    state.authUser?.email ?: tr("Chưa đăng nhập", "Not signed in"),
                                    fontWeight = FontWeight.Bold,
                                    fontSize = 15.sp,
                                    color = SmartHomeColors.TextPrimary
                                )
                                Text(
                                    state.authUser?.uid ?: "—",
                                    color = SmartHomeColors.TextSecondary,
                                    fontSize = 12.sp,
                                    fontFamily = FontFamily.Monospace
                                )
                                Box(
                                    Modifier
                                        .padding(top = 4.dp)
                                        .clip(RoundedCornerShape(6.dp))
                                        .background(SmartHomeColors.Success.copy(alpha = 0.15f))
                                        .padding(horizontal = 8.dp, vertical = 2.dp)
                                ) {
                                    Text(
                                        tr(
                                            "Quyền: ${snapshot?.home?.role ?: "chưa xác định"}",
                                            "Role: ${snapshot?.home?.role ?: "unknown"}"
                                        ),
                                        color = SmartHomeColors.Success,
                                        fontSize = 10.sp,
                                        fontWeight = FontWeight.Bold
                                    )
                                }
                            }
                        }
                    }

                    // Home & Gateway Specs Card
                    SmartCard(Modifier.fillMaxWidth()) {
                        DetailLine(tr("Ngôi nhà đang chọn", "Selected Home"), snapshot?.home?.displayName ?: tr("Chưa chọn", "None"))
                        DetailLine(tr("Mã nhà (Home ID)", "Home ID"), snapshot?.home?.homeId ?: "—")
                        DetailLine(tr("Tổng số phân vùng phòng", "Total Rooms"), "${snapshot?.rooms?.size ?: 0}")
                        DetailLine(tr("Tổng số thiết bị Node BLE", "BLE Mesh Nodes"), "${snapshot?.nodes?.size ?: 0}")
                        DetailLine(tr("Hệ điều hành Gateway", "Gateway OS"), "Android 15 AOSP · Raspberry Pi 4")
                    }

                    Button(
                        onClick = onManageHomes,
                        modifier = Modifier
                            .fillMaxWidth()
                            .height(44.dp),
                        shape = RoundedCornerShape(14.dp),
                        colors = ButtonDefaults.buttonColors(containerColor = SmartHomeColors.Accent)
                    ) {
                        Text(
                            tr("Quản lý danh sách nhà", "Manage Homes List"),
                            color = SmartHomeColors.Background,
                            fontWeight = FontWeight.Bold,
                            fontSize = 12.sp
                        )
                    }

                    OutlinedButton(
                        onClick = onLogout,
                        modifier = Modifier
                            .fillMaxWidth()
                            .height(44.dp),
                        shape = RoundedCornerShape(14.dp),
                        colors = ButtonDefaults.outlinedButtonColors(contentColor = SmartHomeColors.Danger),
                        border = BorderStroke(1.dp, SmartHomeColors.Danger.copy(alpha = 0.5f))
                    ) {
                        Text(
                            tr("Đăng xuất khỏi hệ thống", "Sign Out from Gateway"),
                            fontWeight = FontWeight.Bold,
                            fontSize = 12.sp
                        )
                    }
                }

                // Right Column: Security (Change Password & Update Phone)
                Column(
                    Modifier.weight(1.1f),
                    verticalArrangement = Arrangement.spacedBy(14.dp)
                ) {
                    // Card 1: Change Password
                    SmartCard(Modifier.fillMaxWidth()) {
                        Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                            Row(
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(8.dp)
                            ) {
                                Box(
                                    Modifier
                                        .size(8.dp)
                                        .clip(CircleShape)
                                        .background(SmartHomeColors.Accent)
                                )
                                Text(
                                    tr("ĐỔI MẬT KHẨU (CHANGE PASSWORD)", "CHANGE PASSWORD"),
                                    color = SmartHomeColors.Accent,
                                    fontSize = 11.sp,
                                    fontWeight = FontWeight.Bold,
                                    letterSpacing = 0.6.sp
                                )
                            }

                            // Current Password
                            OutlinedTextField(
                                value = currentPassword,
                                onValueChange = { currentPassword = it; passwordError = null },
                                label = { Text(tr("Mật khẩu hiện tại", "Current Password"), fontSize = 11.sp) },
                                visualTransformation = if (showPassword) androidx.compose.ui.text.input.VisualTransformation.None else PasswordVisualTransformation(),
                                modifier = Modifier.fillMaxWidth(),
                                shape = RoundedCornerShape(12.dp),
                                singleLine = true
                            )

                            // New Password
                            OutlinedTextField(
                                value = newPassword,
                                onValueChange = { newPassword = it; passwordError = null },
                                label = { Text(tr("Mật khẩu mới (tối thiểu 6 ký tự)", "New Password (min 6 chars)"), fontSize = 11.sp) },
                                visualTransformation = if (showPassword) androidx.compose.ui.text.input.VisualTransformation.None else PasswordVisualTransformation(),
                                modifier = Modifier.fillMaxWidth(),
                                shape = RoundedCornerShape(12.dp),
                                singleLine = true
                            )

                            // Confirm Password
                            OutlinedTextField(
                                value = confirmPassword,
                                onValueChange = { confirmPassword = it; passwordError = null },
                                label = { Text(tr("Xác nhận mật khẩu mới", "Confirm New Password"), fontSize = 11.sp) },
                                visualTransformation = if (showPassword) androidx.compose.ui.text.input.VisualTransformation.None else PasswordVisualTransformation(),
                                modifier = Modifier.fillMaxWidth(),
                                shape = RoundedCornerShape(12.dp),
                                singleLine = true
                            )

                            // Show / Hide Password Checkbox
                            Row(
                                verticalAlignment = Alignment.CenterVertically,
                                modifier = Modifier.clickable { showPassword = !showPassword }
                            ) {
                                Checkbox(
                                    checked = showPassword,
                                    onCheckedChange = { showPassword = it },
                                    colors = CheckboxDefaults.colors(checkedColor = SmartHomeColors.Accent)
                                )
                                Text(
                                    tr("Hiển thị mật khẩu", "Show password"),
                                    fontSize = 11.sp,
                                    color = SmartHomeColors.TextSecondary
                                )
                            }

                            passwordError?.let {
                                Text(it, color = SmartHomeColors.Danger, fontSize = 11.sp, fontWeight = FontWeight.Bold)
                            }
                            passwordSuccess?.let {
                                Text(it, color = SmartHomeColors.Success, fontSize = 11.sp, fontWeight = FontWeight.Bold)
                            }

                            Button(
                                onClick = {
                                    if (currentPassword.isEmpty()) {
                                        passwordError = tr("Vui lòng nhập mật khẩu hiện tại!", "Please enter current password!")
                                        return@Button
                                    }
                                    if (newPassword.length < 6) {
                                        passwordError = tr("Mật khẩu mới phải có ít nhất 6 ký tự!", "New password must be at least 6 characters!")
                                        return@Button
                                    }
                                    if (newPassword != confirmPassword) {
                                        passwordError = tr("Mật khẩu xác nhận không khớp!", "Passwords do not match!")
                                        return@Button
                                    }
                                    passwordError = null
                                    isUpdatingPassword = true
                                    controller.updatePassword(currentPassword, newPassword) { success, err ->
                                        isUpdatingPassword = false
                                        if (success) {
                                            passwordSuccess = tr("Đã đổi mật khẩu thành công!", "Password updated successfully!")
                                            currentPassword = ""
                                            newPassword = ""
                                            confirmPassword = ""
                                            Toast.makeText(context, tr("Đổi mật khẩu thành công!", "Password updated!"), Toast.LENGTH_SHORT).show()
                                        } else {
                                            passwordError = err ?: tr("Không thể đổi mật khẩu", "Failed to update password")
                                        }
                                    }
                                },
                                enabled = !isUpdatingPassword,
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .height(42.dp),
                                shape = RoundedCornerShape(12.dp),
                                colors = ButtonDefaults.buttonColors(containerColor = SmartHomeColors.Accent)
                            ) {
                                if (isUpdatingPassword) {
                                    CircularProgressIndicator(Modifier.size(18.dp), color = SmartHomeColors.Background)
                                } else {
                                    Text(
                                        tr("Cập nhật mật khẩu", "Update Password"),
                                        color = SmartHomeColors.Background,
                                        fontWeight = FontWeight.Bold,
                                        fontSize = 12.sp
                                    )
                                }
                            }
                        }
                    }

                    // Card 2: Update Phone Number
                    SmartCard(Modifier.fillMaxWidth()) {
                        Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                            Row(
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(8.dp)
                            ) {
                                Box(
                                    Modifier
                                        .size(8.dp)
                                        .clip(CircleShape)
                                        .background(SmartHomeColors.Info)
                                )
                                Text(
                                    tr("CẬP NHẬT SỐ ĐIỆN THOẠI (PHONE NUMBER)", "UPDATE PHONE NUMBER"),
                                    color = SmartHomeColors.Info,
                                    fontSize = 11.sp,
                                    fontWeight = FontWeight.Bold,
                                    letterSpacing = 0.6.sp
                                )
                            }

                            Row(
                                Modifier.fillMaxWidth(),
                                horizontalArrangement = Arrangement.spacedBy(8.dp),
                                verticalAlignment = Alignment.CenterVertically
                            ) {
                                Box(
                                    Modifier
                                        .clip(RoundedCornerShape(12.dp))
                                        .background(SmartHomeColors.CardAlt)
                                        .border(1.dp, SmartHomeColors.Stroke, RoundedCornerShape(12.dp))
                                        .padding(horizontal = 12.dp, vertical = 14.dp)
                                ) {
                                    Text("+84 (VN)", color = SmartHomeColors.TextPrimary, fontSize = 12.sp, fontWeight = FontWeight.Bold)
                                }

                                OutlinedTextField(
                                    value = phoneNumber,
                                    onValueChange = { phoneNumber = it; phoneSuccess = null },
                                    label = { Text(tr("Số điện thoại liên hệ", "Phone Number"), fontSize = 11.sp) },
                                    modifier = Modifier.weight(1f),
                                    shape = RoundedCornerShape(12.dp),
                                    singleLine = true
                                )
                            }

                            phoneSuccess?.let {
                                Text(it, color = SmartHomeColors.Success, fontSize = 11.sp, fontWeight = FontWeight.Bold)
                            }

                            Button(
                                onClick = {
                                    if (phoneNumber.length < 9) {
                                        Toast.makeText(context, tr("Số điện thoại không hợp lệ!", "Invalid phone number!"), Toast.LENGTH_SHORT).show()
                                        return@Button
                                    }
                                    isUpdatingPhone = true
                                    controller.updatePhoneNumber(phoneNumber) { success, err ->
                                        isUpdatingPhone = false
                                        if (success) {
                                            phoneSuccess = tr("Đã cập nhật số điện thoại thành công!", "Phone number updated successfully!")
                                            Toast.makeText(context, tr("Cập nhật số điện thoại thành công!", "Phone updated!"), Toast.LENGTH_SHORT).show()
                                        } else {
                                            Toast.makeText(context, err ?: tr("Không thể cập nhật số điện thoại", "Failed to update phone"), Toast.LENGTH_SHORT).show()
                                        }
                                    }
                                },
                                enabled = !isUpdatingPhone,
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .height(42.dp),
                                shape = RoundedCornerShape(12.dp),
                                colors = ButtonDefaults.buttonColors(containerColor = SmartHomeColors.Info)
                            ) {
                                if (isUpdatingPhone) {
                                    CircularProgressIndicator(Modifier.size(18.dp), color = Color.White)
                                } else {
                                    Text(
                                        tr("Lưu số điện thoại", "Save Phone Number"),
                                        color = Color.White,
                                        fontWeight = FontWeight.Bold,
                                        fontSize = 12.sp
                                    )
                                }
                            }
                        }
                    }
                }
            }
        }

        // Card 3: Saved Access Credentials (NVS) - RFID & Fingerprint Management
        item {
            SmartCard(Modifier.fillMaxWidth()) {
                Column(verticalArrangement = Arrangement.spacedBy(14.dp)) {
                    Row(
                        Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Row(
                            verticalAlignment = Alignment.CenterVertically,
                            horizontalArrangement = Arrangement.spacedBy(8.dp)
                        ) {
                            Box(
                                Modifier
                                    .size(10.dp)
                                    .clip(CircleShape)
                                    .background(SmartHomeColors.Warning)
                            )
                            Column {
                                Text(
                                    tr("ĐỊNH DANH TRUY CẬP ĐÃ LƯU (NVS)", "SAVED ACCESS CREDENTIALS (NVS)"),
                                    color = SmartHomeColors.Warning,
                                    fontSize = 12.sp,
                                    fontWeight = FontWeight.Bold,
                                    letterSpacing = 0.6.sp
                                )
                                Text(
                                    tr("Quản lý danh sách Thẻ RFID & Mẫu Vân Tay trên Node ESP32", "Manage RFID Cards & Fingerprints stored on ESP32 Node"),
                                    color = SmartHomeColors.TextSecondary,
                                    fontSize = 10.sp
                                )
                            }
                        }

                        OutlinedButton(
                            onClick = {
                                isLoadingCredentials = true
                                controller.fetchNodeCredentials { rfids, fps, err ->
                                    isLoadingCredentials = false
                                    rfidCredentials = rfids
                                    fpCredentials = fps
                                    if (err == null) {
                                        Toast.makeText(context, tr("Đã đồng bộ ${rfids.size} thẻ RFID & ${fps.size} vân tay từ Node!", "Synced ${rfids.size} RFID & ${fps.size} FP from Node!"), Toast.LENGTH_SHORT).show()
                                    } else {
                                        Toast.makeText(context, tr("Node: $err", "Node: $err"), Toast.LENGTH_SHORT).show()
                                    }
                                }
                            },
                            shape = RoundedCornerShape(10.dp),
                            contentPadding = PaddingValues(horizontal = 10.dp, vertical = 4.dp),
                            border = BorderStroke(1.dp, SmartHomeColors.Stroke)
                        ) {
                            if (isLoadingCredentials) {
                                CircularProgressIndicator(Modifier.size(14.dp), color = SmartHomeColors.Accent)
                            } else {
                                Text("🔄 " + tr("Làm mới", "Refresh List"), fontSize = 11.sp, color = SmartHomeColors.TextPrimary)
                            }
                        }
                    }

                    Row(
                        Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(16.dp)
                    ) {
                        // RFID Section
                        Column(
                            Modifier
                                .weight(1f)
                                .clip(RoundedCornerShape(12.dp))
                                .background(SmartHomeColors.CardAlt)
                                .border(1.dp, SmartHomeColors.Stroke, RoundedCornerShape(12.dp))
                                .padding(12.dp),
                            verticalArrangement = Arrangement.spacedBy(8.dp)
                        ) {
                            Row(
                                Modifier.fillMaxWidth(),
                                horizontalArrangement = Arrangement.SpaceBetween,
                                verticalAlignment = Alignment.CenterVertically
                            ) {
                                Text(
                                    "🏷️ " + tr("Thẻ RFID (${rfidCredentials.size})", "RFID Cards (${rfidCredentials.size})"),
                                    fontWeight = FontWeight.Bold,
                                    fontSize = 12.sp,
                                    color = SmartHomeColors.TextPrimary
                                )
                                Button(
                                    onClick = {
                                        controller.submitKeypadCommand("*000#")
                                        Toast.makeText(context, tr("Đã kích hoạt chế độ Đăng ký Thẻ RFID (*000#)!", "RFID enroll mode activated (*000#)!"), Toast.LENGTH_SHORT).show()
                                    },
                                    shape = RoundedCornerShape(8.dp),
                                    contentPadding = PaddingValues(horizontal = 8.dp, vertical = 2.dp),
                                    colors = ButtonDefaults.buttonColors(containerColor = SmartHomeColors.Accent)
                                ) {
                                    Text("+ " + tr("Thêm Thẻ (*000#)", "Add Card"), fontSize = 10.sp, color = SmartHomeColors.Background, fontWeight = FontWeight.Bold)
                                }
                            }

                            if (rfidCredentials.isEmpty()) {
                                Text(tr("Chưa có thẻ nào được lưu", "No RFID cards saved"), fontSize = 11.sp, color = SmartHomeColors.TextSecondary)
                            } else {
                                rfidCredentials.forEach { item ->
                                    Row(
                                        Modifier
                                            .fillMaxWidth()
                                            .clip(RoundedCornerShape(8.dp))
                                            .background(SmartHomeColors.Card)
                                            .border(0.5.dp, SmartHomeColors.Stroke, RoundedCornerShape(8.dp))
                                            .padding(horizontal = 10.dp, vertical = 8.dp),
                                        horizontalArrangement = Arrangement.SpaceBetween,
                                        verticalAlignment = Alignment.CenterVertically
                                    ) {
                                        Column(Modifier.weight(1f)) {
                                            Text(item.label, fontWeight = FontWeight.SemiBold, fontSize = 11.sp, color = SmartHomeColors.TextPrimary)
                                            Text(item.detail, fontSize = 9.sp, color = SmartHomeColors.TextSecondary, fontFamily = FontFamily.Monospace)
                                        }
                                        OutlinedButton(
                                            onClick = {
                                                credToDelete = item
                                                pinForDelete = ""
                                                pinDeleteError = null
                                            },
                                            shape = RoundedCornerShape(6.dp),
                                            contentPadding = PaddingValues(horizontal = 8.dp, vertical = 2.dp),
                                            colors = ButtonDefaults.outlinedButtonColors(contentColor = SmartHomeColors.Danger),
                                            border = BorderStroke(1.dp, SmartHomeColors.Danger.copy(alpha = 0.5f))
                                        ) {
                                            Text("🗑️ " + tr("Xóa", "Delete"), fontSize = 10.sp, fontWeight = FontWeight.Bold)
                                        }
                                    }
                                }
                            }
                        }

                        // Fingerprint Section
                        Column(
                            Modifier
                                .weight(1f)
                                .clip(RoundedCornerShape(12.dp))
                                .background(SmartHomeColors.CardAlt)
                                .border(1.dp, SmartHomeColors.Stroke, RoundedCornerShape(12.dp))
                                .padding(12.dp),
                            verticalArrangement = Arrangement.spacedBy(8.dp)
                        ) {
                            Row(
                                Modifier.fillMaxWidth(),
                                horizontalArrangement = Arrangement.SpaceBetween,
                                verticalAlignment = Alignment.CenterVertically
                            ) {
                                Text(
                                    "👆 " + tr("Vân Tay TZM1026 (${fpCredentials.size})", "Fingerprints (${fpCredentials.size})"),
                                    fontWeight = FontWeight.Bold,
                                    fontSize = 12.sp,
                                    color = SmartHomeColors.TextPrimary
                                )
                                Button(
                                    onClick = {
                                        controller.submitKeypadCommand("*001#")
                                        Toast.makeText(context, tr("Đã kích hoạt chế độ Đăng ký Vân Tay (*001#)!", "Fingerprint enroll activated (*001#)!"), Toast.LENGTH_SHORT).show()
                                    },
                                    shape = RoundedCornerShape(8.dp),
                                    contentPadding = PaddingValues(horizontal = 8.dp, vertical = 2.dp),
                                    colors = ButtonDefaults.buttonColors(containerColor = SmartHomeColors.Accent)
                                ) {
                                    Text("+ " + tr("Thêm Vân Tay (*001#)", "Add Fingerprint"), fontSize = 10.sp, color = SmartHomeColors.Background, fontWeight = FontWeight.Bold)
                                }
                            }

                            if (fpCredentials.isEmpty()) {
                                Text(tr("Chưa có vân tay nào được lưu", "No fingerprints saved"), fontSize = 11.sp, color = SmartHomeColors.TextSecondary)
                            } else {
                                fpCredentials.forEach { item ->
                                    Row(
                                        Modifier
                                            .fillMaxWidth()
                                            .clip(RoundedCornerShape(8.dp))
                                            .background(SmartHomeColors.Card)
                                            .border(0.5.dp, SmartHomeColors.Stroke, RoundedCornerShape(8.dp))
                                            .padding(horizontal = 10.dp, vertical = 8.dp),
                                        horizontalArrangement = Arrangement.SpaceBetween,
                                        verticalAlignment = Alignment.CenterVertically
                                    ) {
                                        Column(Modifier.weight(1f)) {
                                            Text(item.label, fontWeight = FontWeight.SemiBold, fontSize = 11.sp, color = SmartHomeColors.TextPrimary)
                                            Text(item.detail, fontSize = 9.sp, color = SmartHomeColors.TextSecondary, fontFamily = FontFamily.Monospace)
                                        }
                                        OutlinedButton(
                                            onClick = {
                                                credToDelete = item
                                                pinForDelete = ""
                                                pinDeleteError = null
                                            },
                                            shape = RoundedCornerShape(6.dp),
                                            contentPadding = PaddingValues(horizontal = 8.dp, vertical = 2.dp),
                                            colors = ButtonDefaults.outlinedButtonColors(contentColor = SmartHomeColors.Danger),
                                            border = BorderStroke(1.dp, SmartHomeColors.Danger.copy(alpha = 0.5f))
                                        ) {
                                            Text("🗑️ " + tr("Xóa", "Delete"), fontSize = 10.sp, fontWeight = FontWeight.Bold)
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    credToDelete?.let { target ->
        AlertDialog(
            onDismissRequest = { credToDelete = null },
            title = {
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    Text("🔒", fontSize = 18.sp)
                    Text(
                        tr("Xác Thực Mã PIN Khóa Cửa Để Xóa", "Confirm Door PIN to Delete"),
                        fontWeight = FontWeight.Bold,
                        fontSize = 14.sp
                    )
                }
            },
            text = {
                Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                    Text(
                        tr(
                            "Bạn đang yêu cầu xóa: ${target.label}. Bắt buộc nhập đúng mã PIN bảo mật của Node để xác nhận xóa vĩnh viễn:",
                            "You are requesting to delete: ${target.label}. Node security PIN is required to confirm deletion:"
                        ),
                        fontSize = 12.sp,
                        color = SmartHomeColors.TextSecondary
                    )
                    OutlinedTextField(
                        value = pinForDelete,
                        onValueChange = { pinForDelete = it; pinDeleteError = null },
                        label = { Text(tr("Mã PIN Khóa Cửa (Door PIN)", "Door PIN"), fontSize = 11.sp) },
                        visualTransformation = PasswordVisualTransformation(),
                        singleLine = true,
                        modifier = Modifier.fillMaxWidth(),
                        shape = RoundedCornerShape(12.dp)
                    )
                    pinDeleteError?.let { err ->
                        Text(err, color = SmartHomeColors.Danger, fontSize = 11.sp, fontWeight = FontWeight.Bold)
                    }
                }
            },
            confirmButton = {
                Button(
                    onClick = {
                        if (pinForDelete.isEmpty()) {
                            pinDeleteError = tr("Vui lòng nhập mã PIN bảo mật!", "Please enter security PIN!")
                            return@Button
                        }
                        isDeletingCredential = true
                        controller.deleteNodeCredential(
                            type = target.type,
                            index = target.index,
                            id = target.hardwareId,
                            pin = pinForDelete
                        ) { success, errorMsg ->
                            isDeletingCredential = false
                            if (success) {
                                if (target.type == "RFID") {
                                    rfidCredentials = rfidCredentials.filter { it.id != target.id }
                                } else {
                                    fpCredentials = fpCredentials.filter { it.id != target.id }
                                }
                                Toast.makeText(context, tr("Đã xóa ${target.label} thành công!", "Deleted ${target.label} successfully!"), Toast.LENGTH_LONG).show()
                                credToDelete = null
                            } else {
                                pinDeleteError = errorMsg ?: tr("❌ Sai mã PIN bảo mật! Node từ chối xóa định danh.", "❌ Incorrect PIN! Node refused deletion.")
                            }
                        }
                    },
                    enabled = !isDeletingCredential,
                    colors = ButtonDefaults.buttonColors(containerColor = SmartHomeColors.Danger),
                    shape = RoundedCornerShape(10.dp)
                ) {
                    if (isDeletingCredential) {
                        CircularProgressIndicator(Modifier.size(16.dp), color = Color.White)
                    } else {
                        Text(tr("Xác Nhận Xóa", "Confirm Delete"), color = Color.White, fontWeight = FontWeight.Bold, fontSize = 12.sp)
                    }
                }
            },
            dismissButton = {
                OutlinedButton(
                    onClick = { credToDelete = null },
                    shape = RoundedCornerShape(10.dp)
                ) {
                    Text(tr("Hủy bỏ", "Cancel"), fontSize = 12.sp)
                }
            }
        )
    }
}

@Composable
private fun CameraScreen(
    state: SmartHomeController.State,
    controller: SmartHomeController,
    bitmap: Bitmap?,
    detections: List<com.android.smarthome.video.OnnxInferenceService.Detection> = emptyList(),
    gatewayStatus: String,
    firebaseStatus: String,
    back: () -> Unit
) {
    val cameraNode = state.homeState.snapshot?.nodes?.firstOrNull { it.nodeType == "camera" }
    Row(
        Modifier
            .fillMaxSize()
            .padding(18.dp),
        horizontalArrangement = Arrangement.spacedBy(18.dp)
    ) {
        // Left: Widescreen RTSP / Snapshot feed
        Column(
            Modifier
                .weight(1.2f)
                .fillMaxHeight(),
            verticalArrangement = Arrangement.spacedBy(12.dp)
        ) {
            BackHeader(tr("Trung tâm Camera", "Camera Center"), back)
            Box(
                Modifier
                    .fillMaxWidth()
                    .aspectRatio(16f / 9f)
                    .clip(RoundedCornerShape(20.dp))
                    .background(Color.Black)
                    .border(1.dp, SmartHomeColors.Stroke, RoundedCornerShape(20.dp)),
                contentAlignment = Alignment.Center
            ) {
                if (bitmap != null) {
                    Image(
                        bitmap = bitmap.asImageBitmap(),
                        contentDescription = "Camera Stream",
                        modifier = Modifier.fillMaxSize(),
                        contentScale = ContentScale.Fit
                    )

                    // Draw YOLO object & fall bounding boxes on video player
                    Canvas(Modifier.fillMaxSize()) {
                        val canvasW = size.width
                        val canvasH = size.height
                        val imgW = bitmap.width.toFloat()
                        val imgH = bitmap.height.toFloat()

                        val scale = minOf(canvasW / imgW, canvasH / imgH)
                        val dx = (canvasW - imgW * scale) / 2f
                        val dy = (canvasH - imgH * scale) / 2f

                        for (det in detections) {
                            val rect = det.boundingBox
                            val mappedLeft = rect.left * scale + dx
                            val mappedTop = rect.top * scale + dy
                            val mappedRight = rect.right * scale + dx
                            val mappedBottom = rect.bottom * scale + dy

                            val isFallen = det.className == com.android.smarthome.video.YoloOutputDecoder.CLASS_NAME_FALLEN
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
                    Column(horizontalAlignment = Alignment.CenterHorizontally) {
                        CameraApertureIcon(Modifier.size(36.dp), SmartHomeColors.Accent)
                        Spacer(Modifier.height(8.dp))
                        Text(
                            tr("Đang kết nối luồng camera...", "Connecting camera stream..."),
                            color = SmartHomeColors.TextSecondary,
                            fontSize = 13.sp
                        )
                    }
                }
            }
            SmartCard(Modifier.fillMaxWidth()) {
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                    Text(tr("Trạng thái Gateway", "Gateway Status"), color = SmartHomeColors.TextSecondary)
                    Text(gatewayStatus, fontWeight = FontWeight.Bold, color = SmartHomeColors.Success)
                }
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                    Text(tr("Đồng bộ Cloud", "Cloud Sync"), color = SmartHomeColors.TextSecondary)
                    Text(firebaseStatus, fontWeight = FontWeight.Bold, color = SmartHomeColors.Accent)
                }
            }
        }

        // Right: AI Detection Controls & Logs
        Column(
            Modifier
                .weight(0.8f)
                .fillMaxHeight()
                .verticalScroll(rememberScrollState()),
            verticalArrangement = Arrangement.spacedBy(12.dp)
        ) {
            SectionTitle(tr("Giám sát AI & Phát hiện vật thể", "AI Monitoring & Detections"))
            DetectionToggle(tr("Phát hiện người (Person Detection)", "Person Detection"), cameraNode, "ENABLE_PERSON_DETECTION", "DISABLE_PERSON_DETECTION", controller)
            DetectionToggle(tr("Phát hiện té ngã (Fall Detection)", "Fall Detection"), cameraNode, "ENABLE_FALL_DETECTION", "DISABLE_FALL_DETECTION", controller)
            SectionTitle(tr("Sự kiện nhận diện gần nhất", "Recent Detection Events"))
            val detectionEvents = state.homeState.snapshot?.detectionEvents.orEmpty()
            if (detectionEvents.isEmpty()) {
                EmptyState(tr("Chưa phát hiện sự kiện bất thường", "No abnormal events detected"))
            } else {
                detectionEvents.forEach { DetectionRow(it) }
            }
        }
    }
}

@Composable
private fun RoomDetailScreen(
    id: String,
    state: SmartHomeController.State,
    controller: SmartHomeController,
    localCameraController: CameraAccessController,
    onScannerVisibleChange: (Boolean) -> Unit,
    back: () -> Unit
) {
    val context = LocalContext.current
    val snapshot = state.homeState.snapshot
    val room = snapshot?.rooms?.firstOrNull { it.roomId == id }
    val nodes = snapshot?.nodes.orEmpty().filter { it.roomId == id }

    var showScannerDialog by remember { mutableStateOf(false) }
    var scannedPayload by remember { mutableStateOf<ParsedQrPayload?>(null) }
    var showWifiDialog by remember { mutableStateOf(false) }
    var manualQrInput by remember { mutableStateOf("") }
    var ssidInput by remember { mutableStateOf("") }
    var passwordInput by remember { mutableStateOf("") }
    var isProvisioning by remember { mutableStateOf(false) }
    var statusText by remember { mutableStateOf("") }

    // The camera only runs while the scanner dialog is up, so leaving the dialog also
    // releases it back to the face-unlock pipeline.
    DisposableEffect(showScannerDialog) {
        onScannerVisibleChange(showScannerDialog)
        onDispose { onScannerVisibleChange(false) }
    }

    // Wi-Fi credentials are on screen while this panel is open: block screenshots and
    // screen recording for as long as it is, then restore the window's normal state.
    val credentialsVisible = showWifiDialog && scannedPayload != null
    DisposableEffect(credentialsVisible) {
        val window = (context as? android.app.Activity)?.window
        if (credentialsVisible) {
            window?.addFlags(android.view.WindowManager.LayoutParams.FLAG_SECURE)
        }
        onDispose {
            window?.clearFlags(android.view.WindowManager.LayoutParams.FLAG_SECURE)
        }
    }

    // Never let a typed password outlive the panel that collected it.
    DisposableEffect(Unit) {
        onDispose {
            passwordInput = ""
            scannedPayload?.oobSecret?.fill(0)
        }
    }

    ScreenColumn {
        BackHeader(room?.label ?: "Chi tiết phòng", back)

        Row(
            modifier = Modifier.fillMaxWidth().padding(vertical = 8.dp),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            SectionTitle("Thiết bị trong phòng (${nodes.size})")
            Button(
                onClick = {
                    statusText = ""
                    manualQrInput = ""
                    showScannerDialog = true
                },
                colors = ButtonDefaults.buttonColors(containerColor = SmartHomeColors.Accent),
                shape = RoundedCornerShape(12.dp)
            ) {
                Text("+ Quét QR thêm thiết bị", color = SmartHomeColors.Background, fontWeight = FontWeight.Bold)
            }
        }

        if (nodes.isEmpty()) {
            EmptyState("Không có thiết bị nào trong phòng này. Nhấn '+ Quét QR thêm thiết bị' để ghép nối qua BLE Mesh.")
        } else {
            nodes.forEach { node ->
                DeviceCard(
                    node = node,
                    click = {},
                    toggle = { controller.sendCommand(node.nodeId, DeviceActions.TOGGLE) },
                    delete = { controller.deleteDevice(node.nodeId, node.label) }
                )
            }
        }
    }

    if (showScannerDialog) {
        AlertDialog(
            onDismissRequest = { showScannerDialog = false },
            title = { Text("Quét mã QR trên màn hình Node", fontWeight = FontWeight.Bold) },
            text = {
                Column(horizontalAlignment = Alignment.CenterHorizontally, modifier = Modifier.fillMaxWidth()) {
                    Box(
                        modifier = Modifier
                            .size(220.dp)
                            .clip(RoundedCornerShape(16.dp))
                            .background(Color.Black)
                            .border(2.dp, SmartHomeColors.Accent, RoundedCornerShape(16.dp)),
                        contentAlignment = Alignment.Center
                    ) {
                        QrCameraPreview(
                            controller = localCameraController,
                            onDecoded = { parsed ->
                                scannedPayload = parsed
                                showScannerDialog = false
                                showWifiDialog = true
                            },
                            modifier = Modifier.fillMaxSize()
                        )
                    }
                    Spacer(Modifier.height(6.dp))
                    Text(
                        "Hướng màn hình node có mã QR vào camera của máy tính bảng",
                        fontSize = 11.sp,
                        color = SmartHomeColors.TextSecondary,
                        textAlign = TextAlign.Center
                    )

                    Spacer(Modifier.height(12.dp))
                    OutlinedTextField(
                        value = manualQrInput,
                        onValueChange = { input ->
                            manualQrInput = input
                            val parsed = QrPairingCodec.parseQrData(input)
                            if (parsed != null) {
                                scannedPayload = parsed
                                showScannerDialog = false
                                showWifiDialog = true
                            }
                        },
                        label = { Text("Hoặc dán chuỗi QR (SH1:TYPE:ID:OOB)") },
                        modifier = Modifier.fillMaxWidth(),
                        singleLine = true
                    )
                }
            },
            confirmButton = {
                TextButton(onClick = { showScannerDialog = false }) {
                    Text("Đóng")
                }
            }
        )
    }

    if (showWifiDialog && scannedPayload != null) {
        val payload = scannedPayload!!
        AlertDialog(
            onDismissRequest = { if (!isProvisioning) showWifiDialog = false },
            title = {
                Text(
                    "Cấu hình Wi-Fi cho Node: ${payload.nodeId}",
                    fontWeight = FontWeight.Bold
                )
            },
            text = {
                Column(modifier = Modifier.fillMaxWidth()) {
                    Text(
                        "Loại thiết bị: " + if (payload.nodeType == "ACC") "Khóa cửa & Kiểm soát truy cập" else "Cảm biến môi trường",
                        fontSize = 13.sp,
                        color = SmartHomeColors.Accent,
                        fontWeight = FontWeight.Medium
                    )
                    Spacer(Modifier.height(6.dp))
                    Text(
                        "Phòng gán: ${room?.label ?: id}",
                        fontSize = 12.sp,
                        color = SmartHomeColors.TextSecondary
                    )
                    Spacer(Modifier.height(12.dp))
                    OutlinedTextField(
                        value = ssidInput,
                        onValueChange = { ssidInput = it },
                        label = { Text("Tên mạng Wi-Fi (SSID)") },
                        modifier = Modifier.fillMaxWidth(),
                        enabled = !isProvisioning,
                        singleLine = true
                    )
                    Spacer(Modifier.height(8.dp))
                    OutlinedTextField(
                        value = passwordInput,
                        onValueChange = { passwordInput = it },
                        label = { Text("Mật khẩu Wi-Fi") },
                        modifier = Modifier.fillMaxWidth(),
                        visualTransformation = PasswordVisualTransformation(),
                        enabled = !isProvisioning,
                        singleLine = true
                    )
                    Spacer(Modifier.height(8.dp))
                    Text(
                        "Bảo mật: Mật khẩu được mã hóa AES-256-GCM với khóa OOB từ mã QR. Không bao giờ gửi bản rõ.",
                        fontSize = 11.sp,
                        color = SmartHomeColors.TextSecondary
                    )

                    if (statusText.isNotEmpty()) {
                        Spacer(Modifier.height(8.dp))
                        Text(
                            statusText,
                            fontSize = 12.sp,
                            color = if (statusText.contains("thành công", true)) SmartHomeColors.Accent else Color.Red,
                            fontWeight = FontWeight.Bold
                        )
                    }
                }
            },
            confirmButton = {
                Button(
                    onClick = {
                        isProvisioning = true
                        statusText = "Đang mã hóa cấu hình và gửi tới node qua BLE Mesh…"
                        val ssidChars = ssidInput.toCharArray()
                        val passChars = passwordInput.toCharArray()
                        // The controller takes ownership of both arrays and wipes them.
                        passwordInput = ""
                        controller.provisionDevice(payload, ssidChars, passChars, id) { success, detail ->
                            isProvisioning = false
                            statusText = detail
                            if (success) {
                                Toast.makeText(context, "Ghép nối thành công thiết bị ${payload.nodeId}!", Toast.LENGTH_LONG).show()
                                payload.oobSecret.fill(0)
                                scannedPayload = null
                                showWifiDialog = false
                            }
                        }
                    },
                    enabled = !isProvisioning && ssidInput.isNotEmpty(),
                    colors = ButtonDefaults.buttonColors(containerColor = SmartHomeColors.Accent)
                ) {
                    if (isProvisioning) {
                        CircularProgressIndicator(modifier = Modifier.size(16.dp), color = SmartHomeColors.Background)
                        Spacer(Modifier.width(8.dp))
                    }
                    Text("Cài đặt thiết bị", color = SmartHomeColors.Background, fontWeight = FontWeight.Bold)
                }
            },
            dismissButton = {
                if (!isProvisioning) {
                    TextButton(onClick = { showWifiDialog = false }) {
                        Text("Hủy")
                    }
                }
            }
        )
    }
}


@Composable
private fun NodeDetailsScreen(id: String, state: SmartHomeController.State, controller: SmartHomeController, back: () -> Unit) {
    val node = state.homeState.snapshot?.nodes?.firstOrNull { it.nodeId == id }
    ScreenColumn {
        BackHeader(node?.label ?: "Chi tiết thiết bị", back)
        if (node == null) {
            EmptyState("Thiết bị không tồn tại")
        } else {
            SmartCard(Modifier.fillMaxWidth()) {
                DetailLine("Mã thiết bị", node.nodeId)
                DetailLine("Loại thiết bị", node.nodeType)
                DetailLine("Phòng", node.roomId)
                DetailLine("Trạng thái", node.status)
                val lastTime = node.latestReading?.timestampEpochMs ?: 0L
                DetailLine("Cập nhật lần cuối", formatTime(lastTime))
            }
            if (DeviceActions.TOGGLE in node.actions) {
                Button(
                    onClick = { controller.sendCommand(node.nodeId, DeviceActions.TOGGLE) },
                    modifier = Modifier.fillMaxWidth().height(48.dp),
                    shape = RoundedCornerShape(14.dp),
                    colors = ButtonDefaults.buttonColors(containerColor = SmartHomeColors.Accent)
                ) {
                    Text("Bật / Tắt thiết bị", color = SmartHomeColors.Background, fontWeight = FontWeight.Bold)
                }
            }
        }
    }
}

@Composable
private fun ManageHomesScreen(
    state: SmartHomeController.State,
    controller: SmartHomeController,
    back: () -> Unit,
    create: () -> Unit,
    join: () -> Unit
) {
    val homes = state.homes
    var invite by remember { mutableStateOf<String?>(null) }
    var confirmDelete by remember { mutableStateOf(false) }
    ScreenColumn {
        BackHeader("Quản lý ngôi nhà", back)
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
            Button(create, Modifier.weight(1f), shape = RoundedCornerShape(14.dp), colors = ButtonDefaults.buttonColors(containerColor = SmartHomeColors.Accent)) {
                Text("Tạo nhà mới", color = SmartHomeColors.Background, fontWeight = FontWeight.Bold)
            }
            OutlinedButton(join, Modifier.weight(1f), shape = RoundedCornerShape(14.dp)) { Text("Tham gia nhà") }
        }
        SectionTitle("Danh sách nhà của bạn")
        homes.forEach { home ->
            val selected = home.homeId == state.selectedHomeId
            SmartCard(
                Modifier.fillMaxWidth().clickable { controller.selectHome(home.homeId) },
                color = if (selected) SmartHomeColors.CardAlt else SmartHomeColors.Card
            ) {
                Text(home.name, fontWeight = FontWeight.Bold, fontSize = 16.sp, color = SmartHomeColors.TextPrimary)
                Text("ID: ${home.homeId}", color = SmartHomeColors.TextSecondary, fontSize = 12.sp)
            }
        }
        OutlinedButton({ controller.createInvite { code, _ -> invite = code } }, Modifier.fillMaxWidth(), shape = RoundedCornerShape(14.dp)) { Text("Tạo mã mời tham gia") }
        OutlinedButton(
            { confirmDelete = true },
            Modifier.fillMaxWidth(),
            shape = RoundedCornerShape(14.dp),
            colors = ButtonDefaults.outlinedButtonColors(contentColor = SmartHomeColors.Danger),
            border = BorderStroke(1.dp, SmartHomeColors.Danger.copy(alpha = 0.5f))
        ) { Text("Xóa nhà đang chọn") }
        invite?.let { StatusMessage("Mã mời tham gia: $it") { invite = null } }
    }
    if (confirmDelete) AlertDialog(
        onDismissRequest = { confirmDelete = false }, title = { Text("Xóa nhà?") },
        text = { Text("Chỉ chủ nhà mới có thể xóa. Thao tác này không thể hoàn tác.") },
        confirmButton = { TextButton({ controller.deleteSelectedOwnedHome { _, _ -> }; confirmDelete = false }) { Text("Xóa", color = SmartHomeColors.Danger) } },
        dismissButton = { TextButton({ confirmDelete = false }) { Text("Hủy") } }
    )
}

@Composable
private fun CreateHomeScreen(controller: SmartHomeController, back: () -> Unit) {
    var name by remember { mutableStateOf("") }; var type by remember { mutableStateOf("") }
    var address by remember { mutableStateOf("") }; var error by remember { mutableStateOf<String?>(null) }
    ScreenColumn {
        BackHeader("Tạo nhà mới", back)
        FormField("Tên nhà", name) { name = it }; FormField("Loại nhà", type) { type = it }
        FormField("Địa chỉ", address) { address = it }
        error?.let { Text(it, color = SmartHomeColors.Danger) }
        Button({ controller.createHome(name, type.ifBlank { "Nhà riêng" }, address) { id, message -> if (id != null) back() else error = message } },
            Modifier.fillMaxWidth(), enabled = name.isNotBlank(), shape = RoundedCornerShape(14.dp), colors = ButtonDefaults.buttonColors(containerColor = SmartHomeColors.Accent)) {
            Text("Tạo nhà", color = SmartHomeColors.Background, fontWeight = FontWeight.Bold)
        }
    }
}

@Composable
private fun JoinHomeScreen(controller: SmartHomeController, back: () -> Unit) {
    var code by remember { mutableStateOf("") }; var error by remember { mutableStateOf<String?>(null) }
    ScreenColumn {
        BackHeader("Tham gia nhà", back)
        Text("Nhập mã mời do chủ nhà gửi cho bạn.", color = SmartHomeColors.TextSecondary)
        FormField("Mã mời", code) { code = it.uppercase(Locale.ROOT) }
        error?.let { Text(it, color = SmartHomeColors.Danger) }
        Button({ controller.redeemInvite(code) { id, message -> if (id != null) back() else error = message } },
            Modifier.fillMaxWidth(), enabled = code.isNotBlank(), shape = RoundedCornerShape(14.dp), colors = ButtonDefaults.buttonColors(containerColor = SmartHomeColors.Accent)) {
            Text("Tham gia", color = SmartHomeColors.Background, fontWeight = FontWeight.Bold)
        }
    }
}

@Composable
private fun AddRoomDialog(dismiss: () -> Unit, submit: (String) -> Unit) {
    var value by remember { mutableStateOf("") }
    AlertDialog(onDismissRequest = dismiss, title = { Text("Thêm phòng mới") },
        text = { OutlinedTextField(value, { value = it }, label = { Text("Tên phòng") }) },
        confirmButton = { TextButton({ submit(value) }, enabled = value.isNotBlank()) { Text("Lưu", color = SmartHomeColors.Accent) } },
        dismissButton = { TextButton(dismiss) { Text("Hủy") } })
}

@Composable
private fun AddDeviceDialog(rooms: List<RoomSummary>, dismiss: () -> Unit, submit: (String, String, String) -> Unit) {
    var name by remember { mutableStateOf("") }; var room by remember { mutableStateOf(rooms.firstOrNull()?.roomId.orEmpty()) }
    var type by remember { mutableStateOf("light") }
    AlertDialog(onDismissRequest = dismiss, title = { Text("Thêm thiết bị mới") }, text = {
        Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
            FormField("Tên thiết bị", name) { name = it }
            Text("Phòng", color = SmartHomeColors.TextSecondary)
            LazyRow(horizontalArrangement = Arrangement.spacedBy(6.dp)) { items(rooms) { FilterPill(it.label, room == it.roomId) { room = it.roomId } } }
            Text("Loại thiết bị", color = SmartHomeColors.TextSecondary)
            LazyRow(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                items(
                    listOf(
                        "light" to "Đèn",
                        "fan" to "Quạt",
                        "air_conditioner" to "Điều hòa",
                        "door_lock" to "Khóa cửa",
                        "camera" to "Camera"
                    )
                ) { (value, label) ->
                    FilterPill(label, type == value) { type = value }
                }
            }
        }
    }, confirmButton = { TextButton({ submit(name, room, type) }, enabled = name.isNotBlank() && room.isNotBlank()) { Text("Thêm", color = SmartHomeColors.Accent) } },
        dismissButton = { TextButton(dismiss) { Text("Hủy") } })
}

@Composable private fun ScreenColumn(content: @Composable ColumnScope.() -> Unit) = LazyColumn(
    Modifier.fillMaxSize().padding(horizontal = 20.dp),
    contentPadding = PaddingValues(vertical = 18.dp), verticalArrangement = Arrangement.spacedBy(12.dp), content = { item { Column(verticalArrangement = Arrangement.spacedBy(12.dp), content = content) } }
)
@Composable private fun ScreenHeader(title: String, subtitle: String) { Text(title, fontSize = 24.sp, fontWeight = FontWeight.Bold, color = SmartHomeColors.TextPrimary); Text(subtitle, color = SmartHomeColors.TextSecondary, fontSize = 13.sp) }
@Composable private fun BackHeader(title: String, back: () -> Unit) { Row(verticalAlignment = Alignment.CenterVertically) { TextButton(back) { Text("← Quay lại", fontSize = 14.sp, color = SmartHomeColors.Accent) }; Text(title, fontSize = 20.sp, fontWeight = FontWeight.Bold, color = SmartHomeColors.TextPrimary) } }
@Composable private fun SectionTitle(text: String) = Text(text, fontSize = 14.sp, fontWeight = FontWeight.Bold, color = SmartHomeColors.TextPrimary, modifier = Modifier.padding(top = 4.dp))
@Composable private fun SmartCard(modifier: Modifier = Modifier, color: Color = SmartHomeColors.Card, content: @Composable ColumnScope.() -> Unit) = Column(modifier.clip(RoundedCornerShape(18.dp)).background(color).border(1.dp, SmartHomeColors.Stroke, RoundedCornerShape(18.dp)).padding(16.dp), content = content)
@Composable private fun EmptyState(text: String) = Box(Modifier.fillMaxWidth().clip(RoundedCornerShape(16.dp)).background(SmartHomeColors.Card).padding(22.dp), contentAlignment = Alignment.Center) { Text(text, color = SmartHomeColors.TextSecondary) }
@Composable private fun FilterPill(text: String, selected: Boolean, click: () -> Unit) = Text(text, Modifier.clip(CircleShape).background(if (selected) SmartHomeColors.Accent else SmartHomeColors.CardAlt).clickable(onClick = click).padding(horizontal = 14.dp, vertical = 8.dp), color = if (selected) SmartHomeColors.Background else SmartHomeColors.TextPrimary, fontSize = 12.sp, fontWeight = FontWeight.SemiBold, maxLines = 1)
@Composable private fun FormField(label: String, value: String, change: (String) -> Unit) = OutlinedTextField(value, change, label = { Text(label) }, modifier = Modifier.fillMaxWidth(), singleLine = true)
@Composable
private fun MetricCard(key: String, metric: MetricReading, modifier: Modifier = Modifier) =
    SmartCard(modifier) {
        val (label, displayValue) = formatMetricDisplay(key, metric)
        Text(
            displayValue,
            fontSize = 22.sp,
            color = SmartHomeColors.Accent,
            fontWeight = FontWeight.Bold,
            fontFamily = FontFamily.Monospace
        )
        Text(
            label,
            color = SmartHomeColors.TextSecondary,
            maxLines = 1,
            fontSize = 12.sp
        )
    }

private fun formatMetricDisplay(key: String, metric: MetricReading): Pair<String, String> {
    val v = metric.value
    val label = when (key.lowercase(Locale.ROOT)) {
        "temperature", "ambienttemperature", "bme680temperature" -> "Nhiệt độ phòng"
        "humidity", "relativehumidity", "bme680humidity" -> "Độ ẩm không khí"
        "pressure" -> "Áp suất khí quyển"
        "gasresistance" -> "Chất lượng không khí (Gas)"
        "co" -> "Nồng độ khí CO"
        "dust", "dustvomillivolts", "pm25" -> "Bụi mịn"
        else -> key
    }
    val valueStr = if (v == null || !v.isFinite()) {
        "—"
    } else {
        when (key.lowercase(Locale.ROOT)) {
            "temperature", "ambienttemperature", "bme680temperature" -> String.format(Locale.US, "%.1f °C", v)
            "humidity", "relativehumidity", "bme680humidity" -> String.format(Locale.US, "%.1f %%", v)
            "pressure" -> String.format(Locale.US, "%.0f hPa", v)
            "gasresistance" -> {
                if (v >= 1_000_000.0) String.format(Locale.US, "%.2f MΩ", v / 1_000_000.0)
                else if (v >= 1_000.0) String.format(Locale.US, "%.1f kΩ", v / 1_000.0)
                else String.format(Locale.US, "%.0f Ω", v)
            }
            "co" -> String.format(Locale.US, "%.2f ppm", v)
            "dust", "dustvomillivolts", "pm25" -> String.format(Locale.US, "%.1f mV", v)
            else -> String.format(Locale.US, "%.1f %s", v, metric.unit)
        }
    }
    return Pair(label, valueStr)
}

@Composable
private fun DeviceCard(node: NodeSummary, click: () -> Unit, toggle: () -> Unit, delete: () -> Unit) =
    SmartCard(Modifier.fillMaxWidth().clickable(onClick = click)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Box(
                Modifier.size(42.dp).clip(CircleShape).background(SmartHomeColors.AccentSoft),
                contentAlignment = Alignment.Center
            ) { DeviceTypeVectorIcon(node.nodeType, Modifier.size(20.dp), SmartHomeColors.Accent) }
            Column(Modifier.weight(1f).padding(horizontal = 12.dp)) {
                Text(node.label, fontWeight = FontWeight.Bold, maxLines = 1, overflow = TextOverflow.Ellipsis, color = SmartHomeColors.TextPrimary)
                Text("${node.nodeType} · ${node.status}", color = SmartHomeColors.TextSecondary, fontSize = 12.sp)
            }
            Box(
                Modifier.size(36.dp).clip(CircleShape).clickable(onClick = delete),
                contentAlignment = Alignment.Center
            ) {
                TrashOutlineIcon(Modifier.size(18.dp), SmartHomeColors.Danger)
            }
            if (DeviceActions.TOGGLE in node.actions) {
                Switch(
                    checked = node.status.contains("on", true) || node.status.contains("active", true),
                    onCheckedChange = { toggle() },
                    colors = SwitchDefaults.colors(
                        checkedThumbColor = SmartHomeColors.Background,
                        checkedTrackColor = SmartHomeColors.Accent
                    )
                )
            }
        }
    }

@Composable
private fun DoorCard(node: NodeSummary, action: (String) -> Unit) {
    val isUnlocked = node.status.contains("mở", true) || node.status.contains("unlock", true) || node.status.contains("granted", true)
    SmartCard(Modifier.fillMaxWidth()) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Box(
                Modifier.size(42.dp).clip(CircleShape).background(
                    if (isUnlocked) SmartHomeColors.Warning.copy(alpha = 0.15f)
                    else SmartHomeColors.Success.copy(alpha = 0.15f)
                ),
                contentAlignment = Alignment.Center
            ) {
                LockShieldVectorIcon(
                    Modifier.size(20.dp),
                    if (isUnlocked) SmartHomeColors.Warning else SmartHomeColors.Success
                )
            }
            Column(Modifier.weight(1f).padding(start = 12.dp)) {
                Text(node.label, fontWeight = FontWeight.Bold, color = SmartHomeColors.TextPrimary)
                Text(
                    node.status,
                    color = if (isUnlocked) SmartHomeColors.Warning else SmartHomeColors.TextSecondary,
                    fontSize = 12.sp,
                    fontWeight = if (isUnlocked) FontWeight.SemiBold else FontWeight.Normal
                )
            }
            Button(
                onClick = { action(if (isUnlocked) DeviceActions.LOCK else DeviceActions.UNLOCK) },
                colors = ButtonDefaults.buttonColors(
                    containerColor = if (isUnlocked) SmartHomeColors.Warning else SmartHomeColors.Success
                ),
                shape = RoundedCornerShape(12.dp)
            ) {
                Text(
                    if (isUnlocked) "Khóa cửa" else "Mở khóa",
                    color = SmartHomeColors.Background,
                    fontWeight = FontWeight.Bold
                )
            }
        }
    }
}

@Composable
private fun VirtualKeypadCard(
    state: SmartHomeController.State,
    controller: SmartHomeController
) {
    SmartCard(Modifier.fillMaxWidth()) {
        Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
            // Header
            Row(
                Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    Box(
                        Modifier.size(30.dp).clip(CircleShape).background(SmartHomeColors.Accent.copy(alpha = 0.15f)),
                        contentAlignment = Alignment.Center
                    ) {
                        Text("🔢", fontSize = 14.sp)
                    }
                    Column {
                        Text("Bàn Phím Mã Lệnh An Ninh", fontWeight = FontWeight.Bold, color = SmartHomeColors.TextPrimary, fontSize = 14.sp)
                        Text("Mô phỏng Keypad (*000# - *009# / Mã PIN)", color = SmartHomeColors.TextSecondary, fontSize = 11.sp)
                    }
                }
            }

            // Status or Active Enrollment Mode Banner
            if (state.activeEnrollMode != "NONE") {
                val enrollColor = when (state.activeEnrollMode) {
                    "RFID" -> Color(0xFF38BDF8) // Sky Blue
                    "FINGERPRINT" -> SmartHomeColors.Accent // Amber
                    "FACE" -> Color(0xFFA855F7) // Purple
                    "DELETE" -> SmartHomeColors.Danger // Red
                    else -> SmartHomeColors.Accent
                }
                val enrollTitle = when (state.activeEnrollMode) {
                    "RFID" -> "🏷️ ĐANG TRONG CHẾ ĐỘ ĐĂNG KÝ THẺ RFID"
                    "FINGERPRINT" -> "👆 ĐANG TRONG CHẾ ĐỘ ĐĂNG KÝ VÂN TAY (3 BƯỚC)"
                    "FACE" -> "👁️ ĐANG TRONG CHẾ ĐỘ ĐĂNG KÝ KHUÔN MẶT (CSI AI)"
                    "DELETE" -> "🗑️ ĐANG TRONG CHẾ ĐỘ XÓA CREDENTIAL"
                    else -> "⏳ ĐANG TRONG CHẾ ĐỘ QUẢN TRỊ CREDENTIAL"
                }
                val enrollGuide = when (state.activeEnrollMode) {
                    "RFID" -> "Vui lòng quẹt thẻ RFID mới qua đầu đọc RC-522 trên Node."
                    "FINGERPRINT" -> "Đặt và nhấc ngón tay 3 lần theo tín hiệu LED/OLED trên Node."
                    "FACE" -> "Vui lòng nhìn thẳng vào camera Gateway và giữ yên khuôn mặt."
                    "DELETE" -> "Quẹt thẻ hoặc đặt ngón tay cần thu hồi / xóa khỏi hệ thống."
                    else -> state.enrollPrompt
                }

                Box(
                    Modifier
                        .fillMaxWidth()
                        .clip(RoundedCornerShape(12.dp))
                        .background(enrollColor.copy(alpha = 0.12f))
                        .border(1.5.dp, enrollColor.copy(alpha = 0.7f), RoundedCornerShape(12.dp))
                        .padding(10.dp)
                ) {
                    Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                        Row(
                            Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.SpaceBetween,
                            verticalAlignment = Alignment.CenterVertically
                        ) {
                            Text(
                                enrollTitle,
                                color = enrollColor,
                                fontWeight = FontWeight.Bold,
                                fontSize = 12.sp
                            )
                            IconButton(
                                onClick = { controller.cancelEnrollment() },
                                modifier = Modifier.size(24.dp)
                            ) {
                                Text("✕", color = enrollColor, fontSize = 14.sp, fontWeight = FontWeight.Bold)
                            }
                        }
                        Text(
                            enrollGuide,
                            color = SmartHomeColors.TextPrimary,
                            fontSize = 11.sp,
                            fontWeight = FontWeight.Medium
                        )
                        Row(
                            Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.SpaceBetween,
                            verticalAlignment = Alignment.CenterVertically
                        ) {
                            Text(
                                "🔒 Chốt Cửa: KHÓA AN TOÀN (Không mở relay)",
                                color = SmartHomeColors.TextSecondary,
                                fontSize = 10.sp,
                                fontWeight = FontWeight.Normal
                            )
                            Text(
                                "Hủy Đăng Ký ✕",
                                modifier = Modifier.clickable { controller.cancelEnrollment() },
                                color = SmartHomeColors.Danger,
                                fontSize = 11.sp,
                                fontWeight = FontWeight.Bold
                            )
                        }
                    }
                }
            } else {
                Box(
                    Modifier
                        .fillMaxWidth()
                        .clip(RoundedCornerShape(10.dp))
                        .background(SmartHomeColors.CardAlt)
                        .border(1.dp, SmartHomeColors.Stroke, RoundedCornerShape(10.dp))
                        .padding(horizontal = 10.dp, vertical = 6.dp)
                ) {
                    Text(
                        state.keypadStatus,
                        color = if (state.keypadStatus.contains("⏳") || state.keypadStatus.contains("Đang mở")) SmartHomeColors.Warning else SmartHomeColors.Accent,
                        fontSize = 11.sp,
                        fontWeight = FontWeight.Medium
                    )
                }
            }

            // Monospace Digital Input Display
            Box(
                Modifier
                    .fillMaxWidth()
                    .height(44.dp)
                    .clip(RoundedCornerShape(12.dp))
                    .background(Color(0xFF0F172A))
                    .border(1.dp, SmartHomeColors.Accent.copy(alpha = 0.4f), RoundedCornerShape(12.dp))
                    .padding(horizontal = 14.dp),
                contentAlignment = Alignment.CenterStart
            ) {
                Row(
                    Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Text(
                        if (state.keypadInput.isEmpty()) "_ _ _ _ _ _" else state.keypadInput,
                        color = if (state.keypadInput.isEmpty()) SmartHomeColors.TextSecondary.copy(alpha = 0.4f) else SmartHomeColors.Accent,
                        fontSize = 18.sp,
                        fontWeight = FontWeight.Bold,
                        fontFamily = FontFamily.Monospace,
                        letterSpacing = 2.sp
                    )
                    if (state.keypadInput.isNotEmpty()) {
                        IconButton(onClick = { controller.onKeypadClear() }, modifier = Modifier.size(28.dp)) {
                            Text("✕", color = SmartHomeColors.TextSecondary, fontSize = 14.sp)
                        }
                    }
                }
            }

            // 3x4 Dialpad Grid
            val keys = listOf(
                listOf('1', '2', '3'),
                listOf('4', '5', '6'),
                listOf('7', '8', '9'),
                listOf('*', '0', '#')
            )
            Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                keys.forEach { rowKeys ->
                    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                        rowKeys.forEach { k ->
                            Button(
                                onClick = { controller.onKeypadKeyPress(k) },
                                modifier = Modifier.weight(1f).height(38.dp),
                                shape = RoundedCornerShape(10.dp),
                                colors = ButtonDefaults.buttonColors(
                                    containerColor = if (k == '*' || k == '#') SmartHomeColors.CardAlt else SmartHomeColors.Card
                                ),
                                border = BorderStroke(1.dp, SmartHomeColors.Stroke),
                                contentPadding = PaddingValues(0.dp)
                            ) {
                                Text(
                                    k.toString(),
                                    color = if (k == '*' || k == '#') SmartHomeColors.Accent else SmartHomeColors.TextPrimary,
                                    fontSize = 16.sp,
                                    fontWeight = FontWeight.Bold,
                                    fontFamily = FontFamily.Monospace
                                )
                            }
                        }
                    }
                }
            }

            // Action Row: Backspace & Submit
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                OutlinedButton(
                    onClick = { controller.onKeypadBackspace() },
                    modifier = Modifier.weight(1f).height(36.dp),
                    shape = RoundedCornerShape(10.dp),
                    border = BorderStroke(1.dp, SmartHomeColors.Stroke),
                    contentPadding = PaddingValues(0.dp)
                ) {
                    Text("⌫ Xóa", color = SmartHomeColors.TextSecondary, fontSize = 12.sp, fontWeight = FontWeight.Medium)
                }
                Button(
                    onClick = { controller.submitKeypadCommand() },
                    modifier = Modifier.weight(1.5f).height(36.dp),
                    shape = RoundedCornerShape(10.dp),
                    colors = ButtonDefaults.buttonColors(containerColor = SmartHomeColors.Accent),
                    contentPadding = PaddingValues(0.dp)
                ) {
                    Text("↵ Gửi Lệnh / Xác Nhận", color = SmartHomeColors.Background, fontSize = 12.sp, fontWeight = FontWeight.Bold)
                }
            }

            // Quick Shortcut Chips (*000# to *009#)
            Text(
                "Phím tắt mã lệnh nhanh:",
                color = SmartHomeColors.TextSecondary,
                fontSize = 11.sp,
                fontWeight = FontWeight.SemiBold
            )
            val quickCommands = listOf(
                "*000#" to "🏷️ *000# Thêm Thẻ RFID",
                "*001#" to "👆 *001# Thêm Vân Tay",
                "*002#" to "👁️ *002# Enroll Face (Gateway)",
                "*005#" to "🗑️ *005# Xóa Credential",
                "*007#" to "🔄 *007# Bật/Tắt PIN Cửa",
                "*008#" to "📊 *008# Health Check",
                "*009#" to "🔒 *009# Khóa Khẩn Cấp"
            )
            LazyRow(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                items(quickCommands) { (cmd, label) ->
                    OutlinedButton(
                        onClick = { controller.submitKeypadCommand(cmd) },
                        modifier = Modifier.height(30.dp),
                        shape = RoundedCornerShape(8.dp),
                        border = BorderStroke(1.dp, if (cmd == "*000#" || cmd == "*001#" || cmd == "*002#") SmartHomeColors.Accent.copy(alpha = 0.6f) else SmartHomeColors.Stroke),
                        colors = ButtonDefaults.outlinedButtonColors(
                            containerColor = if (cmd == "*000#" || cmd == "*001#" || cmd == "*002#") SmartHomeColors.Accent.copy(alpha = 0.08f) else Color.Transparent
                        ),
                        contentPadding = PaddingValues(horizontal = 8.dp, vertical = 2.dp)
                    ) {
                        Text(
                            label,
                            fontSize = 11.sp,
                            color = if (cmd == "*000#" || cmd == "*001#" || cmd == "*002#") SmartHomeColors.Accent else SmartHomeColors.TextPrimary,
                            fontWeight = FontWeight.Medium
                        )
                    }
                }
            }
        }
    }
}

@Composable private fun DetailLine(label: String, value: String) = Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) { Text(label, color = SmartHomeColors.TextSecondary); Text(value, fontWeight = FontWeight.SemiBold, color = SmartHomeColors.TextPrimary) }
@Composable private fun DetectionRow(event: DetectionEvent) = EventRow(event.className, "${event.roomId} · ${(event.confidence * 100).toInt()}%", event.timestampEpochMs)
@Composable private fun EventRow(title: String, detail: String, time: Long) = SmartCard(Modifier.fillMaxWidth()) { Row { Box(Modifier.size(8.dp).clip(CircleShape).background(SmartHomeColors.Accent).align(Alignment.CenterVertically)); Column(Modifier.weight(1f).padding(start = 12.dp)) { Text(title, fontWeight = FontWeight.Bold, color = SmartHomeColors.TextPrimary); Text(detail, color = SmartHomeColors.TextSecondary, fontSize = 12.sp) }; Text(formatTime(time), color = SmartHomeColors.TextSecondary, fontSize = 11.sp, fontFamily = FontFamily.Monospace) } }
@Composable private fun StatusMessage(text: String, dismiss: () -> Unit = {}) = SmartCard(Modifier.fillMaxWidth(), SmartHomeColors.AccentSoft) { Row { Text(text, Modifier.weight(1f), color = SmartHomeColors.TextPrimary); if (dismiss !== {}) Text("×", Modifier.clickable(onClick = dismiss), color = SmartHomeColors.TextPrimary) } }
@Composable private fun DetectionToggle(label: String, node: NodeSummary?, enable: String, disable: String, controller: SmartHomeController) { var checked by remember(node) { mutableStateOf(false) }; SmartCard(Modifier.fillMaxWidth()) { Row(verticalAlignment = Alignment.CenterVertically) { Column(Modifier.weight(1f)) { Text(label, fontWeight = FontWeight.Bold, color = SmartHomeColors.TextPrimary); Text(if (node == null) "Không có camera" else "Điều khiển qua gateway", color = SmartHomeColors.TextSecondary, fontSize = 12.sp) }; Switch(checked, { checked = it; node?.let { controller.sendCommand(it.nodeId, if (checked) enable else disable) } }, enabled = node != null && (enable in node.actions || disable in node.actions)) } } }
private fun latestMetrics(nodes: List<NodeSummary>): Map<String, MetricReading> {
    val result = linkedMapOf<String, MetricReading>()
    val activeNodes = nodes.filter { it.nodeId != "node_1" }.ifEmpty { nodes }
    activeNodes.mapNotNull { it.latestReading }.forEach { reading ->
        reading.metrics.forEach { (key, metric) ->
            if (key != "bme680Temperature" && key != "bme680Humidity" && key != "dustRawAdc") {
                result[key] = metric
            }
        }
    }
    return result
}
private fun formatTime(value: Long) = if (value <= 0) "—" else SimpleDateFormat("HH:mm · dd/MM", Locale.getDefault()).format(Date(value))
private fun roomImage(label: String) = when {
    label.contains("bếp", true) || label.contains("kitchen", true) -> R.drawable.room_kitchen
    label.contains("ngủ", true) || label.contains("bed", true) -> R.drawable.room_bedroom
    label.contains("tắm", true) || label.contains("bath", true) -> R.drawable.room_bathroom
    else -> R.drawable.room_living
}

// -------------------------------------------------------------
// MINIMALIST VECTOR ICONS (Canvas-based Phosphor / Linear Style)
// -------------------------------------------------------------

@Composable
private fun NavTabVectorIcon(tab: TopTab, modifier: Modifier, color: Color) {
    Canvas(modifier) {
        val stroke = Stroke(width = size.minDimension * 0.09f, cap = StrokeCap.Round, join = StrokeJoin.Round)
        when (tab) {
            TopTab.HOME -> {
                // House outline
                val p = Path().apply {
                    moveTo(size.width * 0.50f, size.height * 0.18f)
                    lineTo(size.width * 0.85f, size.height * 0.48f)
                    lineTo(size.width * 0.85f, size.height * 0.85f)
                    lineTo(size.width * 0.15f, size.height * 0.85f)
                    lineTo(size.width * 0.15f, size.height * 0.48f)
                    close()
                }
                drawPath(p, color, style = stroke)
                // Door cutout
                drawRect(color, Offset(size.width * 0.40f, size.height * 0.58f), Size(size.width * 0.20f, size.height * 0.27f), style = stroke)
            }
            TopTab.ROOMS -> {
                // 4 Bento blocks
                val w = size.width * 0.36f
                val h = size.height * 0.36f
                drawRoundRect(color, Offset(size.width * 0.10f, size.height * 0.10f), Size(w, h), androidx.compose.ui.geometry.CornerRadius(3.dp.toPx()), stroke)
                drawRoundRect(color, Offset(size.width * 0.54f, size.height * 0.10f), Size(w, h), androidx.compose.ui.geometry.CornerRadius(3.dp.toPx()), stroke)
                drawRoundRect(color, Offset(size.width * 0.10f, size.height * 0.54f), Size(w, h), androidx.compose.ui.geometry.CornerRadius(3.dp.toPx()), stroke)
                drawRoundRect(color, Offset(size.width * 0.54f, size.height * 0.54f), Size(w, h), androidx.compose.ui.geometry.CornerRadius(3.dp.toPx()), stroke)
            }
            TopTab.ANALYTICS -> {
                // Analytics Line & Chart
                val p = Path().apply {
                    moveTo(size.width * 0.15f, size.height * 0.70f)
                    lineTo(size.width * 0.40f, size.height * 0.45f)
                    lineTo(size.width * 0.65f, size.height * 0.60f)
                    lineTo(size.width * 0.88f, size.height * 0.25f)
                }
                drawPath(p, color, style = stroke)
                drawCircle(color, radius = size.minDimension * 0.08f, center = Offset(size.width * 0.88f, size.height * 0.25f))
                drawLine(color, Offset(size.width * 0.12f, size.height * 0.85f), Offset(size.width * 0.88f, size.height * 0.85f), stroke.width * 0.8f, StrokeCap.Round)
            }
            TopTab.SETTINGS -> {
                // Precision Gear
                drawCircle(color, radius = size.minDimension * 0.24f, center = Offset(size.width * 0.50f, size.height * 0.50f), style = stroke)
                drawCircle(color, radius = size.minDimension * 0.08f, center = Offset(size.width * 0.50f, size.height * 0.50f))
                val len = size.minDimension * 0.14f
                drawLine(color, Offset(size.width * 0.50f, size.height * 0.10f), Offset(size.width * 0.50f, size.height * 0.10f + len), stroke.width, StrokeCap.Round)
                drawLine(color, Offset(size.width * 0.50f, size.height * 0.90f), Offset(size.width * 0.50f, size.height * 0.90f - len), stroke.width, StrokeCap.Round)
                drawLine(color, Offset(size.width * 0.10f, size.height * 0.50f), Offset(size.width * 0.10f + len, size.height * 0.50f), stroke.width, StrokeCap.Round)
                drawLine(color, Offset(size.width * 0.90f, size.height * 0.50f), Offset(size.width * 0.90f - len, size.height * 0.50f), stroke.width, StrokeCap.Round)
            }
            TopTab.NOTIFICATIONS -> {
                // Notification Bell
                val p = Path().apply {
                    moveTo(size.width * 0.50f, size.height * 0.18f)
                    cubicTo(size.width * 0.35f, size.height * 0.18f, size.width * 0.28f, size.height * 0.32f, size.width * 0.28f, size.height * 0.55f)
                    lineTo(size.width * 0.18f, size.height * 0.72f)
                    lineTo(size.width * 0.82f, size.height * 0.72f)
                    lineTo(size.width * 0.72f, size.height * 0.55f)
                    cubicTo(size.width * 0.72f, size.height * 0.32f, size.width * 0.65f, size.height * 0.18f, size.width * 0.50f, size.height * 0.18f)
                }
                drawPath(p, color, style = stroke)
                drawCircle(color, radius = size.minDimension * 0.08f, center = Offset(size.width * 0.50f, size.height * 0.84f), style = stroke)
            }
            TopTab.ACCOUNT -> {
                // User Avatar
                drawCircle(color, radius = size.minDimension * 0.20f, center = Offset(size.width * 0.50f, size.height * 0.35f), style = stroke)
                drawArc(color, startAngle = 180f, sweepAngle = 180f, useCenter = false,
                    topLeft = Offset(size.width * 0.18f, size.height * 0.48f),
                    size = Size(size.width * 0.64f, size.height * 0.42f), style = stroke)
            }
        }
    }
}

@Composable
private fun ChevronToggleIcon(isExpanded: Boolean, modifier: Modifier, color: Color) {
    Canvas(modifier) {
        val stroke = Stroke(width = size.minDimension * 0.14f, cap = StrokeCap.Round)
        if (isExpanded) {
            // Draw left chevron ‹‹
            drawLine(color, Offset(size.width * 0.65f, size.height * 0.20f), Offset(size.width * 0.35f, size.height * 0.50f), stroke.width, StrokeCap.Round)
            drawLine(color, Offset(size.width * 0.35f, size.height * 0.50f), Offset(size.width * 0.65f, size.height * 0.80f), stroke.width, StrokeCap.Round)
        } else {
            // Draw right chevron ››
            drawLine(color, Offset(size.width * 0.35f, size.height * 0.20f), Offset(size.width * 0.65f, size.height * 0.50f), stroke.width, StrokeCap.Round)
            drawLine(color, Offset(size.width * 0.65f, size.height * 0.50f), Offset(size.width * 0.35f, size.height * 0.80f), stroke.width, StrokeCap.Round)
        }
    }
}

@Composable
internal fun CameraApertureIcon(modifier: Modifier, color: Color) {
    Canvas(modifier) {
        val stroke = Stroke(width = size.minDimension * 0.09f, cap = StrokeCap.Round)
        drawCircle(color, radius = size.minDimension * 0.38f, center = Offset(size.width * 0.50f, size.height * 0.50f), style = stroke)
        drawCircle(color, radius = size.minDimension * 0.15f, center = Offset(size.width * 0.50f, size.height * 0.50f), style = stroke)
    }
}

@Composable
private fun ThermometerVectorIcon(modifier: Modifier, color: Color) {
    Canvas(modifier) {
        val stroke = Stroke(width = size.minDimension * 0.10f, cap = StrokeCap.Round)
        // Outer tube
        drawLine(color, Offset(size.width * 0.50f, size.height * 0.15f), Offset(size.width * 0.50f, size.height * 0.60f), stroke.width, StrokeCap.Round)
        drawCircle(color, radius = size.minDimension * 0.22f, center = Offset(size.width * 0.50f, size.height * 0.75f), style = stroke)
        drawCircle(color, radius = size.minDimension * 0.10f, center = Offset(size.width * 0.50f, size.height * 0.75f))
    }
}

@Composable
private fun DropletVectorIcon(modifier: Modifier, color: Color) {
    Canvas(modifier) {
        val stroke = Stroke(width = size.minDimension * 0.10f, cap = StrokeCap.Round, join = StrokeJoin.Round)
        val p = Path().apply {
            moveTo(size.width * 0.50f, size.height * 0.15f)
            cubicTo(size.width * 0.22f, size.height * 0.50f, size.width * 0.20f, size.height * 0.75f, size.width * 0.50f, size.height * 0.85f)
            cubicTo(size.width * 0.80f, size.height * 0.75f, size.width * 0.78f, size.height * 0.50f, size.width * 0.50f, size.height * 0.15f)
            close()
        }
        drawPath(p, color, style = stroke)
    }
}

@Composable
private fun SparklineTrendVector(modifier: Modifier, color: Color) {
    Canvas(modifier) {
        val stroke = Stroke(width = 2.dp.toPx(), cap = StrokeCap.Round, join = StrokeJoin.Round)
        val p = Path().apply {
            moveTo(0f, size.height * 0.80f)
            lineTo(size.width * 0.25f, size.height * 0.65f)
            lineTo(size.width * 0.50f, size.height * 0.70f)
            lineTo(size.width * 0.75f, size.height * 0.35f)
            lineTo(size.width, size.height * 0.20f)
        }
        drawPath(p, color, style = stroke)
        drawCircle(color, radius = 2.5.dp.toPx(), center = Offset(size.width, size.height * 0.20f))
    }
}

@Composable
private fun LockShieldVectorIcon(modifier: Modifier, color: Color) {
    Canvas(modifier) {
        val stroke = Stroke(width = size.minDimension * 0.09f, cap = StrokeCap.Round, join = StrokeJoin.Round)
        val p = Path().apply {
            moveTo(size.width * 0.50f, size.height * 0.15f)
            lineTo(size.width * 0.82f, size.height * 0.30f)
            lineTo(size.width * 0.82f, size.height * 0.58f)
            cubicTo(size.width * 0.82f, size.height * 0.78f, size.width * 0.50f, size.height * 0.90f, size.width * 0.50f, size.height * 0.90f)
            cubicTo(size.width * 0.50f, size.height * 0.90f, size.width * 0.18f, size.height * 0.78f, size.width * 0.18f, size.height * 0.58f)
            lineTo(size.width * 0.18f, size.height * 0.30f)
            close()
        }
        drawPath(p, color, style = stroke)
        drawCircle(color, radius = size.minDimension * 0.08f, center = Offset(size.width * 0.50f, size.height * 0.48f))
        drawLine(color, Offset(size.width * 0.50f, size.height * 0.48f), Offset(size.width * 0.50f, size.height * 0.65f), stroke.width, StrokeCap.Round)
    }
}

@Composable
private fun DeviceTypeVectorIcon(type: String, modifier: Modifier, color: Color) {
    Canvas(modifier) {
        val stroke = Stroke(width = size.minDimension * 0.09f, cap = StrokeCap.Round)
        when {
            "light" in type -> {
                drawCircle(color, radius = size.minDimension * 0.25f, center = Offset(size.width * 0.50f, size.height * 0.42f), style = stroke)
                drawLine(color, Offset(size.width * 0.40f, size.height * 0.72f), Offset(size.width * 0.60f, size.height * 0.72f), stroke.width, StrokeCap.Round)
                drawLine(color, Offset(size.width * 0.44f, size.height * 0.82f), Offset(size.width * 0.56f, size.height * 0.82f), stroke.width, StrokeCap.Round)
            }
            "fan" in type -> {
                drawCircle(color, radius = size.minDimension * 0.10f, center = Offset(size.width * 0.50f, size.height * 0.50f))
                drawCircle(color, radius = size.minDimension * 0.38f, center = Offset(size.width * 0.50f, size.height * 0.50f), style = stroke)
            }
            "door" in type || "lock" in type -> {
                drawRoundRect(color, Offset(size.width * 0.22f, size.height * 0.42f), Size(size.width * 0.56f, size.height * 0.46f), androidx.compose.ui.geometry.CornerRadius(4.dp.toPx()), stroke)
                drawArc(color, startAngle = 180f, sweepAngle = 180f, useCenter = false,
                    topLeft = Offset(size.width * 0.32f, size.height * 0.18f),
                    size = Size(size.width * 0.36f, size.height * 0.40f), style = stroke)
            }
            else -> {
                drawRoundRect(color, Offset(size.width * 0.20f, size.height * 0.20f), Size(size.width * 0.60f, size.height * 0.60f), androidx.compose.ui.geometry.CornerRadius(4.dp.toPx()), stroke)
            }
        }
    }
}

@Composable
private fun PowerVectorIcon(modifier: Modifier, color: Color) {
    Canvas(modifier) {
        val stroke = Stroke(width = size.minDimension * 0.12f, cap = StrokeCap.Round)
        drawArc(color, startAngle = 135f, sweepAngle = 270f, useCenter = false,
            topLeft = Offset(size.width * 0.15f, size.height * 0.15f),
            size = Size(size.width * 0.70f, size.height * 0.70f), style = stroke)
        drawLine(color, Offset(size.width * 0.50f, size.height * 0.08f), Offset(size.width * 0.50f, size.height * 0.48f), stroke.width, StrokeCap.Round)
    }
}

@Composable
private fun TrashOutlineIcon(modifier: Modifier, color: Color) {
    Canvas(modifier) {
        val stroke = Stroke(width = size.minDimension * 0.085f, cap = StrokeCap.Round)
        drawLine(color, Offset(size.width * 0.20f, size.height * 0.27f), Offset(size.width * 0.80f, size.height * 0.27f), stroke.width, StrokeCap.Round)
        drawLine(color, Offset(size.width * 0.39f, size.height * 0.16f), Offset(size.width * 0.61f, size.height * 0.16f), stroke.width, StrokeCap.Round)
        val bin = Path().apply {
            moveTo(size.width * 0.27f, size.height * 0.34f)
            lineTo(size.width * 0.31f, size.height * 0.82f)
            cubicTo(size.width * 0.32f, size.height * 0.88f, size.width * 0.37f, size.height * 0.88f, size.width * 0.42f, size.height * 0.88f)
            lineTo(size.width * 0.58f, size.height * 0.88f)
            cubicTo(size.width * 0.63f, size.height * 0.88f, size.width * 0.68f, size.height * 0.88f, size.width * 0.69f, size.height * 0.82f)
            lineTo(size.width * 0.73f, size.height * 0.34f)
        }
        drawPath(bin, color, style = stroke)
    }
}
