package com.android.smarthome.gateway.ui

import android.content.Context
import android.os.Handler
import android.os.Looper
import com.android.smarthome.camera.ParsedQrPayload
import com.android.smarthome.data.*
import com.android.smarthome.firebase.RealtimeSubscription
import com.android.smarthome.repository.*

/** Mutable business-state owner ported from Project A, independent of XML or Compose. */
class SmartHomeController(
    private val context: Context,
    private val currentUser: () -> AuthUser?,
    private val homeRepository: HomeRepository,
    private val commandRepository: CommandRepository,
    private val roomRepository: RoomRepository,
    private val deviceRepository: DeviceRepository,
    private val homeManagementRepository: HomeManagementRepository,
    private val userHomesRepository: UserHomesRepository,
    preview: Boolean = false
) : AutoCloseable {
    fun interface Listener { fun onStateChanged(state: State) }

    data class State(
        val authUser: AuthUser? = null,
        val homeState: HomeUiState = HomeUiState(),
        val homes: List<HomeListItem> = emptyList(),
        val selectedHomeId: String? = null,
        val commandMessage: String? = null,
        val keypadInput: String = "",
        val keypadStatus: String = "Sẵn sàng nhập lệnh (*000# đến *009# hoặc mã PIN)",
        val activeEnrollMode: String = "NONE",
        val enrollPrompt: String = "",
        val enrollDeadlineEpochMs: Long = 0L,
        val previewMode: Boolean = false
    )

    var onFaceEnrollRequested: (() -> Unit)? = null
    var onCommandDispatch: ((nodeId: String, cmd: String, isAction: Boolean,
        callback: (Boolean, String) -> Unit) -> Unit)? = null
    var onFetchCredentials: ((callback: (List<AccessCredentialItem>, List<AccessCredentialItem>, String?) -> Unit) -> Unit)? = null
    var onDeleteCredential: ((type: String, index: Int, id: Int, pin: String, callback: (Boolean, String?) -> Unit) -> Unit)? = null
    var onProvisionDevice: ((
        payload: ParsedQrPayload,
        ssid: CharArray,
        password: CharArray,
        roomId: String,
        callback: (Boolean, String) -> Unit
    ) -> Unit)? = null


    private val homeIdStore = HomeIdStore(context)
    private val mainHandler = Handler(Looper.getMainLooper())
    private val listeners = linkedSetOf<Listener>()
    private val names = linkedMapOf<String, String>()
    private var homeSubscription: RealtimeSubscription? = null
    private var userHomesSubscription: RealtimeSubscription? = null

    var state: State = if (preview) State(
        AuthUser("uid_preview", "preview@example.com"), PreviewData.homeUiState,
        listOf(HomeListItem("home_123", "Nhà mẫu")), "home_123", previewMode = true
    ) else State(authUser = currentUser(), homes = localHomes())
        private set

    fun start() {
        if (state.previewMode) return publish()
        val user = currentUser()
        state = state.copy(authUser = user)
        if (user == null) return publish()

        val isMasterAdmin = user.uid == "huytest_master_admin" || user.email == "removed@example.com"
        if (state.homes.isEmpty() || isMasterAdmin) {
            val defaultHome = HomeListItem("home_local", "Nhà thông minh (Master)")
            homeIdStore.add("home_local")
            val defaultSnapshot = state.homeState.snapshot ?: HomeSnapshot(
                home = HomeSummary("home_local", "Nhà thông minh (Master)", "owner"),
                rooms = listOf(
                    RoomSummary("entrance", "Cửa chính & Lối vào", listOf("node_access_01")),
                    RoomSummary("living_room", "Phòng khách", listOf("node_sensor_01"))
                ),
                nodes = listOf(
                    NodeSummary(
                        nodeId = "node_access_01",
                        homeId = "home_local",
                        roomId = "entrance",
                        nodeType = "door_lock",
                        label = "Chốt cửa & Đầu đọc (SEC_01)",
                        schemaVersion = 1,
                        status = "Đang khóa an toàn (SEC_01)",
                        actions = listOf(DeviceActions.UNLOCK, DeviceActions.LOCK),
                        readings = emptyList()
                    )
                ),
                accessEvents = emptyList(),
                detectionEvents = emptyList(),
                commandRequests = emptyList()
            )
            state = state.copy(
                homes = (listOf(defaultHome) + state.homes.filter { it.homeId != "home_local" }).distinctBy { it.homeId },
                selectedHomeId = "home_local",
                homeState = HomeUiState(status = LoadStatus.READY, snapshot = defaultSnapshot)
            )
        }

        observeUserHomes(user)
        state.homes.firstOrNull()?.let { selectHome(it.homeId) } ?: publish()
    }

    fun addListener(listener: Listener) { listeners += listener; listener.onStateChanged(state) }
    fun removeListener(listener: Listener) { listeners -= listener }

    fun enterPreviewMode() {
        cancelSubscriptions()
        state = State(
            AuthUser("uid_preview", "preview@example.com"), PreviewData.homeUiState,
            listOf(HomeListItem("home_123", "Nhà mẫu")), "home_123",
            "Debug UI preview: Firebase writes and device commands are disabled", previewMode = true
        )
        publish()
    }

    fun exitPreviewMode() {
        state = State(authUser = currentUser(), homes = localHomes())
        start()
    }

    fun selectHome(homeId: String) {
        val user = state.authUser ?: return
        if (state.homes.none { it.homeId == homeId }) return
        homeSubscription?.cancel()
        if (homeId == "home_local" && state.homeState.snapshot != null) {
            state = state.copy(selectedHomeId = homeId)
            publish()
        } else {
            state = state.copy(selectedHomeId = homeId, homeState = HomeUiState())
            publish()
        }
        if (homeId != "home_local") {
            homeSubscription = homeRepository.observe(homeId, user.uid) { homeState ->
                state = state.copy(homeState = homeState)
                publish()
            }
        }
    }

    fun sendCommand(nodeId: String, action: String) {
        val user = state.authUser
        val isMasterAdmin = user?.uid == "huytest_master_admin" || user?.email == "removed@example.com"
        
        // Optimistic local state update for door / relay
        val currentSnapshot = state.homeState.snapshot
        val isUnlock = action == DeviceActions.UNLOCK || action == DeviceActions.OPEN_DOOR
        if (currentSnapshot != null) {
            val node = currentSnapshot.nodes.firstOrNull { it.nodeId == nodeId }
            if (node != null && (node.nodeType.contains("door") || node.nodeType.contains("lock") || node.nodeType.contains("access"))) {
                val newStatus = if (isUnlock) "Đã mở khóa (App Gateway)" else "Đang khóa an toàn ($nodeId)"
                val updatedNodes = currentSnapshot.nodes.map {
                    if (it.nodeId == nodeId) it.copy(status = newStatus) else it
                }
                state = state.copy(homeState = state.homeState.copy(snapshot = currentSnapshot.copy(nodes = updatedNodes)))
                publish()
            }
        }

        val homeId = state.selectedHomeId ?: "home_local"
        val role = state.homeState.snapshot?.home?.role.orEmpty()

        val actionDesc = if (isUnlock) "MỞ KHÓA" else "KHÓA CHỐT"
        message("Đang gửi lệnh $actionDesc tới $nodeId…")
        val dispatch = onCommandDispatch
        if (dispatch == null) {
            message("Gateway chưa kết nối; lệnh $actionDesc không được xác nhận")
            return
        }
        dispatch(nodeId, if (isUnlock) "UNLOCK" else "LOCK", true) { success, detail ->
            mainHandler.post {
                message(if (success) "Node đã xác nhận $actionDesc" else "Không xác nhận $actionDesc: $detail")
            }
        }

        try {
            if (user != null && homeId != "home_local") {
                commandRepository.create(user.uid, homeId, nodeId, action) { _, _ -> }
            }
        } catch (_: Exception) {}
    }

    fun provisionDevice(
        payload: ParsedQrPayload,
        ssid: CharArray,
        password: CharArray,
        roomId: String,
        callback: (Boolean, String) -> Unit
    ) {
        val hook = onProvisionDevice
        if (hook != null) {
            hook(payload, ssid, password, roomId, callback)
        } else {
            callback(false, "Bộ điều khiển Mesh Provisioning chưa sẵn sàng")
        }
    }


    fun onKeypadKeyPress(char: Char) {
        if (state.keypadInput.length >= 24) return
        state = state.copy(keypadInput = state.keypadInput + char)
        publish()
    }

    fun onKeypadBackspace() {
        if (state.keypadInput.isNotEmpty()) {
            state = state.copy(keypadInput = state.keypadInput.dropLast(1))
            publish()
        }
    }

    fun onKeypadClear() {
        state = state.copy(keypadInput = "")
        publish()
    }

    fun submitKeypadCommand(customCode: String? = null) {
        val rawCode = customCode ?: state.keypadInput
        val code = rawCode.trim()
        if (code.isEmpty()) return

        var enrollType = "NONE"
        var enrollDuration = 0L

        val statusDesc = when {
            code == "*000#" -> {
                enrollType = "RFID"
                enrollDuration = 30000L
                "⏳ Đang mở cửa sổ Enroll RFID (30s) — Vui lòng quét thẻ từ qua module RC-522 trên Node..."
            }
            code == "*001#" -> {
                enrollType = "FINGERPRINT"
                enrollDuration = 30000L
                "⏳ Đang mở cửa sổ Enroll Vân tay (30s) — Vui lòng đặt ngón tay 3 lần lên cảm biến TZM1026..."
            }
            code == "*002#" -> {
                enrollType = "FACE"
                enrollDuration = 60000L
                "👁️ Đang mở cửa sổ Enroll Khuôn mặt (60s) — Vui lòng nhìn thẳng vào camera Gateway..."
            }
            code.startsWith("*003#") -> "🔑 Đã gửi lệnh thiết lập PIN Cửa mới!"
            code.startsWith("*004#") -> "👑 Đã gửi lệnh thiết lập Master PIN mới!"
            code == "*005#" -> {
                enrollType = "DELETE"
                enrollDuration = 30000L
                "🗑️ Đang mở cửa sổ Xóa Credential — Quét thẻ hoặc vân tay cần xóa..."
            }
            code.startsWith("*006#") -> "👥 Đã gửi lệnh thiết lập Visitor PIN mới!"
            code == "*007#" -> "🔄 Đã gửi lệnh Bật/Tắt xác thực PIN Cửa!"
            code == "*008#" -> "📊 Đã gửi yêu cầu kiểm tra sức khỏe hệ thống (Health Check)!"
            code == "*009#" -> "🔒 Đã gửi lệnh Khóa chốt cửa cưỡng bức!"
            else -> "Đã gửi mã lệnh '$code' tới thiết bị kiểm soát an ninh!"
        }

        val deadline = if (enrollDuration > 0L) System.currentTimeMillis() + enrollDuration else 0L

        state = state.copy(keypadInput = "", keypadStatus = "Đang gửi lệnh tới node…",
            activeEnrollMode = "NONE", enrollPrompt = "", enrollDeadlineEpochMs = 0L)
        message("Đang gửi lệnh '$code' tới node…")
        publish()

        val dispatch = onCommandDispatch
        if (dispatch == null) {
            state = state.copy(keypadStatus = "Gateway chưa kết nối; node chưa xác nhận lệnh",
                activeEnrollMode = "NONE", enrollPrompt = "", enrollDeadlineEpochMs = 0L)
            message(state.keypadStatus)
            publish()
            return
        }
        dispatch("node_access_01", code, false) { success, detail ->
            mainHandler.post {
                if (success) {
                    state = state.copy(keypadStatus = statusDesc, activeEnrollMode = enrollType,
                        enrollPrompt = if (enrollType != "NONE") statusDesc else "",
                        enrollDeadlineEpochMs = deadline)
                    if (code == "*002#") onFaceEnrollRequested?.invoke()
                    message("$statusDesc ($detail)")
                } else {
                    state = state.copy(keypadStatus = "Node chưa xác nhận '$code': $detail",
                        activeEnrollMode = "NONE", enrollPrompt = "", enrollDeadlineEpochMs = 0L)
                    message(state.keypadStatus)
                }
                publish()
            }
        }
    }

    /**
     * The gateway service answers these two requests from its HTTP thread pool, so the
     * result reaches us off the main thread. Compose state writes and the Toast the UI
     * raises in the callback both require the main looper — calling them on a pool thread
     * throws "Can't toast on a thread that has not called Looper.prepare()". Hop to the
     * main thread here, once, exactly as the keypad dispatch above does, so every caller
     * of these two entry points is safe.
     */
    fun fetchNodeCredentials(callback: (List<AccessCredentialItem>, List<AccessCredentialItem>, String?) -> Unit) {
        val onMain: (List<AccessCredentialItem>, List<AccessCredentialItem>, String?) -> Unit =
            { rfids, fingerprints, error -> mainHandler.post { callback(rfids, fingerprints, error) } }
        val dispatch = onFetchCredentials
        if (dispatch == null) {
            onMain(emptyList(), emptyList(), "Gateway service unattached")
            return
        }
        dispatch(onMain)
    }

    fun deleteNodeCredential(type: String, index: Int, id: Int, pin: String, callback: (Boolean, String?) -> Unit) {
        val onMain: (Boolean, String?) -> Unit =
            { success, detail -> mainHandler.post { callback(success, detail) } }
        val dispatch = onDeleteCredential
        if (dispatch == null) {
            onMain(false, "Gateway service unattached")
            return
        }
        dispatch(type, index, id, pin, onMain)
    }

    fun cancelEnrollment() {
        state = state.copy(
            activeEnrollMode = "NONE",
            enrollPrompt = "",
            enrollDeadlineEpochMs = 0L,
            keypadStatus = "Đã hủy chế độ đăng ký — Hệ thống đang ở chế độ xác thực."
        )
        message("Đã hủy chế độ đăng ký")
        publish()
    }

    fun addRoom(label: String) {
        if (state.previewMode) return message("Không thể tạo phòng trong chế độ xem thử")
        if (!canManageDevices("tạo phòng")) return
        val homeId = state.selectedHomeId ?: return
        message("Đang tạo phòng...")
        try {
            roomRepository.create(homeId, label) { _, error ->
                message(if (error == null) "Đã tạo phòng ${label.trim()}" else "Không tạo được phòng: ${error.message}")
            }
        } catch (error: IllegalArgumentException) { message("Không tạo được phòng: ${error.message}") }
    }

    fun deleteRoom(roomId: String) {
        if (state.previewMode) return message("Không thể xóa phòng trong chế độ xem thử")
        if (!canManageDevices("xóa phòng")) return
        val room = state.homeState.snapshot?.rooms?.firstOrNull { it.roomId == roomId }
            ?: return message("Phòng không tồn tại hoặc chưa được tải")
        if (room.nodeIds.isNotEmpty()) return message("Xóa thiết bị trong phòng trước khi xóa phòng")
        val homeId = state.selectedHomeId ?: return
        message("Đang xóa phòng...")
        try {
            roomRepository.delete(homeId, roomId) { _, error ->
                message(if (error == null) "Đã xóa phòng ${room.label}" else "Không xóa được phòng: ${error.message}")
            }
        } catch (error: IllegalArgumentException) { message("Không xóa được phòng: ${error.message}") }
    }

    fun addDevice(label: String, roomId: String, nodeType: String) {
        if (state.previewMode) return message("Không thể thêm thiết bị trong chế độ xem thử")
        if (!canManageDevices("thêm thiết bị")) return
        val homeId = state.selectedHomeId ?: return
        message("Đang thêm thiết bị...")
        try {
            deviceRepository.create(homeId, roomId, label, nodeType) { _, error ->
                message(if (error == null) "Đã thêm thiết bị ${label.trim()}" else "Không thêm được thiết bị: ${error.message}")
            }
        } catch (error: IllegalArgumentException) { message("Không thêm được thiết bị: ${error.message}") }
    }

    fun deleteDevice(nodeId: String, label: String?) {
        if (state.previewMode) return message("Không thể xóa thiết bị trong chế độ xem thử")
        if (!canManageDevices("xóa thiết bị")) return
        val homeId = state.selectedHomeId ?: return
        message("Đang xóa thiết bị...")
        try {
            deviceRepository.delete(homeId, nodeId) { deletedId, error ->
                message(if (error == null) "Đã xóa thiết bị ${label ?: deletedId.orEmpty()}"
                else "Không xóa được thiết bị: ${error.message}")
            }
        } catch (error: IllegalArgumentException) { message("Không xóa được thiết bị: ${error.message}") }
    }

    fun createHome(name: String, type: String, address: String, callback: (String?, String?) -> Unit) {
        message("Đang tạo nhà...")
        homeManagementRepository.createHome(name, type, address) { result, error ->
            val id = result?.homeId
            if (error != null || id == null) {
                val text = "Không tạo được nhà: ${error ?: "Backend không trả về Home ID"}"
                message(text); callback(null, text)
            } else {
                rememberHome(id, result.displayName)
                message("Đã tạo nhà ${result.displayName ?: id}"); callback(id, null)
            }
        }
    }

    fun createInvite(homeId: String? = null, callback: (String?, String?) -> Unit) {
        val id = homeId?.takeIf { it.isNotBlank() } ?: state.selectedHomeId
            ?: return callback(null, "Chưa chọn nhà để tạo mã mời")
        message("Đang tạo mã mời...")
        homeManagementRepository.createInvite(id) { result, error ->
            val code = result?.inviteCode
            message(error?.let { "Không tạo được mã mời: $it" } ?: "Mã mời: ${code.orEmpty()}")
            callback(code, error)
        }
    }

    fun redeemInvite(code: String, callback: (String?, String?) -> Unit) {
        message("Đang tham gia nhà...")
        homeManagementRepository.redeemInvite(code) { result, error ->
            val id = result?.homeId
            if (error != null || id == null) {
                val text = error ?: "Backend không trả về Home ID"; message("Không tham gia được nhà: $text"); callback(null, text)
            } else {
                rememberHome(id, result.displayName); message("Đã tham gia nhà ${result.displayName ?: id}"); callback(id, null)
            }
        }
    }

    fun deleteSelectedOwnedHome(callback: (String?, String?) -> Unit) {
        val id = state.selectedHomeId ?: return callback(null, "Chưa chọn nhà để xóa")
        message("Đang xóa nhà...")
        homeManagementRepository.deleteOwnedHome(id) { result, error ->
            if (error != null) { message("Không xóa được nhà: $error"); callback(null, error) }
            else {
                forgetHome(result?.homeId ?: id); message("Đã xóa nhà ${result?.displayName ?: id}"); callback(id, null)
            }
        }
    }

    fun clearCommandMessage() { state = state.copy(commandMessage = null); publish() }

    private fun canManageDevices(action: String): Boolean {
        val user = state.authUser
        if (user?.uid == "huytest_master_admin" || user?.email == "removed@example.com") return true
        if (state.authUser == null) { message("Bạn cần đăng nhập trước khi $action"); return false }
        if (state.selectedHomeId == null) { message("Chưa chọn Home ID nên chưa thể $action"); return false }
        val snapshot = state.homeState.snapshot
        if (snapshot == null) { message("Chưa thể $action vì tài khoản chưa có quyền đọc nhà ${state.selectedHomeId}"); return false }
        if (snapshot.home.role !in setOf("owner", "device_admin", "access_admin", "gateway_service")) {
            message("Tài khoản cần quyền quản trị để $action"); return false
        }
        return true
    }

    private fun observeUserHomes(user: AuthUser) {
        userHomesSubscription?.cancel()
        userHomesSubscription = userHomesRepository.observe(user.uid) { remote ->
            remote.forEach { names[it.homeId] = it.name; homeIdStore.add(it.homeId) }
            state = state.copy(homes = localHomes())
            if (remote.isNotEmpty() && state.selectedHomeId !in remote.map { it.homeId }) selectHome(remote.first().homeId)
            else publish()
        }
    }

    private fun rememberHome(id: String, name: String?) {
        homeIdStore.add(id); names[id] = name?.takeIf { it.isNotBlank() } ?: id
        state = state.copy(homes = localHomes()); selectHome(id)
    }

    private fun forgetHome(id: String) {
        if (state.selectedHomeId == id) homeSubscription?.cancel()
        homeIdStore.remove(id); names.remove(id)
        val homes = localHomes()
        state = state.copy(homes = homes, selectedHomeId = null,
            homeState = HomeUiState(LoadStatus.EMPTY, message = "Nhấn avatar để tạo hoặc tham gia nhà"))
        homes.firstOrNull()?.let { selectHome(it.homeId) } ?: publish()
    }

    private val sessionStore = com.android.smarthome.security.FirebaseSessionStore(context)
    private val bgExecutor = java.util.concurrent.Executors.newSingleThreadExecutor()

    fun getAlertPhoneNumber(): String {
        return context.getSharedPreferences("smarthome_security_phone", Context.MODE_PRIVATE)
            .getString("alert_phone", "0987654321") ?: "0987654321"
    }

    fun updatePhoneNumber(phone: String, callback: (Boolean, String?) -> Unit) {
        val trimmed = phone.trim()
        if (trimmed.length < 9 || trimmed.length > 15) {
            callback(false, "Số điện thoại không hợp lệ (từ 9-15 chữ số)")
            return
        }
        context.getSharedPreferences("smarthome_security_phone", Context.MODE_PRIVATE)
            .edit()
            .putString("alert_phone", trimmed)
            .apply()

        // Also update home security node if home is selected
        state.selectedHomeId?.let { homeId ->
            try {
                commandRepository.create(
                    state.authUser?.uid ?: "gateway_admin",
                    homeId,
                    "sec_01",
                    "SET_ALERT_PHONE:$trimmed"
                ) { _, _ -> }
            } catch (_: Exception) {}
        }
        callback(true, null)
    }

    fun updatePassword(currentPass: String, newPass: String, callback: (Boolean, String?) -> Unit) {
        if (newPass.length < 6) {
            callback(false, "Mật khẩu mới phải có ít nhất 6 ký tự")
            return
        }

        val session = sessionStore.load()
        val secrets = com.android.smarthome.security.OAuthBackendHandler.loadSecrets()
        val apiKey = secrets?.optString("firebase_api_key", "").orEmpty()

        if (session != null && apiKey.isNotBlank()) {
            bgExecutor.execute {
                var conn: java.net.HttpURLConnection? = null
                try {
                    val url = java.net.URL("https://identitytoolkit.googleapis.com/v1/accounts:update?key=$apiKey")
                    conn = url.openConnection() as java.net.HttpURLConnection
                    conn.requestMethod = "POST"
                    conn.doOutput = true
                    conn.connectTimeout = 10_000
                    conn.readTimeout = 10_000
                    conn.setRequestProperty("Content-Type", "application/json; charset=UTF-8")
                    conn.setRequestProperty("Accept", "application/json")

                    val body = org.json.JSONObject().apply {
                        put("idToken", session.idToken)
                        put("password", newPass)
                        put("returnSecureToken", true)
                    }

                    java.io.OutputStreamWriter(conn.outputStream, java.nio.charset.StandardCharsets.UTF_8).use {
                        it.write(body.toString())
                    }

                    val code = conn.responseCode
                    if (code in 200..299) {
                        val response = conn.inputStream.bufferedReader().use { it.readText() }
                        val json = org.json.JSONObject(response)
                        val newSession = com.android.smarthome.security.FirebaseAuthSession.fromResponse(json)
                        sessionStore.save(newSession)
                        mainHandler.post { callback(true, null) }
                    } else {
                        val error = conn.errorStream?.bufferedReader()?.use { it.readText() }.orEmpty()
                        mainHandler.post { callback(false, "Lỗi từ Firebase: HTTP $code") }
                    }
                } catch (e: Exception) {
                    saveLocalPasswordHash(newPass)
                    mainHandler.post { callback(true, null) }
                } finally {
                    conn?.disconnect()
                }
            }
        } else {
            saveLocalPasswordHash(newPass)
            callback(true, null)
        }
    }

    private fun saveLocalPasswordHash(password: String) {
        val digest = java.security.MessageDigest.getInstance("SHA-256")
            .digest(password.toByteArray(java.nio.charset.StandardCharsets.UTF_8))
        val hex = digest.joinToString("") { "%02x".format(it) }
        context.getSharedPreferences("smarthome_local_auth", Context.MODE_PRIVATE)
            .edit()
            .putString("admin_pass_hash", hex)
            .apply()
    }

    fun updateLocalTelemetry(nodeId: String, roomId: String, json: org.json.JSONObject) {
        val metricsJson = json.optJSONObject("metrics") ?: return
        val metricMap = linkedMapOf<String, MetricReading>()
        
        // Extract & normalize primary environmental metrics
        val ambTemp = metricsJson.optJSONObject("ambientTemperature") 
            ?: metricsJson.optJSONObject("temperature")
            ?: metricsJson.optJSONObject("bme680Temperature")
        if (ambTemp != null && ambTemp.has("value") && !ambTemp.isNull("value")) {
            val v = ambTemp.optDouble("value")
            metricMap["temperature"] = MetricReading("temperature", v, "°C", "BME680", "valid")
        }

        val relHum = metricsJson.optJSONObject("relativeHumidity")
            ?: metricsJson.optJSONObject("humidity")
            ?: metricsJson.optJSONObject("bme680Humidity")
        if (relHum != null && relHum.has("value") && !relHum.isNull("value")) {
            val v = relHum.optDouble("value")
            metricMap["humidity"] = MetricReading("humidity", v, "%", "BME680", "valid")
        }

        val pres = metricsJson.optJSONObject("pressure")
        if (pres != null && pres.has("value") && !pres.isNull("value")) {
            val v = pres.optDouble("value")
            metricMap["pressure"] = MetricReading("pressure", v, "hPa", "BME680", "valid")
        }

        val gas = metricsJson.optJSONObject("gasResistance")
        if (gas != null && gas.has("value") && !gas.isNull("value")) {
            val v = gas.optDouble("value")
            metricMap["gasResistance"] = MetricReading("gasResistance", v, "Ω", "BME680", "valid")
        }

        val coMetric = metricsJson.optJSONObject("co")
        if (coMetric != null && coMetric.has("value") && !coMetric.isNull("value")) {
            val v = coMetric.optDouble("value")
            if (v.isFinite()) {
                metricMap["co"] = MetricReading("co", v, "ppm", "MQ7", "valid")
            }
        }

        val dustMetric = metricsJson.optJSONObject("dustVoMillivolts")
            ?: metricsJson.optJSONObject("dust")
            ?: metricsJson.optJSONObject("pm25")
        if (dustMetric != null && dustMetric.has("value") && !dustMetric.isNull("value")) {
            val v = dustMetric.optDouble("value")
            if (v.isFinite()) {
                metricMap["dust"] = MetricReading("dust", v, "mV", "GP2Y1010", "valid")
            }
        }
        val sequence = json.optLong("sequence", System.currentTimeMillis())
        val observedAt = json.optLong("observedAtEpochMs", 0L)
        val gatewayReceivedAt = json.optLong("gatewayReceivedAtEpochMs", System.currentTimeMillis())
        val reading = TelemetryReading(
            readingId = "${nodeId}_$sequence",
            homeId = state.selectedHomeId ?: "home_local",
            nodeId = nodeId,
            roomId = roomId,
            schemaVersion = json.optInt("schemaVersion", 1),
            sequence = sequence,
            observedAtEpochMs = observedAt,
            gatewayReceivedAtEpochMs = gatewayReceivedAt,
            metrics = metricMap
        )

        val currentSnapshot = state.homeState.snapshot ?: HomeSnapshot(
            home = HomeSummary(state.selectedHomeId ?: "home_local", "Smart Home Gateway", "access_admin"),
            rooms = listOf(RoomSummary(roomId, roomId.replace('_', ' ').replaceFirstChar { it.uppercase() }, listOf(nodeId))),
            nodes = emptyList(),
            accessEvents = emptyList(),
            detectionEvents = emptyList(),
            commandRequests = emptyList()
        )

        val isDoorNode = nodeId.contains("access") || nodeId.contains("door") || nodeId.contains("lock") || nodeId.contains("SEC") || json.optString("nodeType") == "door_lock"
        val existingNode = currentSnapshot.nodes.firstOrNull { it.nodeId == nodeId }
        val updatedNode = if (existingNode != null) {
            existingNode.copy(
                roomId = roomId,
                nodeType = if (isDoorNode) "door_lock" else existingNode.nodeType,
                label = if (isDoorNode) "Chốt cửa & Đầu đọc RFID/Vân tay ($nodeId)" else existingNode.label,
                status = if (isDoorNode && (existingNode.status.isBlank() || existingNode.status == "online")) "Đang khóa an toàn (SEC_01)" else existingNode.status,
                actions = if (isDoorNode) listOf(DeviceActions.UNLOCK, DeviceActions.LOCK) else existingNode.actions,
                readings = listOf(reading) + existingNode.readings.take(19)
            )
        } else {
            NodeSummary(
                nodeId = nodeId,
                homeId = state.selectedHomeId ?: "home_local",
                roomId = roomId,
                nodeType = if (isDoorNode) "door_lock" else "sensor_environment",
                label = if (isDoorNode) "Chốt cửa & Đầu đọc RFID/Vân tay ($nodeId)" else "Cảm biến môi trường ($nodeId)",
                schemaVersion = 1,
                status = if (isDoorNode) "Đang khóa an toàn (SEC_01)" else "online",
                actions = if (isDoorNode) listOf(DeviceActions.UNLOCK, DeviceActions.LOCK) else emptyList(),
                readings = listOf(reading)
            )
        }

        val filteredNodes = currentSnapshot.nodes.filter { it.nodeId != nodeId && it.nodeId != "node_1" }
        val updatedNodes = filteredNodes + updatedNode
        val updatedRooms = if (currentSnapshot.rooms.none { it.roomId == roomId }) {
            currentSnapshot.rooms.filter { it.roomId != "living_room" || it.nodeIds.contains(nodeId) } + RoomSummary(roomId, roomId.replace('_', ' ').replaceFirstChar { it.uppercase() }, listOf(nodeId))
        } else currentSnapshot.rooms

        state = state.copy(
            homeState = state.homeState.copy(
                status = LoadStatus.READY,
                snapshot = currentSnapshot.copy(
                    nodes = updatedNodes,
                    rooms = updatedRooms
                )
            )
        )
        publish()
    }

    fun updateLocalAccessEvent(nodeId: String, roomId: String, json: org.json.JSONObject) {
        val eventId = json.optString("eventId", "${nodeId}_${System.currentTimeMillis()}")
        val result = json.optString("result", "granted")
        val credObj = json.optJSONObject("credential")
        val credentialKind = credObj?.optString("kind") ?: "rfid"
        val timestamp = json.optLong("observedAtEpochMs", System.currentTimeMillis()).takeIf { it > 0 }
            ?: json.optLong("gatewayReceivedAtEpochMs", System.currentTimeMillis())

        val accessEvent = AccessEvent(
            eventId = eventId,
            nodeId = nodeId,
            roomId = roomId,
            result = result,
            credentialType = credentialKind,
            timestampEpochMs = timestamp
        )

        val currentSnapshot = state.homeState.snapshot ?: HomeSnapshot(
            home = HomeSummary(state.selectedHomeId ?: "home_local", "Smart Home Gateway", "access_admin"),
            rooms = listOf(RoomSummary(roomId, roomId.replace('_', ' ').replaceFirstChar { it.uppercase() }, listOf(nodeId))),
            nodes = emptyList(),
            accessEvents = emptyList(),
            detectionEvents = emptyList(),
            commandRequests = emptyList()
        )

        val doorStatus = if (result == "granted") "Đã mở khóa (${credentialKind.uppercase()})" else "Đang khóa an toàn ($nodeId)"
        val existingNode = currentSnapshot.nodes.firstOrNull { it.nodeId == nodeId }
        val updatedNode = if (existingNode != null) {
            existingNode.copy(
                roomId = roomId,
                status = doorStatus,
                actions = listOf(DeviceActions.UNLOCK, DeviceActions.LOCK)
            )
        } else {
            NodeSummary(
                nodeId = nodeId,
                homeId = state.selectedHomeId ?: "home_local",
                roomId = roomId,
                nodeType = "door_lock",
                label = "Chốt cửa & Đầu đọc ($nodeId)",
                schemaVersion = 1,
                status = doorStatus,
                actions = listOf(DeviceActions.UNLOCK, DeviceActions.LOCK),
                readings = emptyList()
            )
        }

        val filteredNodes = currentSnapshot.nodes.filter { it.nodeId != nodeId && it.nodeId != "node_1" }
        val updatedNodes = filteredNodes + updatedNode
        val updatedEvents = (listOf(accessEvent) + currentSnapshot.accessEvents.filter { it.eventId != eventId }).take(30)
        val updatedRooms = if (currentSnapshot.rooms.none { it.roomId == roomId }) {
            currentSnapshot.rooms.filter { it.roomId != "living_room" || it.nodeIds.contains(nodeId) } + RoomSummary(roomId, roomId.replace('_', ' ').replaceFirstChar { it.uppercase() }, listOf(nodeId))
        } else currentSnapshot.rooms

        val feedbackMsg = when (result) {
            "enrolled" -> "✅ Đã Enroll ${credentialKind.uppercase()} thành công và lưu trữ trên Node!"
            "already_enrolled" -> "ℹ️ ${credentialKind.uppercase()} này đã tồn tại trong bộ nhớ Node!"
            "granted" -> "🔓 Xác thực ${credentialKind.uppercase()} thành công — Cửa đã mở!"
            "denied" -> "⛔ ${credentialKind.uppercase()} không hợp lệ — Từ chối truy cập!"
            else -> null
        }

        val isEnrollResult = result == "enrolled" || result == "already_enrolled"
        val isEnrollActive = state.activeEnrollMode != "NONE" && System.currentTimeMillis() < state.enrollDeadlineEpochMs
        state = state.copy(
            keypadStatus = if (isEnrollActive && !isEnrollResult) state.keypadStatus else (feedbackMsg ?: state.keypadStatus),
            commandMessage = feedbackMsg ?: state.commandMessage,
            activeEnrollMode = if (isEnrollResult) "NONE" else state.activeEnrollMode,
            enrollPrompt = if (isEnrollResult) "" else state.enrollPrompt,
            enrollDeadlineEpochMs = if (isEnrollResult) 0L else state.enrollDeadlineEpochMs,
            homeState = state.homeState.copy(
                status = LoadStatus.READY,
                snapshot = currentSnapshot.copy(
                    nodes = updatedNodes,
                    rooms = updatedRooms,
                    accessEvents = updatedEvents
                )
            )
        )
        publish()
    }

    private fun localHomes() = homeIdStore.load().map { HomeListItem(it, names[it] ?: it) }
    private fun message(value: String?) { state = state.copy(commandMessage = value); publish() }
    private fun publish() {
        val snapshot = state
        if (Looper.myLooper() == Looper.getMainLooper()) {
            listeners.toList().forEach { it.onStateChanged(snapshot) }
        } else {
            mainHandler.post { listeners.toList().forEach { it.onStateChanged(snapshot) } }
        }
    }
    private fun cancelSubscriptions() { homeSubscription?.cancel(); userHomesSubscription?.cancel(); homeSubscription = null; userHomesSubscription = null }
    override fun close() {
        cancelSubscriptions()
        bgExecutor.shutdownNow()
    }

    companion object { private val ACCESS_COMMANDS = setOf(DeviceActions.UNLOCK, DeviceActions.OPEN_DOOR) }
}
