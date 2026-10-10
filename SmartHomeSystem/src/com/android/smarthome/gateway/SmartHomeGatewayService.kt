package com.android.smarthome.gateway

import android.app.Service
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.ServiceConnection
import android.graphics.Bitmap
import android.os.Binder
import android.os.IBinder
import android.util.Log
import com.android.smarthome.firebase.FirebaseSyncService
import com.android.smarthome.gateway.ui.DashboardActivity
import com.android.smarthome.mesh.BleMeshService
import com.android.smarthome.security.FaceAssertionCoordinator
import com.android.smarthome.security.OAuthBackendHandler
import com.android.smarthome.camera.ParsedQrPayload
import com.android.smarthome.camera.QrPairingCodec
import com.android.smarthome.face.FaceCredentialRepository
import com.android.smarthome.face.FaceMatchPolicy
import com.android.smarthome.face.FaceModelManifest
import com.android.smarthome.face.FaceObservation
import com.android.smarthome.security.FaceEnrollmentController
import com.android.smarthome.security.ProvisioningKeyManager

import com.android.smarthome.video.OnnxInferenceService
import com.android.smarthome.video.RtspFrameReceiver
import com.android.smarthome.video.YoloOutputDecoder
import org.json.JSONObject
import java.security.MessageDigest
import java.security.SecureRandom
import java.util.ArrayDeque
import java.util.Locale
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.Executors
import java.util.concurrent.ScheduledExecutorService
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicLong
import javax.crypto.Mac
import javax.crypto.spec.SecretKeySpec

class SmartHomeGatewayService : Service(), WifiDataReceiver.TelemetryListener, RtspFrameReceiver.FrameListener {

    private val binder = LocalBinder()

    // Gateways components
    private var wifiReceiver: WifiDataReceiver? = null
    private var rtspReceiver: RtspFrameReceiver? = null
    private var inferenceService: OnnxInferenceService? = null
    private var bleMeshIntent: Intent? = null
    private var isBleMeshBound = false
    private lateinit var faceAssertionCoordinator: FaceAssertionCoordinator
    lateinit var faceModelManifest: FaceModelManifest
        private set
    lateinit var faceCredentialRepository: FaceCredentialRepository
        private set
    private lateinit var faceEnrollmentController: FaceEnrollmentController
    private var accessNodeAddress: Int? = null
    private var firebaseSyncIntent: Intent? = null
    private var isFirebaseBound = false
    private var configuredHomeId: String? = null
    @Volatile
    private var firebaseSync: FirebaseSyncService? = null
    private var controlExecutor: ScheduledExecutorService? = null

    // Mobile-app driven provisioning (phone scans QR -> Firebase provisionRequests).
    @Volatile
    private var provisioningInFlight = false
    private val provisioningKeyManager = ProvisioningKeyManager()
    private var publishedProvisioningKeyHomeId: String? = null

    // Mobile-app driven camera sources (phone Settings -> Firebase cameraSources).
    private var firebaseCameraSources: List<RtspFrameReceiver.CameraSource>? = null
    private var lastFirebaseCameraSignature: String = ""

    // Live state cache for UI binding
    val latestTelemetry = HashMap<String, JSONObject>() // nodeId -> payload
    val latestAccessEvents = ArrayList<JSONObject>()
    val latestDetections = ArrayList<OnnxInferenceService.Detection>()
    @Volatile
    var latestBitmap: Bitmap? = null

    @Volatile
    private var uiListener: GatewayStateListener? = null
    private val sequence = AtomicLong(System.currentTimeMillis())
    private val lastDetectionEventAt = ConcurrentHashMap<String, Long>()
    private val pendingDetectionEvents = ArrayDeque<PendingDetectionEvent>()

    companion object {
        private const val TAG = "SmartHomeGatewayService"
        private const val NOTIFICATION_CHANNEL_ID = "smarthome_gateway"
        private const val NOTIFICATION_ID = 1401
        private const val DETECTION_EVENT_COOLDOWN_MS = 10_000L
        private const val MAX_PENDING_DETECTION_EVENTS = 100
        private val IDENTIFIER_PATTERN = Regex("[A-Za-z0-9][A-Za-z0-9_-]{0,127}")
    }

    private data class PendingDetectionEvent(
        val homeId: String,
        val nodeId: String,
        val eventId: String,
        val payload: String
    )

    interface GatewayStateListener {
        fun onStateUpdated()
        fun onFrameUpdated(bitmap: Bitmap, detections: List<OnnxInferenceService.Detection>)
    }

    inner class LocalBinder : Binder() {
        fun getService(): SmartHomeGatewayService = this@SmartHomeGatewayService
    }

    override fun onCreate() {
        super.onCreate()
        startForeground(NOTIFICATION_ID, createForegroundNotification())
        Log.i(TAG, "SmartHomeGatewayService starting...")
        val secrets = OAuthBackendHandler.loadSecrets()
        configuredHomeId = secrets
            ?.optString("home_id")
            ?.takeIf { it.matches(Regex("[A-Za-z0-9][A-Za-z0-9_-]{0,127}")) }
        accessNodeAddress = secrets?.optInt("access_node_address", -1)?.takeIf { it in 1..0x7fff }
        faceModelManifest = FaceModelManifest.parse(
            assets.open("face/MODEL_MANIFEST.json").bufferedReader().use { it.readText() }
        )
        faceCredentialRepository = FaceCredentialRepository(
            this,
            FaceMatchPolicy(faceModelManifest.cosineThreshold(), faceModelManifest.secondBestMargin()),
            faceModelManifest.modelSetHash()
        )
        faceEnrollmentController = FaceEnrollmentController(this, faceCredentialRepository) { detail -> Log.i(TAG, detail) }
        faceAssertionCoordinator = FaceAssertionCoordinator(this) { detail -> Log.i(TAG, detail) }
        if (configuredHomeId == null) {
            Log.e(TAG, "A valid home_id is required; cloud event upload is disabled")
        }

        // 1. Initialize HTTP Telemetry Receiver
        wifiReceiver = WifiDataReceiver(this)
        wifiReceiver?.start()

        // 2. Keep the BLE control plane active after provisioning.
        bleMeshIntent = Intent(this, BleMeshService::class.java).also {
            startService(it)
            isBleMeshBound = bindService(it, bleMeshConnection, Context.BIND_AUTO_CREATE)
        }

        // The gateway owns cloud synchronization; UI binding order must not control data delivery.
        firebaseSyncIntent = Intent(this, FirebaseSyncService::class.java).also {
            startService(it)
            isFirebaseBound = bindService(it, firebaseConnection, Context.BIND_AUTO_CREATE)
        }

        // 3. Initialize inference before accepting camera frames.
        inferenceService = OnnxInferenceService(this)
        inferenceService?.init()

        // 4. Start one authenticated RTSP client session per provisioned camera.
        val cameraSources = loadCameraSources(secrets)
        if (cameraSources.isEmpty()) {
            Log.w(TAG, "No provisioned camera_sources are configured; camera ingest is disabled")
        } else {
            rtspReceiver = RtspFrameReceiver(cameraSources, this)
            rtspReceiver?.start()
        }

        // 5. Poll Firebase for mobile-app requests: provisioning (every 3 s — the node's
        // pairing window is only 120 s) and camera-source config (every 15 s).
        controlExecutor = Executors.newSingleThreadScheduledExecutor().also { pool ->
            pool.scheduleWithFixedDelay({ pollProvisionRequests() }, 2, 3, TimeUnit.SECONDS)
            pool.scheduleWithFixedDelay({ pollCameraSources() }, 5, 15, TimeUnit.SECONDS)
        }

        Log.i(TAG, "SmartHomeGatewayService initialized completely.")
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        return START_STICKY
    }

    override fun onBind(intent: Intent?): IBinder {
        return binder
    }

    fun setUIListener(listener: GatewayStateListener?) {
        this.uiListener = listener
    }

    // Connects FirebaseSyncService reference when it binds
    fun setFirebaseSyncService(service: FirebaseSyncService?) {
        this.firebaseSync = service
        Log.i(TAG, if (service == null) {
            "Unlinked FirebaseSyncService from Gateway orchestrator"
        } else {
            "Linked FirebaseSyncService to Gateway orchestrator"
        })
        if (service != null) flushPendingDetectionEvents(service)
    }

    fun isFirebaseSyncConnected(): Boolean = firebaseSync != null

    fun clearAuthSession() {
        firebaseSync?.clearAuthSession()
    }

    fun submitFaceEvidence(identityId: Long, authorizing: Boolean): Boolean {
        if (identityId <= 0) return false
        val node = accessNodeAddress ?: run {
            Log.e(TAG, "access_node_address is missing; Face Assertion denied")
            return false
        }
        return faceAssertionCoordinator.submitVerifiedEvidence(node, authorizing)
    }

    fun startFaceEnrollment(identityId: Long = 1L) {
        faceEnrollmentController.startLocalEnrollment(identityId)
    }

    fun isFaceEnrollmentActive(): Boolean = faceEnrollmentController.isEnrollmentActive()

    fun onFaceEnrollmentSample(observation: FaceObservation, embedding: FloatArray) {
        faceEnrollmentController.onSample(observation, embedding)
    }

    @Volatile
    var bleMeshService: BleMeshService? = null
        private set

    fun startBleScan() {
        bleMeshService?.startScanning()
    }

    fun stopBleScan() {
        bleMeshService?.stopScanning()
    }

    /**
     * Provisions the node whose QR was scanned: Static OOB pairing first, then the
     * Wi-Fi credentials sealed against that node's real device UUID.
     *
     * Fails closed. If the gateway has no ingest secret configured, or the mesh service
     * is not up, nothing is transmitted -- credentials are never sent over a channel we
     * cannot bind to a specific, authenticated node.
     *
     * [ssid] and [password] are consumed: they are wiped once the attempt settles.
     */
    fun provisionBleNodeWithQr(
        payload: ParsedQrPayload,
        ssid: CharArray,
        password: CharArray,
        roomId: String,
        callback: (Boolean, String) -> Unit
    ) {
        fun reject(reason: String) {
            java.util.Arrays.fill(ssid, '\u0000')
            java.util.Arrays.fill(password, '\u0000')
            callback(false, reason)
        }

        val mesh = bleMeshService ?: return reject("BLE Mesh Service chưa sẵn sàng")
        val gatewayIp = getLocalIpAddress()
            ?: return reject("Gateway chưa có địa chỉ IP trên mạng LAN")
        val authKey = GatewayIngestSecret.load()
            ?: return reject(
                "Gateway chưa cấu hình ingest_hmac_secret; không thể cấp khoá cho node"
            )

        val started = mesh.provisionWithQr(
            nodeId = payload.nodeId,
            oobSecret = payload.oobSecret,
            ssid = ssid,
            pass = password,
            gatewayIp = gatewayIp,
            roomId = roomId,
            authKey = authKey,
            callback = callback,
        )
        if (!started) {
            reject("Đang có một phiên ghép nối khác chạy; hãy đợi phiên đó kết thúc")
        }
    }

    private fun getLocalIpAddress(): String? {
        try {
            val interfaces = java.net.NetworkInterface.getNetworkInterfaces()
            while (interfaces.hasMoreElements()) {
                val iface = interfaces.nextElement()
                if (iface.isLoopback || !iface.isUp) continue
                val addresses = iface.inetAddresses
                while (addresses.hasMoreElements()) {
                    val addr = addresses.nextElement()
                    if (!addr.isLoopbackAddress && addr is java.net.Inet4Address) {
                        return addr.hostAddress
                    }
                }
            }
        } catch (_: Exception) {}
        return null
    }



    val nodeIpMap = ConcurrentHashMap<String, String>()
    private val httpExecutor = java.util.concurrent.Executors.newCachedThreadPool()

    fun sendKeypadCommand(
        destination: Int = 0x0002,
        cmd: String,
        callback: (Boolean, String) -> Unit
    ) {
        var bleSent = false
        if (bleMeshService?.isReady() == true) {
            bleSent = bleMeshService?.sendKeypadCommand(destination, cmd) ?: false
            Log.i(TAG, "Sent keypad command '$cmd' via BLE Mesh (destination=0x${destination.toString(16)} result=$bleSent)")
        }

        val jsonBody = JSONObject().apply { put("cmd", cmd) }.toString()
        sendNodeHttpCommand("node_access_01", "/api/keypad", jsonBody) { httpSuccess, httpDetail ->
            if (httpSuccess) {
                callback(true, "Node đã xác nhận qua LAN ($cmd)")
            } else if (bleSent) {
                callback(true, "Đã gửi lệnh qua BLE Mesh ($cmd)")
            } else {
                callback(false, "Không thể gửi tới node qua BLE Mesh hoặc LAN: $httpDetail")
            }
        }
    }

    fun sendRelayControl(
        destination: Int = 0x0002,
        unlock: Boolean,
        callback: (Boolean, String) -> Unit
    ) {
        var bleSent = false
        if (bleMeshService?.isReady() == true) {
            bleSent = bleMeshService?.sendRelayControl(destination, unlock) ?: false
            Log.i(TAG, "Sent relay control (unlock=$unlock) via BLE Mesh result=$bleSent")
        }

        val jsonBody = JSONObject().apply { put("action", if (unlock) "UNLOCK" else "LOCK") }.toString()
        sendNodeHttpCommand("node_access_01", "/api/control", jsonBody) { httpSuccess, httpDetail ->
            if (httpSuccess) {
                callback(true, "Node đã xác nhận ${if (unlock) "MỞ KHÓA" else "KHÓA"}")
            } else if (bleSent) {
                callback(true, "Đã phát lệnh qua BLE Mesh")
            } else {
                callback(false, "Không thể gửi điều khiển: $httpDetail")
            }
        }
    }

    /**
     * Signs one request to a node's local HTTP API with the shared
     * ingest_hmac_secret / node auth_key, using the same contract the node
     * verifies (http_auth.c) and the gateway enforces for telemetry ingest
     * (IngestAuthenticator.kt):
     *
     *   X-Auth-Timestamp: Unix epoch seconds, decimal ASCII
     *   X-Auth-Nonce:     32 lowercase hex chars from SecureRandom
     *   X-Auth-Signature: lowercase hex HMAC-SHA256 over
     *                     "<timestamp>\n<nonce>\n" + raw request body
     *
     * Returns null -- and callers must fail closed -- when the secret is not
     * configured, so a request is never sent unsigned. The node answers 403
     * otherwise, and the handlers treat that as an ordinary delivery failure.
     */
    private fun signedAuthHeaders(body: ByteArray): Map<String, String>? {
        val secret = GatewayIngestSecret.load() ?: return null
        val timestamp = (System.currentTimeMillis() / 1000L).toString()
        val nonceBytes = ByteArray(16)
        SecureRandom().nextBytes(nonceBytes)
        val nonce = nonceBytes.joinToString("") { "%02x".format(it.toInt() and 0xFF) }
        val mac = Mac.getInstance("HmacSHA256")
        mac.init(SecretKeySpec(secret.toByteArray(Charsets.US_ASCII), "HmacSHA256"))
        mac.update("$timestamp\n$nonce\n".toByteArray(Charsets.US_ASCII))
        val signature = mac.doFinal(body).joinToString("") { "%02x".format(it.toInt() and 0xFF) }
        return mapOf(
            "X-Auth-Timestamp" to timestamp,
            "X-Auth-Nonce" to nonce,
            "X-Auth-Signature" to signature,
        )
    }

    private fun sendNodeHttpCommand(
        nodeId: String,
        path: String,
        jsonBody: String,
        callback: (Boolean, String) -> Unit
    ) {
        httpExecutor.execute {
            val targets = listOfNotNull(nodeIpMap[nodeId], "192.168.16.120").distinct()
            val bodyBytes = jsonBody.toByteArray(Charsets.UTF_8)
            val authHeaders = signedAuthHeaders(bodyBytes)
            if (authHeaders == null) {
                Log.w(TAG, "Node command path=$path node=$nodeId blocked: no ingest_hmac_secret")
                callback(false, "Thiếu ingest_hmac_secret; lệnh HTTP tới node bị chặn (fail closed)")
                return@execute
            }
            var contacted = false
            for (ip in targets) {
                try {
                    val url = java.net.URL("http://$ip:80$path")
                    val conn = url.openConnection() as java.net.HttpURLConnection
                    conn.requestMethod = "POST"
                    conn.connectTimeout = 1500
                    conn.readTimeout = 1500
                    conn.doOutput = true
                    conn.setRequestProperty("Content-Type", "application/json")
                    authHeaders.forEach { (name, value) -> conn.setRequestProperty(name, value) }
                    conn.outputStream.use { it.write(bodyBytes) }
                    val code = conn.responseCode
                    val body = (if (code in 200..299) conn.inputStream else conn.errorStream)
                        ?.bufferedReader()?.use { it.readText() }.orEmpty()
                    conn.disconnect()
                    val status = try { JSONObject(body).optString("status") } catch (_: Exception) { "" }
                    if (code in 200..299 && status == "ok") {
                        nodeIpMap[nodeId] = ip
                        Log.i(TAG, "Verified node command path=$path node=$nodeId ip=$ip code=$code")
                        callback(true, "Node đã xác nhận lệnh")
                        contacted = true
                        break
                    } else {
                        Log.w(TAG, "Node rejected command path=$path node=$nodeId ip=$ip code=$code body=$body")
                    }
                } catch (error: Exception) {
                    Log.w(TAG, "Node command delivery failed path=$path node=$nodeId ip=$ip: ${error.message}")
                }
            }
            if (!contacted) {
                callback(false, "Không kết nối được tới Node trên các IP: $targets")
            }
        }
    }

    fun fetchNodeCredentials(
        nodeId: String = "node_access_01",
        callback: (List<com.android.smarthome.data.AccessCredentialItem>, List<com.android.smarthome.data.AccessCredentialItem>, String?) -> Unit
    ) {
        httpExecutor.execute {
            val targets = listOfNotNull(nodeIpMap[nodeId], "192.168.16.120").distinct()
            val authHeaders = signedAuthHeaders(ByteArray(0))
            if (authHeaders == null) {
                Log.w(TAG, "Credential refresh node=$nodeId blocked: no ingest_hmac_secret")
                callback(emptyList(), emptyList(), "Thiếu ingest_hmac_secret; không thể xác thực với node")
                return@execute
            }
            var fetched = false
            for (ip in targets) {
                try {
                    val url = java.net.URL("http://$ip:80/api/credentials")
                    val conn = url.openConnection() as java.net.HttpURLConnection
                    conn.requestMethod = "GET"
                    conn.connectTimeout = 1200
                    conn.readTimeout = 1200
                    authHeaders.forEach { (name, value) -> conn.setRequestProperty(name, value) }
                    val code = conn.responseCode
                    if (code in 200..299) {
                        val responseText = conn.inputStream.bufferedReader().use { it.readText() }
                        conn.disconnect()
                        nodeIpMap[nodeId] = ip
                        val json = JSONObject(responseText)
                        val rfidArray = json.optJSONArray("rfid_credentials")
                        val fpArray = json.optJSONArray("fingerprint_credentials")
                        val rfidList = ArrayList<com.android.smarthome.data.AccessCredentialItem>()
                        val fpList = ArrayList<com.android.smarthome.data.AccessCredentialItem>()

                        if (rfidArray != null) {
                            for (i in 0 until rfidArray.length()) {
                                val item = rfidArray.getJSONObject(i)
                                val idx = item.optInt("index", i)
                                val label = item.optString("label", "Thẻ RFID #${idx + 1}")
                                val hash = item.optString("hash", "HMAC: N/A")
                                rfidList.add(com.android.smarthome.data.AccessCredentialItem("rfid_$idx", "RFID", label, "HMAC: $hash · NVS #$idx", idx, idx))
                            }
                        }
                        if (fpArray != null) {
                            for (i in 0 until fpArray.length()) {
                                val item = fpArray.getJSONObject(i)
                                val idx = item.optInt("index", i)
                                val id = item.optInt("id", idx + 1)
                                val label = item.optString("label", "Vân tay #$id")
                                fpList.add(com.android.smarthome.data.AccessCredentialItem("fp_$id", "FINGERPRINT", label, "ID: 0x${id.toString(16).padStart(4, '0')} · TZM1026 Page $id", idx, id))
                            }
                        }
                        callback(rfidList, fpList, null)
                        fetched = true
                        break
                    }
                    conn.disconnect()
                } catch (error: Exception) {
                    Log.w(TAG, "Credential refresh failed for node=$nodeId ip=$ip: ${error.message}")
                }
            }
            if (!fetched) {
                callback(emptyList(), emptyList(), "Node offline hoặc chưa kết nối Wi-Fi")
            }
        }
    }

    fun deleteNodeCredential(
        nodeId: String = "node_access_01",
        type: String,
        index: Int,
        id: Int,
        pin: String,
        callback: (Boolean, String?) -> Unit
    ) {
        httpExecutor.execute {
            val targets = listOfNotNull(nodeIpMap[nodeId], "192.168.16.120").distinct()
            val payload = JSONObject().apply {
                put("type", type.lowercase())
                put("index", index)
                put("id", id)
                put("pin", pin)
            }.toString()
            val payloadBytes = payload.toByteArray(Charsets.UTF_8)
            val authHeaders = signedAuthHeaders(payloadBytes)
            if (authHeaders == null) {
                Log.w(TAG, "Credential delete node=$nodeId blocked: no ingest_hmac_secret")
                callback(false, "Thiếu ingest_hmac_secret; không thể xác thực với node")
                return@execute
            }

            var contacted = false
            for (ip in targets) {
                try {
                    val url = java.net.URL("http://$ip:80/api/credentials/delete")
                    val conn = url.openConnection() as java.net.HttpURLConnection
                    conn.requestMethod = "POST"
                    conn.connectTimeout = 1500
                    conn.readTimeout = 1500
                    conn.doOutput = true
                    conn.setRequestProperty("Content-Type", "application/json")
                    authHeaders.forEach { (name, value) -> conn.setRequestProperty(name, value) }
                    conn.outputStream.use { it.write(payloadBytes) }
                    val code = conn.responseCode
                    val stream = if (code in 200..299) conn.inputStream else conn.errorStream
                    val respText = stream?.bufferedReader()?.use { it.readText() }.orEmpty()
                    conn.disconnect()
                    contacted = true
                    val respJson = try { JSONObject(respText) } catch (_: Exception) { JSONObject() }
                    val status = respJson.optString("status", "")
                    val message = respJson.optString("message", if (code == 403) "Sai mã PIN bảo mật!" else "Thao tác thất bại")

                    if (code == 200 && status == "ok") {
                        nodeIpMap[nodeId] = ip
                        callback(true, message)
                    } else {
                        callback(false, message)
                    }
                    break
                } catch (error: Exception) {
                    Log.w(TAG, "Credential deletion failed for node=$nodeId ip=$ip", error)
                }
            }
            if (!contacted) {
                callback(false, "Node offline hoặc chưa gửi telemetry; không xác nhận xóa cục bộ")
            }
        }
    }

    private val bleMeshConnection = object : ServiceConnection {
        override fun onServiceConnected(name: ComponentName?, service: IBinder?) {
            val bound = (service as? BleMeshService.LocalBinder)?.getService()
            bleMeshService = bound
            faceAssertionCoordinator.attach(bound)
            faceEnrollmentController.attach(bound)
            uiListener?.onStateUpdated()
        }
        override fun onServiceDisconnected(name: ComponentName?) {
            bleMeshService = null
            faceAssertionCoordinator.attach(null)
            faceEnrollmentController.attach(null)
            uiListener?.onStateUpdated()
        }
    }

    private val firebaseConnection = object : ServiceConnection {
        override fun onServiceConnected(name: ComponentName?, service: IBinder?) {
            val localBinder = service as? FirebaseSyncService.LocalBinder
            setFirebaseSyncService(localBinder?.getService())
            uiListener?.onStateUpdated()
        }

        override fun onServiceDisconnected(name: ComponentName?) {
            setFirebaseSyncService(null)
            uiListener?.onStateUpdated()
        }
    }

    private fun createForegroundNotification(): Notification {
        val notificationManager = getSystemService(NotificationManager::class.java)
        notificationManager.createNotificationChannel(
            NotificationChannel(
                NOTIFICATION_CHANNEL_ID,
                "Smart Home gateway",
                NotificationManager.IMPORTANCE_LOW
            ).apply {
                description = "Keeps local node, camera, and cloud synchronization active"
                setShowBadge(false)
            }
        )
        val openDashboard = PendingIntent.getActivity(
            this,
            0,
            Intent(this, DashboardActivity::class.java),
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE
        )
        return Notification.Builder(this, NOTIFICATION_CHANNEL_ID)
            .setSmallIcon(android.R.drawable.stat_notify_sync)
            .setContentTitle("Smart Home gateway active")
            .setContentText("Monitoring provisioned home devices")
            .setCategory(Notification.CATEGORY_SERVICE)
            .setContentIntent(openDashboard)
            .setOngoing(true)
            .build()
    }

    // WifiDataReceiver Callbacks (Node telemetry)
    override fun onTelemetryReceived(nodeId: String, roomId: String, payload: String, nodeIp: String) {
        if (nodeIp.isNotBlank()) {
            nodeIpMap[nodeId] = nodeIp
            Log.i(TAG, "Learned reachable node endpoint node=$nodeId ip=$nodeIp from telemetry")
        }
        val json = JSONObject(payload).apply {
            put("gatewayReceivedAtEpochMs", System.currentTimeMillis())
        }
        synchronized(latestTelemetry) {
            latestTelemetry[nodeId] = json
        }
        
        // Forward to Firebase
        val homeId = configuredHomeId
        val recordSequence = json.optLong("sequence", -1L).takeIf { it >= 0L }
            ?: sequence.getAndIncrement()
        val readingId = json.optString("readingId")
            .takeIf { IDENTIFIER_PATTERN.matches(it) && it.startsWith("${nodeId}_") }
            ?: "${nodeId}_$recordSequence"
        json.put("readingId", readingId)
        if (homeId != null) {
            firebaseSync?.enqueueRecord(
                homeId,
                "nodes/$nodeId/readings",
                nodeId,
                readingId,
                cloudPayload(json)
            )
        }

        uiListener?.onStateUpdated()
    }

    override fun onAccessEventReceived(nodeId: String, roomId: String, payload: String, nodeIp: String) {
        if (nodeIp.isNotBlank()) {
            nodeIpMap[nodeId] = nodeIp
            Log.i(TAG, "Learned reachable node endpoint node=$nodeId ip=$nodeIp from access event")
        }
        val json = JSONObject(payload).apply {
            put("gatewayReceivedAtEpochMs", System.currentTimeMillis())
        }
        synchronized(latestAccessEvents) {
            latestAccessEvents.add(0, json)
            if (latestAccessEvents.size > 20) {
                latestAccessEvents.removeAt(latestAccessEvents.size - 1)
            }
        }

        // Forward to Firebase
        configuredHomeId?.let { homeId ->
            val eventId = json.optString("eventId")
                .takeIf { IDENTIFIER_PATTERN.matches(it) && it.startsWith("${nodeId}_") }
                ?: "${nodeId}_${sequence.getAndIncrement()}"
            json.put("eventId", eventId)
            firebaseSync?.enqueueRecord(
                homeId,
                "events",
                nodeId,
                eventId,
                cloudPayload(json)
            )
        }

        uiListener?.onStateUpdated()
    }

    // RtspFrameReceiver Callbacks (Camera frame input)
    override fun onFrameReceived(
        camera: RtspFrameReceiver.CameraIdentity,
        bitmap: Bitmap,
        metadata: RtspFrameReceiver.FrameMetadata
    ) {
        latestBitmap = bitmap

        // Run ONNX object detection
        inferenceService?.runInference(bitmap, object : OnnxInferenceService.DetectionListener {
            override fun onDetectionsResult(detections: List<OnnxInferenceService.Detection>, width: Int, height: Int) {
                synchronized(latestDetections) {
                    latestDetections.clear()
                    latestDetections.addAll(detections)
                }

                detections
                    .filter {
                        it.className == YoloOutputDecoder.CLASS_NAME_PERSON ||
                            it.className == YoloOutputDecoder.CLASS_NAME_FALLEN
                    }
                    .forEach { enqueueDetectionEvent(camera, metadata, it, width, height) }

                uiListener?.onFrameUpdated(bitmap, detections)
            }
        })
    }

    private fun enqueueDetectionEvent(
        camera: RtspFrameReceiver.CameraIdentity,
        metadata: RtspFrameReceiver.FrameMetadata,
        detection: OnnxInferenceService.Detection,
        frameWidth: Int,
        frameHeight: Int
    ) {
        val eventType = if (detection.className == YoloOutputDecoder.CLASS_NAME_FALLEN) {
            "video.fall_detected"
        } else {
            "video.human_detected"
        }
        val now = metadata.receivedAtEpochMs
        val cooldownKey = camera.nodeId + ":" + eventType
        val previous = lastDetectionEventAt[cooldownKey]
        if (previous != null && now - previous < DETECTION_EVENT_COOLDOWN_MS) return
        lastDetectionEventAt[cooldownKey] = now

        val homeId = configuredHomeId ?: return
        val box = detection.boundingBox
        val eventId = deterministicDetectionEventId(camera, metadata, detection)
        val event = JSONObject().apply {
            put("eventId", eventId)
            put("nodeId", camera.nodeId)
            put("roomId", camera.roomId)
            put("eventType", eventType)
            put("className", detection.className)
            put("classIndex", detection.classIndex)
            put("observedAtEpochMs", now)
            put("cameraRtpTimestamp", metadata.rtpTimestamp)
            put("cameraSsrc", metadata.ssrc)
            put("confidence", detection.confidence.toDouble())
            put("frameWidth", frameWidth)
            put("frameHeight", frameHeight)
            put("boundingBox", JSONObject().apply {
                put("left", box.left.toDouble())
                put("top", box.top.toDouble())
                put("right", box.right.toDouble())
                put("bottom", box.bottom.toDouble())
            })
        }
        Log.i(TAG, "Queueing $eventType event")
        enqueueOrBufferDetectionEvent(
            PendingDetectionEvent(homeId, camera.nodeId, eventId, cloudPayload(event))
        )
    }

    private fun deterministicDetectionEventId(
        camera: RtspFrameReceiver.CameraIdentity,
        metadata: RtspFrameReceiver.FrameMetadata,
        detection: OnnxInferenceService.Detection
    ): String {
        val box = detection.boundingBox
        val canonical = listOf(
            camera.nodeId,
            camera.roomId,
            metadata.ssrc.toString(),
            metadata.rtpTimestamp.toString(),
            detection.classIndex.toString(),
            detection.className,
            java.lang.Float.floatToIntBits(detection.confidence).toString(),
            java.lang.Float.floatToIntBits(box.left).toString(),
            java.lang.Float.floatToIntBits(box.top).toString(),
            java.lang.Float.floatToIntBits(box.right).toString(),
            java.lang.Float.floatToIntBits(box.bottom).toString()
        ).joinToString("|")
        val digest = MessageDigest.getInstance("SHA-256")
            .digest(canonical.toByteArray(Charsets.UTF_8))
        val suffix = digest.take(20).joinToString("") {
            "%02x".format(Locale.US, it.toInt() and 0xff)
        }
        return "evt_$suffix"
    }

    private fun enqueueOrBufferDetectionEvent(event: PendingDetectionEvent) {
        val service = firebaseSync
        if (service != null) {
            service.enqueueRecord(event.homeId, "events", event.nodeId, event.eventId, event.payload)
            return
        }
        synchronized(pendingDetectionEvents) {
            if (pendingDetectionEvents.size >= MAX_PENDING_DETECTION_EVENTS) {
                pendingDetectionEvents.removeFirst()
                Log.w(TAG, "Detection event handoff buffer full; dropping oldest event")
            }
            pendingDetectionEvents.addLast(event)
        }
    }

    private fun flushPendingDetectionEvents(service: FirebaseSyncService) {
        val pending = ArrayList<PendingDetectionEvent>()
        synchronized(pendingDetectionEvents) {
            while (pendingDetectionEvents.isNotEmpty()) {
                pending += pendingDetectionEvents.removeFirst()
            }
        }
        pending.forEach { event ->
            service.enqueueRecord(event.homeId, "events", event.nodeId, event.eventId, event.payload)
        }
    }

    private fun cloudPayload(localPayload: JSONObject): String {
        return JSONObject(localPayload.toString()).apply {
            put("gatewayReceivedAtEpochMs", JSONObject().put(".sv", "timestamp"))
        }.toString()
    }

    private fun loadCameraSources(
        secrets: JSONObject?
    ): List<RtspFrameReceiver.CameraSource> {
        val result = ArrayList<RtspFrameReceiver.CameraSource>()
        val nodeIds = HashSet<String>()
        val endpoints = HashSet<String>()
        val configured = secrets?.optJSONArray("camera_sources")
        if (configured != null) {
            for (index in 0 until configured.length()) {
                if (result.size >= RtspFrameReceiver.MAX_CAMERA_SOURCES) {
                    Log.e(TAG, "Ignoring camera_sources beyond the configured safety limit")
                    break
                }
                val item = configured.optJSONObject(index) ?: continue
                val nodeId = item.optString("node_id")
                val roomId = item.optString("room_id")
                val host = item.optString("rtsp_host")
                val port = item.optInt("rtsp_port", -1)
                val streamPath = item.optString("stream_path")
                val authKey = item.optString("auth_key")
                val endpoint = "$host:$port$streamPath"
                if (!IDENTIFIER_PATTERN.matches(nodeId) || !IDENTIFIER_PATTERN.matches(roomId) ||
                    host.isBlank() || host.length > 253 ||
                    host.any { it == '\r' || it == '\n' || it == '\u0000' } ||
                    port !in 1..65535 || !streamPath.startsWith('/') || streamPath.length > 255 ||
                    streamPath.any { it == '\r' || it == '\n' || it == '\u0000' } ||
                    !authKey.matches(Regex("[0-9A-Fa-f]{64}"))
                ) {
                    Log.e(TAG, "Ignoring camera_sources[$index] with invalid required fields")
                    continue
                }
                if (!nodeIds.add(nodeId) || !endpoints.add(endpoint)) {
                    Log.e(TAG, "Ignoring duplicate camera source at index $index")
                    continue
                }
                result += RtspFrameReceiver.CameraSource(
                    nodeId,
                    roomId,
                    host,
                    port,
                    streamPath,
                    authKey
                )
            }
        }

        // Also check if dynamic camera config exists from settings
        try {
            val userConfig = com.android.smarthome.video.CameraConfigStore.loadConfig(this)
            if (userConfig.url.isNotBlank() && userConfig.useRemote) {
                com.android.smarthome.video.CameraConfigStore.parseToCameraSource(
                    nodeId = "cam_rtsp_01",
                    roomId = "living_room",
                    rtspUrl = userConfig.url,
                    fallbackPort = userConfig.port,
                    authKey = userConfig.authKey
                )?.let { customSource ->
                    val customEndpoint = "${customSource.host}:${customSource.port}${customSource.streamPath}"
                    if (nodeIds.add(customSource.nodeId) && endpoints.add(customEndpoint)) {
                        result += customSource
                        Log.i(TAG, "Added dynamic RTSP camera source from user settings: ${userConfig.url}")
                    }
                }
            }
        } catch (e: Exception) {
            Log.w(TAG, "Could not load dynamic camera config: ${e.message}")
        }

        return result
    }

    // ====================================================================
    //  Mobile-app-driven provisioning: polls Firebase provisionRequests
    //  written by the phone app, redacts the Wi-Fi password immediately,
    //  and delegates to the existing BLE Mesh provisioning pipeline.
    // ====================================================================

    private fun pollProvisionRequests() {
        val sync = firebaseSync ?: return
        val homeId = configuredHomeId ?: return
        publishProvisioningPublicKey(sync, homeId)
        if (provisioningInFlight) return
        try {
            val json = sync.readJson("homes/$homeId/provisionRequests") ?: return
            val map = JSONObject(json)
            for (key in map.keys()) {
                if (provisioningInFlight) break
                val req = map.optJSONObject(key) ?: continue
                val status = req.optString("status", "")
                if (status == "pending") {
                    processProvisionRequest(sync, homeId, key, req)
                    continue
                }
                // Recover a request stranded in "processing" (e.g. gateway restarted
                // mid-provision) after the 120 s pairing window has expired.
                if (status == "processing") {
                    val claimedAt = req.optLong("claimedAtEpochMs", 0L)
                    if (claimedAt > 0L && System.currentTimeMillis() - claimedAt > 120_000L) {
                        writeProvisionResult(sync, homeId, key, "failed",
                            "Gateway khởi động lại giữa chừng; hãy thử lại")
                    }
                }
            }
        } catch (e: Exception) {
            Log.d(TAG, "Provision request poll skipped (expected until Firebase is ready): ${e.message}")
        }
    }

    private fun processProvisionRequest(
        sync: FirebaseSyncService,
        homeId: String,
        requestId: String,
        req: JSONObject
    ) {
        provisioningInFlight = true
        val qrText = req.optString("qrPayload", "")
        val ssid = req.optString("ssid", "")
        val roomId = req.optString("roomId", "")
        val expiresAt = req.optLong("expiresAtEpochMs", 0L)
        val encryption = req.optJSONObject("encryption")
        val keyId = encryption?.optString("keyId", "").orEmpty()
        val algorithm = encryption?.optString("algorithm", "").orEmpty()
        val ciphertext = req.optString("passwordCiphertext", "")
        if (expiresAt <= System.currentTimeMillis()) {
            writeProvisionResult(sync, homeId, requestId, "failed", "Yêu cầu cấp Wi-Fi đã hết hạn; hãy quét lại QR")
            provisioningInFlight = false
            return
        }
        if (algorithm != "RSA-OAEP-256" || keyId.isEmpty() || ciphertext.isEmpty()) {
            writeProvisionResult(sync, homeId, requestId, "failed", "Yêu cầu cấp Wi-Fi không được mã hoá hợp lệ")
            provisioningInFlight = false
            return
        }
        val passChars = try {
            provisioningKeyManager.decryptPassword(homeId, requestId, keyId, ciphertext)
        } catch (error: Exception) {
            writeProvisionResult(sync, homeId, requestId, "failed", "Không thể giải mã yêu cầu cấp Wi-Fi; hãy thử lại")
            provisioningInFlight = false
            return
        }

        // Delete ciphertext before any BLE work. A restarted gateway must never recover a
        // credential from cloud storage after it has claimed the request.
        try {
            val redacted = JSONObject(req.toString())
            redacted.remove("passwordCiphertext")
            redacted.put("status", "processing")
            redacted.put("claimedAtEpochMs", System.currentTimeMillis())
            sync.putJson("homes/$homeId/provisionRequests/$requestId", redacted.toString())
        } catch (e: Exception) {
            java.util.Arrays.fill(passChars, '\u0000')
            Log.w(TAG, "Failed to redact provisioning ciphertext for request $requestId", e)
            provisioningInFlight = false
            return
        }

        // Parse QR payload
        val parsed = QrPairingCodec.parseQrData(qrText)
        if (parsed == null) {
            writeProvisionResult(sync, homeId, requestId, "failed", "QR payload không hợp lệ")
            java.util.Arrays.fill(passChars, '\u0000')
            provisioningInFlight = false
            return
        }

        // Execute provisioning (the gateway's existing method)
        val ssidChars = ssid.toCharArray()
        provisionBleNodeWithQr(parsed, ssidChars, passChars, roomId) { success, msg ->
            writeProvisionResult(sync, homeId, requestId,
                if (success) "success" else "failed", msg)
            provisioningInFlight = false
        }
    }

    private fun publishProvisioningPublicKey(sync: FirebaseSyncService, homeId: String) {
        if (publishedProvisioningKeyHomeId == homeId) return
        try {
            val info = provisioningKeyManager.publicInfo()
            val payload = JSONObject()
                .put("version", info.version)
                .put("keyId", info.keyId)
                .put("publicKeyBase64", info.publicKeyBase64)
                .put("updatedAtEpochMs", System.currentTimeMillis())
            sync.putJson("homes/$homeId/provisioning/publicKey", payload.toString())
            publishedProvisioningKeyHomeId = homeId
        } catch (error: Exception) {
            Log.w(TAG, "Could not publish provisioning public key", error)
        }
    }

    private fun writeProvisionResult(
        sync: FirebaseSyncService,
        homeId: String,
        requestId: String,
        status: String,
        message: String
    ) {
        try {
            val result = JSONObject()
            result.put("status", status)
            result.put("message", message)
            result.put("completedAtEpochMs", System.currentTimeMillis())
            sync.putJson("homes/$homeId/provisionRequests/$requestId", result.toString())
            Log.i(TAG, "Provision $requestId → $status: $message")
        } catch (e: Exception) {
            Log.e(TAG, "Failed to write provision result for $requestId", e)
        }
    }

    // ====================================================================
    //  Mobile-app-driven camera sources: reads Firebase cameraSources and
    //  merges them with the local secrets config.
    // ====================================================================

    private fun pollCameraSources() {
        val sync = firebaseSync ?: return
        val homeId = configuredHomeId ?: return
        try {
            val json = sync.readJson("homes/$homeId/cameraSources") ?: return
            val signature = json.length.toString() + json.hashCode().toString()
            if (signature == lastFirebaseCameraSignature) return
            lastFirebaseCameraSignature = signature

            val sources = parseFirebaseCameraSources(json)
            firebaseCameraSources = sources
            reloadCameraSources()
            Log.i(TAG, "Updated camera sources from Firebase (${sources.size} sources)")
        } catch (e: Exception) {
            Log.d(TAG, "Camera source poll skipped: ${e.message}")
        }
    }

    private fun parseFirebaseCameraSources(json: String): List<RtspFrameReceiver.CameraSource> {
        val result = ArrayList<RtspFrameReceiver.CameraSource>()
        val map = JSONObject(json)
        for (key in map.keys()) {
            val item = map.optJSONObject(key) ?: continue
            if (result.size >= RtspFrameReceiver.MAX_CAMERA_SOURCES) break
            val host = item.optString("host", "")
            val port = item.optInt("port", -1)
            val streamPath = item.optString("streamPath", "")
            val authKey = item.optString("authKey", "")
            val nodeId = item.optString("nodeId", "").takeIf { it.isNotBlank() } ?: key
            val roomId = item.optString("roomId", "").takeIf { it.isNotBlank() } ?: "living_room"
            if (host.isBlank() || host.length > 253 || port !in 1..65535 ||
                !streamPath.startsWith("/") || streamPath.length > 255 ||
                streamPath.any { it == '\r' || it == '\n' || it == '\u0000' } ||
                (authKey.isNotEmpty() && !authKey.matches(Regex("[0-9A-Fa-f]{64}")))
            ) {
                Log.w(TAG, "Ignoring camera source from Firebase with invalid fields: $key")
                continue
            }
            result += RtspFrameReceiver.CameraSource(nodeId, roomId, host, port, streamPath, authKey)
        }
        return result
    }

    /**
     * Reloads the RTSP receiver combining secrets-based camera sources with
     * Firebase-provided sources (deduplicated by endpoint).
     */
    fun reloadCameraSources() {
        rtspReceiver?.stop()
        val secrets = OAuthBackendHandler.loadSecrets()
        val result = ArrayList<RtspFrameReceiver.CameraSource>()
        val nodeIds = HashSet<String>()
        val endpoints = HashSet<String>()

        // Load from secrets
        result.addAll(loadCameraSources(secrets).filter { src ->
            nodeIds.add(src.nodeId) && endpoints.add("${src.host}:${src.port}${src.streamPath}")
        })

        // Merge Firebase sources
        firebaseCameraSources?.forEach { src ->
            if (result.size >= RtspFrameReceiver.MAX_CAMERA_SOURCES) return@forEach
            val ep = "${src.host}:${src.port}${src.streamPath}"
            if (nodeIds.add(src.nodeId) && endpoints.add(ep)) {
                result.add(src)
            }
        }

        if (result.isNotEmpty()) {
            rtspReceiver = RtspFrameReceiver(result, this)
            rtspReceiver?.start()
            Log.i(TAG, "Reloaded ${result.size} RTSP camera sources (${result.size} total)")
        } else {
            Log.w(TAG, "No RTSP camera sources available after reload")
        }
    }

    override fun onDestroy() {
        controlExecutor?.shutdownNow()
        controlExecutor = null
        wifiReceiver?.stop()
        rtspReceiver?.stop()
        inferenceService?.close()
        if (::faceAssertionCoordinator.isInitialized) faceAssertionCoordinator.close()
        if (::faceEnrollmentController.isInitialized) faceEnrollmentController.close()
        if (isBleMeshBound) {
            unbindService(bleMeshConnection)
            isBleMeshBound = false
        }
        if (isFirebaseBound) {
            unbindService(firebaseConnection)
            isFirebaseBound = false
        }
        firebaseSyncIntent?.let { stopService(it) }
        firebaseSyncIntent = null
        bleMeshIntent?.let { stopService(it) }
        bleMeshIntent = null
        firebaseSync = null
        configuredHomeId = null
        super.onDestroy()
    }
}
