package com.android.smarthome.gateway.ui

import android.graphics.Bitmap
import androidx.activity.compose.BackHandler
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
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.android.smarthome.data.*
import com.android.smarthome.R
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

private enum class TopTab(val label: String, val symbol: String) {
    HOME("Trang chủ", "⌂"), ROOMS("Phòng", "▦"), NOTIFICATIONS("Thông báo", "●"), ACCOUNT("Tôi", "")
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
    cameraBitmap: Bitmap?,
    gatewayStatus: String,
    firebaseStatus: String,
    onLogout: () -> Unit
) {
    var state by remember { mutableStateOf(controller.state) }
    var tab by remember { mutableStateOf(TopTab.HOME) }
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

    SmartHomeTheme {
        Scaffold(
            containerColor = SmartHomeColors.Background,
            bottomBar = {
                if (route == Route.Root) {
                    LiquidGlassNavigation(tab) { tab = it }
                }
            }
        ) { padding ->
            Box(Modifier.fillMaxSize().padding(padding)) {
                when (val current = route) {
                    Route.Root -> when (tab) {
                        TopTab.HOME -> HomeScreen(state, controller, { open(Route.NodeDetail(it)) }, { open(Route.Camera) })
                        TopTab.ROOMS -> RoomsScreen(state) { open(Route.RoomDetail(it)) }
                        TopTab.NOTIFICATIONS -> NotificationsScreen(state)
                        TopTab.ACCOUNT -> AccountScreen(state, { open(Route.ManageHomes) }, onLogout)
                    }
                    Route.ManageHomes -> ManageHomesScreen(state, controller, { backStack.removeAt(backStack.lastIndex) },
                        { open(Route.CreateHome) }, { open(Route.JoinHome) })
                    Route.CreateHome -> CreateHomeScreen(controller) { backStack.removeAt(backStack.lastIndex) }
                    Route.JoinHome -> JoinHomeScreen(controller) { backStack.removeAt(backStack.lastIndex) }
                    is Route.RoomDetail -> RoomDetailScreen(current.id, state, controller) { backStack.removeAt(backStack.lastIndex) }
                    is Route.NodeDetail -> NodeDetailsScreen(current.id, state, controller) { backStack.removeAt(backStack.lastIndex) }
                    Route.Camera -> CameraScreen(state, controller, cameraBitmap, gatewayStatus, firebaseStatus) {
                        backStack.removeAt(backStack.lastIndex)
                    }
                }
            }
        }
    }
}

@Composable
private fun LiquidGlassNavigation(selected: TopTab, select: (TopTab) -> Unit) {
    Box(
        Modifier
            .fillMaxWidth()
            .background(Color.Transparent)
            .navigationBarsPadding()
            .padding(horizontal = 14.dp, vertical = 10.dp)
    ) {
        Row(
            Modifier
                .fillMaxWidth()
                .clip(RoundedCornerShape(30.dp))
                .background(
                    Brush.linearGradient(
                        listOf(
                            SmartHomeColors.CardAlt.copy(alpha = 0.94f),
                            Color(0xFF272422).copy(alpha = 0.90f),
                            SmartHomeColors.Card.copy(alpha = 0.96f)
                        )
                    )
                )
                .border(
                    1.dp,
                    Brush.linearGradient(
                        listOf(
                            Color.White.copy(alpha = 0.28f),
                            SmartHomeColors.Accent.copy(alpha = 0.20f),
                            Color.White.copy(alpha = 0.08f)
                        )
                    ),
                    RoundedCornerShape(30.dp)
                )
                .padding(6.dp),
            horizontalArrangement = Arrangement.spacedBy(3.dp)
        ) {
            TopTab.entries.forEach { item ->
                val active = selected == item
                val contentColor = if (active) SmartHomeColors.TextPrimary
                    else SmartHomeColors.TextSecondary.copy(alpha = 0.78f)
                Column(
                    Modifier
                        .weight(1f)
                        .clip(RoundedCornerShape(24.dp))
                        .background(
                            if (active) Brush.linearGradient(
                                listOf(
                                    Color.White.copy(alpha = 0.18f),
                                    SmartHomeColors.Accent.copy(alpha = 0.14f)
                                )
                            ) else Brush.linearGradient(listOf(Color.Transparent, Color.Transparent))
                        )
                        .border(
                            width = 1.dp,
                            color = if (active) Color.White.copy(alpha = 0.22f) else Color.Transparent,
                            shape = RoundedCornerShape(24.dp)
                        )
                        .clickable { select(item) }
                        .padding(vertical = 8.dp),
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.spacedBy(2.dp)
                ) {
                    NavigationOutlineIcon(item, Modifier.size(23.dp), contentColor)
                    Text(
                        item.label,
                        color = contentColor,
                        fontSize = 10.sp,
                        fontWeight = if (active) FontWeight.SemiBold else FontWeight.Normal,
                        maxLines = 1
                    )
                }
            }
        }
    }
}

@Composable
private fun NavigationOutlineIcon(tab: TopTab, modifier: Modifier, color: Color) {
    if (tab == TopTab.ACCOUNT) {
        PersonOutlineIcon(modifier, color)
        return
    }
    Canvas(modifier) {
        val stroke = Stroke(width = size.minDimension * 0.085f, cap = StrokeCap.Round)
        when (tab) {
            TopTab.HOME -> {
                val house = Path().apply {
                    moveTo(size.width * 0.14f, size.height * 0.48f)
                    lineTo(size.width * 0.50f, size.height * 0.16f)
                    lineTo(size.width * 0.86f, size.height * 0.48f)
                    lineTo(size.width * 0.79f, size.height * 0.48f)
                    lineTo(size.width * 0.79f, size.height * 0.84f)
                    lineTo(size.width * 0.21f, size.height * 0.84f)
                    lineTo(size.width * 0.21f, size.height * 0.48f)
                    close()
                }
                drawPath(house, color, style = stroke)
            }
            TopTab.ROOMS -> {
                val cell = size.minDimension * 0.27f
                val gap = size.minDimension * 0.12f
                val start = (size.minDimension - cell * 2f - gap) / 2f
                listOf(
                    Offset(start, start), Offset(start + cell + gap, start),
                    Offset(start, start + cell + gap), Offset(start + cell + gap, start + cell + gap)
                ).forEach {
                    drawRoundRect(color, it, Size(cell, cell),
                        cornerRadius = androidx.compose.ui.geometry.CornerRadius(cell * 0.22f), style = stroke)
                }
            }
            TopTab.NOTIFICATIONS -> {
                val bell = Path().apply {
                    moveTo(size.width * 0.24f, size.height * 0.68f)
                    cubicTo(size.width * 0.31f, size.height * 0.58f, size.width * 0.31f, size.height * 0.48f, size.width * 0.31f, size.height * 0.38f)
                    cubicTo(size.width * 0.31f, size.height * 0.14f, size.width * 0.69f, size.height * 0.14f, size.width * 0.69f, size.height * 0.38f)
                    cubicTo(size.width * 0.69f, size.height * 0.48f, size.width * 0.69f, size.height * 0.58f, size.width * 0.76f, size.height * 0.68f)
                    close()
                }
                drawPath(bell, color, style = stroke)
                drawArc(color, 10f, 160f, false,
                    topLeft = Offset(size.width * 0.40f, size.height * 0.67f),
                    size = Size(size.width * 0.20f, size.height * 0.16f), style = stroke)
            }
            TopTab.ACCOUNT -> Unit
        }
    }
}

@Composable
fun OnboardingScreen(onContinue: () -> Unit) {
    SmartHomeTheme {
        Box(Modifier.fillMaxSize().background(SmartHomeColors.Background)) {
            Image(
                painter = painterResource(R.drawable.onboarding_house),
                contentDescription = null,
                modifier = Modifier.fillMaxSize(),
                contentScale = ContentScale.Crop
            )
            Box(
                Modifier.fillMaxSize().background(
                    Brush.verticalGradient(
                        0f to Color.Black.copy(alpha = 0.48f),
                        0.46f to Color.Transparent,
                        0.78f to Color.Black.copy(alpha = 0.22f),
                        1f to Color.Black.copy(alpha = 0.72f)
                    )
                )
            )
            Column(
                Modifier.fillMaxSize().safeDrawingPadding().padding(horizontal = 24.dp, vertical = 28.dp),
                verticalArrangement = Arrangement.SpaceBetween
            ) {
                Column(Modifier.padding(top = 30.dp)) {
                    Text(
                        "Your Smart Home\nComfort Starts\nHere",
                        color = Color.White,
                        fontSize = 38.sp,
                        lineHeight = 42.sp,
                        fontWeight = FontWeight.Light
                    )
                    Text(
                        "VIBON  /  SMART LIVING",
                        color = Color.White.copy(alpha = 0.72f),
                        fontSize = 11.sp,
                        letterSpacing = 2.sp,
                        modifier = Modifier.padding(top = 14.dp)
                    )
                }
                Row(
                    Modifier
                        .fillMaxWidth()
                        .height(58.dp)
                        .clip(RoundedCornerShape(30.dp))
                        .background(Color.White.copy(alpha = 0.10f))
                        .border(1.dp, Color.White.copy(alpha = 0.72f), RoundedCornerShape(30.dp))
                        .clickable(onClick = onContinue)
                        .padding(horizontal = 9.dp),
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Box(
                        Modifier.size(40.dp).clip(CircleShape)
                            .background(Color.White.copy(alpha = 0.12f))
                            .border(1.dp, Color.White.copy(alpha = 0.42f), CircleShape),
                        contentAlignment = Alignment.Center
                    ) {
                        NavigationOutlineIcon(TopTab.HOME, Modifier.size(19.dp), SmartHomeColors.Accent)
                    }
                    Text(
                        "Get Started",
                        color = SmartHomeColors.Accent,
                        fontSize = 14.sp,
                        modifier = Modifier.weight(1f),
                        textAlign = androidx.compose.ui.text.style.TextAlign.Center
                    )
                    Text("››", color = SmartHomeColors.Accent, fontSize = 20.sp, modifier = Modifier.padding(end = 9.dp))
                }
            }
        }
    }
}

@Composable
fun AuthContent(
    onPasswordSubmit: (Boolean, String, String) -> Unit,
    onProvider: (String) -> Unit,
    onPreview: (() -> Unit)? = null,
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
                    0f to Color.Black.copy(alpha = 0.18f),
                    0.34f to Color.Black.copy(alpha = 0.32f),
                    1f to Color.Black.copy(alpha = 0.78f)
                )
            )
        )
        Column(
            Modifier.fillMaxSize().safeDrawingPadding().verticalScroll(rememberScrollState())
                .padding(horizontal = 26.dp, vertical = 28.dp),
            horizontalAlignment = Alignment.CenterHorizontally
        ) {
            Spacer(Modifier.height(82.dp))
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
                modifier = Modifier.fillMaxWidth().height(54.dp),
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
            onPreview?.let { preview ->
                TextButton(onClick = preview, enabled = !loading) {
                    Text("Xem trước giao diện (Debug)", color = Color.White.copy(alpha = 0.70f))
                }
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

@Composable
private fun HomeScreen(
    state: SmartHomeController.State,
    controller: SmartHomeController,
    onNode: (String) -> Unit,
    onCamera: () -> Unit
) {
    val snapshot = state.homeState.snapshot
    var selectedRoom by remember(snapshot) { mutableStateOf<String?>(null) }
    var addRoom by remember { mutableStateOf(false) }
    var addDevice by remember { mutableStateOf(false) }
    val nodes = snapshot?.nodes.orEmpty().filter { selectedRoom == null || it.roomId == selectedRoom }
    ScreenColumn {
        ScreenHeader(snapshot?.home?.displayName ?: "Ngôi nhà của bạn", "Tổng quan hôm nay")
        if (state.homeState.status == LoadStatus.LOADING) LinearProgressIndicator(Modifier.fillMaxWidth())
        if (snapshot == null) EmptyState(state.homeState.message ?: "Chưa có dữ liệu nhà")
        else {
            LazyRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                item { FilterPill("Tất cả", selectedRoom == null) { selectedRoom = null } }
                items(snapshot.rooms) { room -> FilterPill(room.label, selectedRoom == room.roomId) { selectedRoom = room.roomId } }
                item { FilterPill("＋ Phòng", false) { addRoom = true } }
            }
            SectionTitle("Cảm biến")
            val metrics = latestMetrics(nodes)
            if (metrics.isEmpty()) EmptyState("Chưa có telemetry") else LazyRow(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                items(metrics.entries.toList()) { (key, metric) -> MetricCard(key, metric) }
            }
            SectionTitle("Cửa & an ninh")
            nodes.filter { it.nodeType.contains("door") || it.nodeType.contains("lock") }.forEach { node ->
                DoorCard(node) { action -> controller.sendCommand(node.nodeId, action) }
            }
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically) {
                SectionTitle("Thiết bị · ${nodes.size}")
                TextButton(onClick = { addDevice = true }) { Text("＋ Thêm") }
            }
            nodes.forEach { node -> DeviceCard(node, { onNode(node.nodeId) },
                { controller.sendCommand(node.nodeId, DeviceActions.TOGGLE) },
                { controller.deleteDevice(node.nodeId, node.label) }) }
            if (selectedRoom != null) {
                OutlinedButton({ controller.deleteRoom(selectedRoom!!) }, Modifier.fillMaxWidth(),
                    colors = ButtonDefaults.outlinedButtonColors(contentColor = SmartHomeColors.Danger)) {
                    Text("Xóa phòng đang chọn")
                }
            }
            OutlinedButton(onClick = onCamera, Modifier.fillMaxWidth()) { Text("Mở trung tâm camera") }
            state.commandMessage?.let { StatusMessage(it, controller::clearCommandMessage) }
        }
    }
    if (addRoom) AddRoomDialog({ addRoom = false }) { controller.addRoom(it); addRoom = false }
    if (addDevice) AddDeviceDialog(snapshot?.rooms.orEmpty(), { addDevice = false }) { label, room, type ->
        controller.addDevice(label, room, type); addDevice = false
    }
}

@Composable
private fun RoomsScreen(state: SmartHomeController.State, onRoom: (String) -> Unit) {
    val snapshot = state.homeState.snapshot
    val rooms = snapshot?.rooms.orEmpty()
    Column(Modifier.fillMaxSize().background(SmartHomeColors.Background)) {
        Column(Modifier.padding(horizontal = 20.dp, vertical = 22.dp)) {
            ScreenHeader("Phòng", snapshot?.home?.displayName ?: "Chưa chọn nhà")
        }
        if (rooms.isEmpty()) {
            EmptyState("Chưa có phòng nào")
        } else {
            LazyVerticalGrid(
                columns = GridCells.Fixed(2),
                modifier = Modifier.fillMaxSize(),
                contentPadding = PaddingValues(start = 16.dp, end = 16.dp, bottom = 18.dp),
                horizontalArrangement = Arrangement.spacedBy(10.dp),
                verticalArrangement = Arrangement.spacedBy(10.dp)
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
            .aspectRatio(0.82f)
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
                        0f to Color.Black.copy(alpha = 0.58f),
                        0.48f to Color.Transparent,
                        1f to Color.Black.copy(alpha = 0.30f)
                    )
                )
        )
        Column(Modifier.align(Alignment.TopStart).padding(16.dp)) {
            Text(label, color = Color.White, fontSize = 22.sp, fontWeight = FontWeight.Bold)
            Text("$deviceCount thiết bị", color = Color.White.copy(alpha = 0.84f), fontSize = 14.sp)
        }
        Box(
            Modifier
                .align(Alignment.TopEnd)
                .padding(12.dp)
                .size(43.dp)
                .clip(CircleShape)
                .background(Color(0xFF292724).copy(alpha = 0.72f))
                .border(1.dp, Color.White.copy(alpha = 0.18f), CircleShape),
            contentAlignment = Alignment.Center
        ) {
            NavigationOutlineIcon(TopTab.HOME, Modifier.size(22.dp), SmartHomeColors.Accent)
        }
    }
}

@Composable
private fun RoomDetailScreen(id: String, state: SmartHomeController.State, controller: SmartHomeController, back: () -> Unit) {
    val snapshot = state.homeState.snapshot
    val room = snapshot?.rooms?.firstOrNull { it.roomId == id }
    val nodes = snapshot?.nodes.orEmpty().filter { it.roomId == id }
    ScreenColumn {
        BackHeader(room?.label ?: "Không tìm thấy phòng", back)
        val camera = nodes.firstOrNull { it.nodeType == "camera" }
        SmartCard(Modifier.fillMaxWidth().height(170.dp), color = Color(0xFF111111)) {
            Text("CAMERA", color = SmartHomeColors.Accent, fontSize = 11.sp)
            Spacer(Modifier.weight(1f))
            Text(camera?.label ?: "Chưa có camera trong phòng này", fontWeight = FontWeight.Bold)
            Text(camera?.status.orEmpty(), color = SmartHomeColors.TextSecondary)
        }
        SectionTitle("Thiết bị · ${nodes.size}")
        nodes.forEach { node -> DeviceCard(node, {},
            { controller.sendCommand(node.nodeId, DeviceActions.TOGGLE) },
            { controller.deleteDevice(node.nodeId, node.label) }) }
    }
}

@Composable
private fun NodeDetailsScreen(id: String, state: SmartHomeController.State, controller: SmartHomeController, back: () -> Unit) {
    val node = state.homeState.snapshot?.nodes?.firstOrNull { it.nodeId == id }
    ScreenColumn {
        BackHeader(node?.label ?: "Node details", back)
        if (node == null) EmptyState("Node không tồn tại hoặc chưa được tải") else {
            SmartCard(Modifier.fillMaxWidth()) {
                DetailLine("Node ID", node.nodeId); DetailLine("Type", node.nodeType)
                DetailLine("Room", node.roomId); DetailLine("Schema", node.schemaVersion.toString())
                DetailLine("Status", node.status); DetailLine("Readings", node.readings.size.toString())
            }
            SectionTitle("Latest telemetry")
            node.latestReading?.metrics?.forEach { (key, value) -> MetricCard(key, value) }
                ?: EmptyState("No telemetry has been received")
            SectionTitle("Device actions")
            if (node.actions.isEmpty()) EmptyState("No actions are declared by this node descriptor")
            node.actions.forEach { action -> OutlinedButton({ controller.sendCommand(node.nodeId, action) }, Modifier.fillMaxWidth()) { Text(action) } }
        }
    }
}

@Composable
private fun CameraScreen(
    state: SmartHomeController.State,
    controller: SmartHomeController,
    bitmap: Bitmap?,
    gateway: String,
    firebase: String,
    back: () -> Unit
) {
    val snapshot = state.homeState.snapshot
    val camera = snapshot?.nodes?.firstOrNull { it.nodeType == "camera" }
    ScreenColumn {
        BackHeader("Camera", back)
        Box(Modifier.fillMaxWidth().aspectRatio(16 / 9f).clip(RoundedCornerShape(20.dp)).background(Color.Black),
            contentAlignment = Alignment.Center) {
            if (bitmap != null) Image(bitmap.asImageBitmap(), "Live camera", Modifier.fillMaxSize())
            else Text("No live RTSP camera feed", color = SmartHomeColors.TextSecondary)
        }
        Text("Gateway: $gateway  ·  Firebase: $firebase", color = SmartHomeColors.TextSecondary, fontSize = 12.sp)
        DetectionToggle("Phát hiện té ngã", camera, DeviceActions.ENABLE_FALL_DETECTION,
            DeviceActions.DISABLE_FALL_DETECTION, controller)
        DetectionToggle("Phát hiện người", camera, DeviceActions.ENABLE_HUMAN_DETECTION,
            DeviceActions.DISABLE_HUMAN_DETECTION, controller)
        SectionTitle("Lịch sử phát hiện")
        if (snapshot?.detectionEvents.isNullOrEmpty()) EmptyState("Chưa có sự kiện phát hiện")
        snapshot?.detectionEvents.orEmpty().forEach { DetectionRow(it) }
    }
}

@Composable
private fun NotificationsScreen(state: SmartHomeController.State) {
    val snapshot = state.homeState.snapshot
    val notifications = buildList<Pair<Long, Pair<String, String>>> {
        snapshot?.accessEvents.orEmpty().forEach { add(it.timestampEpochMs to ("Truy cập ${it.result}" to "${it.roomId} · ${it.credentialType}")) }
        snapshot?.detectionEvents.orEmpty().forEach { add(it.timestampEpochMs to (it.className to "Camera ${it.cameraNodeId} · ${it.roomId}")) }
    }.sortedByDescending { it.first }
    ScreenColumn {
        ScreenHeader("Thông báo", snapshot?.home?.displayName ?: "Sự kiện an ninh")
        if (notifications.isEmpty()) EmptyState("Không có thông báo mới")
        notifications.forEach { (time, detail) -> EventRow(detail.first, detail.second, time) }
    }
}

@Composable
private fun AccountScreen(state: SmartHomeController.State, manage: () -> Unit, logout: () -> Unit) {
    ScreenColumn {
        ScreenHeader("Tài khoản", "Thông tin và cài đặt")
        SmartCard(Modifier.fillMaxWidth()) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                ProfileAvatar()
                Column(Modifier.padding(start = 14.dp)) {
                    Text(state.authUser?.email ?: "Smart Home User", fontWeight = FontWeight.Bold)
                    Text(state.authUser?.uid.orEmpty(), color = SmartHomeColors.TextSecondary, fontSize = 12.sp)
                }
            }
        }
        SmartCard(Modifier.fillMaxWidth().clickable(onClick = manage)) {
            Text("⌂  Quản lý nhà", fontSize = 17.sp, fontWeight = FontWeight.SemiBold)
            Text("Chọn, tạo, tham gia hoặc xóa nhà", color = SmartHomeColors.TextSecondary)
        }
        OutlinedButton(logout, Modifier.fillMaxWidth(), colors = ButtonDefaults.outlinedButtonColors(contentColor = SmartHomeColors.Danger)) {
            Text("Đăng xuất")
        }
    }
}

@Composable
private fun ProfileAvatar() {
    Box(
        Modifier
            .size(58.dp)
            .clip(CircleShape)
            .background(SmartHomeColors.Accent),
        contentAlignment = Alignment.Center
    ) {
        PersonOutlineIcon(Modifier.size(32.dp), SmartHomeColors.Background)
    }
}

@Composable
private fun PersonOutlineIcon(modifier: Modifier, color: Color) {
    Canvas(modifier) {
        val strokeWidth = size.minDimension * 0.105f
        drawCircle(
            color = color,
            radius = size.minDimension * 0.17f,
            center = center.copy(y = size.height * 0.30f),
            style = Stroke(width = strokeWidth)
        )
        val shoulders = Path().apply {
            moveTo(size.width * 0.18f, size.height * 0.85f)
            lineTo(size.width * 0.18f, size.height * 0.72f)
            cubicTo(
                size.width * 0.18f, size.height * 0.55f,
                size.width * 0.34f, size.height * 0.50f,
                size.width * 0.50f, size.height * 0.50f
            )
            cubicTo(
                size.width * 0.66f, size.height * 0.50f,
                size.width * 0.82f, size.height * 0.55f,
                size.width * 0.82f, size.height * 0.72f
            )
            lineTo(size.width * 0.82f, size.height * 0.85f)
            close()
        }
        drawPath(
            path = shoulders,
            color = color,
            style = Stroke(width = strokeWidth, cap = StrokeCap.Round)
        )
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
    var invite by remember { mutableStateOf<String?>(null) }
    var confirmDelete by remember { mutableStateOf(false) }
    ScreenColumn {
        BackHeader("Quản lý nhà", back)
        Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
            Button(create, Modifier.weight(1f)) { Text("＋ Tạo nhà") }
            OutlinedButton(join, Modifier.weight(1f)) { Text("Nhập mã mời") }
        }
        state.homes.forEach { home ->
            SmartCard(Modifier.fillMaxWidth().clickable { controller.selectHome(home.homeId) },
                color = if (home.homeId == state.selectedHomeId) SmartHomeColors.AccentSoft else SmartHomeColors.Card) {
                Text(home.name, fontWeight = FontWeight.Bold)
                Text(home.homeId, color = SmartHomeColors.TextSecondary, fontSize = 12.sp)
            }
        }
        OutlinedButton({ controller.createInvite { code, _ -> invite = code } }, Modifier.fillMaxWidth()) { Text("Tạo mã mời") }
        OutlinedButton({ confirmDelete = true }, Modifier.fillMaxWidth(),
            colors = ButtonDefaults.outlinedButtonColors(contentColor = SmartHomeColors.Danger)) { Text("Xóa nhà đang chọn") }
        invite?.let { StatusMessage("Mã mời: $it") { invite = null } }
    }
    if (confirmDelete) AlertDialog(
        onDismissRequest = { confirmDelete = false }, title = { Text("Xóa nhà?") },
        text = { Text("Chỉ chủ nhà mới có thể xóa. Thao tác này không thể hoàn tác.") },
        confirmButton = { TextButton({ controller.deleteSelectedOwnedHome { _, _ -> }; confirmDelete = false }) { Text("Xóa") } },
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
            Modifier.fillMaxWidth(), enabled = name.isNotBlank()) { Text("Tạo nhà") }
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
            Modifier.fillMaxWidth(), enabled = code.isNotBlank()) { Text("Tham gia") }
    }
}

@Composable
private fun AddRoomDialog(dismiss: () -> Unit, submit: (String) -> Unit) {
    var value by remember { mutableStateOf("") }
    AlertDialog(onDismissRequest = dismiss, title = { Text("Thêm phòng") },
        text = { OutlinedTextField(value, { value = it }, label = { Text("Tên phòng") }) },
        confirmButton = { TextButton({ submit(value) }, enabled = value.isNotBlank()) { Text("Lưu") } },
        dismissButton = { TextButton(dismiss) { Text("Hủy") } })
}

@Composable
private fun AddDeviceDialog(rooms: List<RoomSummary>, dismiss: () -> Unit, submit: (String, String, String) -> Unit) {
    var name by remember { mutableStateOf("") }; var room by remember { mutableStateOf(rooms.firstOrNull()?.roomId.orEmpty()) }
    var type by remember { mutableStateOf("light") }
    AlertDialog(onDismissRequest = dismiss, title = { Text("Thêm thiết bị") }, text = {
        Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
            FormField("Tên thiết bị", name) { name = it }
            Text("Phòng", color = SmartHomeColors.TextSecondary)
            LazyRow(horizontalArrangement = Arrangement.spacedBy(6.dp)) { items(rooms) { FilterPill(it.label, room == it.roomId) { room = it.roomId } } }
            Text("Loại", color = SmartHomeColors.TextSecondary)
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
    }, confirmButton = { TextButton({ submit(name, room, type) }, enabled = name.isNotBlank() && room.isNotBlank()) { Text("Thêm") } },
        dismissButton = { TextButton(dismiss) { Text("Hủy") } })
}

@Composable private fun ScreenColumn(content: @Composable ColumnScope.() -> Unit) = LazyColumn(
    Modifier.fillMaxSize().background(SmartHomeColors.Background).padding(horizontal = 20.dp),
    contentPadding = PaddingValues(vertical = 22.dp), verticalArrangement = Arrangement.spacedBy(12.dp), content = { item { Column(verticalArrangement = Arrangement.spacedBy(12.dp), content = content) } }
)
@Composable private fun ScreenHeader(title: String, subtitle: String) { Text(title, fontSize = 30.sp, fontWeight = FontWeight.Bold); Text(subtitle, color = SmartHomeColors.TextSecondary) }
@Composable private fun BackHeader(title: String, back: () -> Unit) { Row(verticalAlignment = Alignment.CenterVertically) { TextButton(back) { Text("←") }; Text(title, fontSize = 25.sp, fontWeight = FontWeight.Bold) } }
@Composable private fun SectionTitle(text: String) = Text(text, fontSize = 18.sp, fontWeight = FontWeight.Bold, modifier = Modifier.padding(top = 8.dp))
@Composable private fun SmartCard(modifier: Modifier = Modifier, color: Color = SmartHomeColors.Card, content: @Composable ColumnScope.() -> Unit) = Column(modifier.clip(RoundedCornerShape(20.dp)).background(color).border(1.dp, SmartHomeColors.Stroke, RoundedCornerShape(20.dp)).padding(16.dp), content = content)
@Composable private fun EmptyState(text: String) = Box(Modifier.fillMaxWidth().clip(RoundedCornerShape(16.dp)).background(SmartHomeColors.Card).padding(22.dp), contentAlignment = Alignment.Center) { Text(text, color = SmartHomeColors.TextSecondary) }
@Composable private fun FilterPill(text: String, selected: Boolean, click: () -> Unit) = Text(text, Modifier.clip(CircleShape).background(if (selected) SmartHomeColors.Accent else SmartHomeColors.CardAlt).clickable(onClick = click).padding(horizontal = 14.dp, vertical = 9.dp), color = if (selected) SmartHomeColors.Background else SmartHomeColors.TextPrimary, maxLines = 1)
@Composable private fun FormField(label: String, value: String, change: (String) -> Unit) = OutlinedTextField(value, change, label = { Text(label) }, modifier = Modifier.fillMaxWidth(), singleLine = true)
@Composable private fun MetricCard(key: String, metric: MetricReading) = SmartCard(Modifier.width(150.dp)) { Text(metric.value?.let { String.format(Locale.US, "%.1f %s", it, metric.unit) } ?: "—", fontSize = 22.sp, color = SmartHomeColors.Accent, fontWeight = FontWeight.Bold); Text(key, color = SmartHomeColors.TextSecondary, maxLines = 1) }
@Composable
private fun DeviceCard(node: NodeSummary, click: () -> Unit, toggle: () -> Unit, delete: () -> Unit) =
    SmartCard(Modifier.fillMaxWidth().clickable(onClick = click)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Box(
                Modifier.size(46.dp).clip(CircleShape).background(SmartHomeColors.AccentSoft),
                contentAlignment = Alignment.Center
            ) { Text(deviceSymbol(node.nodeType), fontSize = 22.sp) }
            Column(Modifier.weight(1f).padding(horizontal = 12.dp)) {
                Text(node.label, fontWeight = FontWeight.Bold, maxLines = 1, overflow = TextOverflow.Ellipsis)
                Text("${node.nodeType} · ${node.status}", color = SmartHomeColors.TextSecondary, fontSize = 12.sp)
            }
            Box(
                Modifier.size(40.dp).clip(CircleShape).clickable(onClick = delete),
                contentAlignment = Alignment.Center
            ) {
                TrashOutlineIcon(Modifier.size(22.dp), SmartHomeColors.Danger)
            }
            if (DeviceActions.TOGGLE in node.actions) Switch(false, { toggle() })
        }
    }

@Composable
private fun TrashOutlineIcon(modifier: Modifier, color: Color) {
    Canvas(modifier) {
        val stroke = Stroke(width = size.minDimension * 0.085f, cap = StrokeCap.Round)
        drawLine(
            color,
            Offset(size.width * 0.20f, size.height * 0.27f),
            Offset(size.width * 0.80f, size.height * 0.27f),
            strokeWidth = stroke.width,
            cap = StrokeCap.Round
        )
        drawLine(
            color,
            Offset(size.width * 0.39f, size.height * 0.16f),
            Offset(size.width * 0.61f, size.height * 0.16f),
            strokeWidth = stroke.width,
            cap = StrokeCap.Round
        )
        val bin = Path().apply {
            moveTo(size.width * 0.27f, size.height * 0.34f)
            lineTo(size.width * 0.31f, size.height * 0.82f)
            cubicTo(
                size.width * 0.32f, size.height * 0.88f,
                size.width * 0.37f, size.height * 0.88f,
                size.width * 0.42f, size.height * 0.88f
            )
            lineTo(size.width * 0.58f, size.height * 0.88f)
            cubicTo(
                size.width * 0.63f, size.height * 0.88f,
                size.width * 0.68f, size.height * 0.88f,
                size.width * 0.69f, size.height * 0.82f
            )
            lineTo(size.width * 0.73f, size.height * 0.34f)
        }
        drawPath(bin, color, style = stroke)
        drawLine(color, Offset(size.width * 0.43f, size.height * 0.45f),
            Offset(size.width * 0.44f, size.height * 0.74f), stroke.width, StrokeCap.Round)
        drawLine(color, Offset(size.width * 0.57f, size.height * 0.45f),
            Offset(size.width * 0.56f, size.height * 0.74f), stroke.width, StrokeCap.Round)
    }
}
@Composable private fun DoorCard(node: NodeSummary, action: (String) -> Unit) = SmartCard(Modifier.fillMaxWidth()) { Row(verticalAlignment = Alignment.CenterVertically) { Text("▣", fontSize = 28.sp, color = SmartHomeColors.Accent); Column(Modifier.weight(1f).padding(start = 12.dp)) { Text(node.label, fontWeight = FontWeight.Bold); Text(node.status, color = SmartHomeColors.TextSecondary) }; Button({ action(if (DeviceActions.UNLOCK in node.actions) DeviceActions.UNLOCK else DeviceActions.LOCK) }) { Text(if (DeviceActions.UNLOCK in node.actions) "Mở" else "Khóa") } } }
@Composable private fun DetailLine(label: String, value: String) = Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) { Text(label, color = SmartHomeColors.TextSecondary); Text(value, fontWeight = FontWeight.SemiBold) }
@Composable private fun DetectionRow(event: DetectionEvent) = EventRow(event.className, "${event.roomId} · ${(event.confidence * 100).toInt()}%", event.timestampEpochMs)
@Composable private fun EventRow(title: String, detail: String, time: Long) = SmartCard(Modifier.fillMaxWidth()) { Row { Box(Modifier.size(10.dp).clip(CircleShape).background(SmartHomeColors.Accent).align(Alignment.CenterVertically)); Column(Modifier.weight(1f).padding(start = 12.dp)) { Text(title, fontWeight = FontWeight.Bold); Text(detail, color = SmartHomeColors.TextSecondary, fontSize = 12.sp) }; Text(formatTime(time), color = SmartHomeColors.TextSecondary, fontSize = 11.sp) } }
@Composable private fun StatusMessage(text: String, dismiss: () -> Unit = {}) = SmartCard(Modifier.fillMaxWidth(), SmartHomeColors.AccentSoft) { Row { Text(text, Modifier.weight(1f)); if (dismiss !== {}) Text("×", Modifier.clickable(onClick = dismiss)) } }
@Composable private fun DetectionToggle(label: String, node: NodeSummary?, enable: String, disable: String, controller: SmartHomeController) { var checked by remember(node) { mutableStateOf(false) }; SmartCard(Modifier.fillMaxWidth()) { Row(verticalAlignment = Alignment.CenterVertically) { Column(Modifier.weight(1f)) { Text(label, fontWeight = FontWeight.Bold); Text(if (node == null) "Không có camera" else "Điều khiển qua gateway", color = SmartHomeColors.TextSecondary, fontSize = 12.sp) }; Switch(checked, { checked = it; node?.let { controller.sendCommand(it.nodeId, if (checked) enable else disable) } }, enabled = node != null && (enable in node.actions || disable in node.actions)) } } }
private fun latestMetrics(nodes: List<NodeSummary>): Map<String, MetricReading> = linkedMapOf<String, MetricReading>().apply { nodes.mapNotNull { it.latestReading }.forEach { putAll(it.metrics) } }
private fun formatTime(value: Long) = if (value <= 0) "—" else SimpleDateFormat("HH:mm · dd/MM", Locale.getDefault()).format(Date(value))
private fun deviceSymbol(type: String) = when { "light" in type -> "✦"; "fan" in type -> "✺"; "camera" in type -> "◉"; "door" in type || "lock" in type -> "▣"; else -> "◆" }
private fun roomImage(label: String) = when {
    label.contains("bếp", true) || label.contains("kitchen", true) -> R.drawable.room_kitchen
    label.contains("ngủ", true) || label.contains("bed", true) -> R.drawable.room_bedroom
    label.contains("tắm", true) || label.contains("bath", true) -> R.drawable.room_bathroom
    else -> R.drawable.room_living
}
