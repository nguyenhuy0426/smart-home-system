package com.android.smarthome.mesh

import android.annotation.SuppressLint
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothGattDescriptor
import android.bluetooth.BluetoothGattService
import android.bluetooth.BluetoothProfile
import android.bluetooth.le.ScanResult
import android.content.Context
import android.os.Handler
import android.os.HandlerThread
import android.os.ParcelUuid
import android.util.Log
import no.nordicsemi.android.mesh.ApplicationKey
import no.nordicsemi.android.mesh.MeshManagerApi
import no.nordicsemi.android.mesh.MeshManagerCallbacks
import no.nordicsemi.android.mesh.MeshNetwork
import no.nordicsemi.android.mesh.MeshProvisioningStatusCallbacks
import no.nordicsemi.android.mesh.MeshStatusCallbacks
import no.nordicsemi.android.mesh.provisionerstates.ProvisioningState
import no.nordicsemi.android.mesh.provisionerstates.UnprovisionedMeshNode
import no.nordicsemi.android.mesh.transport.ControlMessage
import no.nordicsemi.android.mesh.transport.ConfigAppKeyAdd
import no.nordicsemi.android.mesh.transport.ConfigAppKeyStatus
import no.nordicsemi.android.mesh.transport.ConfigModelAppBind
import no.nordicsemi.android.mesh.transport.ConfigModelAppStatus
import no.nordicsemi.android.mesh.transport.MeshMessage
import no.nordicsemi.android.mesh.transport.ProvisionedMeshNode
import no.nordicsemi.android.mesh.transport.VendorModelMessageStatus
import no.nordicsemi.android.mesh.transport.VendorModelMessageUnacked
import no.nordicsemi.android.mesh.utils.AuthenticationOOBMethods
import no.nordicsemi.android.mesh.utils.MeshParserUtils
import java.net.ProtocolException
import java.util.ArrayDeque
import java.util.UUID

/**
 * Serialized PB-GATT / Mesh Proxy transport for the vendored Nordic Mesh SDK.
 * This class owns one BluetoothGatt link and never reports READY until service,
 * MTU and notification setup have all completed.
 */
class NordicMeshController(
    context: Context,
    private val listener: Listener
) : AutoCloseable, MeshManagerCallbacks, MeshProvisioningStatusCallbacks, MeshStatusCallbacks {
    interface Listener {
        fun onState(state: MeshSessionStateMachine.State, detail: String)
        fun onCandidate(address: String, provisioned: Boolean)
        fun onProvisioned(nodeAddress: Int)
        fun onConfigured(nodeAddress: Int)
        fun onVendorMessage(source: Int, opcode: Int, value: Any)
        fun onError(detail: String)
    }

    companion object {
        private const val TAG = "NordicMeshController"
        private const val MODEL_ID_SERVER = 0x0001
        private const val VENDOR_MODEL_ID_SERVER = (MeshVendorCodec.COMPANY_ID shl 16) or MODEL_ID_SERVER
        private const val MAX_ATTENTION_SECONDS = 5
        private const val MAX_GATT_MTU = 517
        private const val DEFAULT_PACKET_SIZE = 20
        private const val PROXY_REDISCOVERY_GRACE_MS = 15_000L
        private val PROVISIONING_SERVICE = UUID.fromString("00001827-0000-1000-8000-00805f9b34fb")
        private val PROVISIONING_IN = UUID.fromString("00002adb-0000-1000-8000-00805f9b34fb")
        private val PROVISIONING_OUT = UUID.fromString("00002adc-0000-1000-8000-00805f9b34fb")
        private val PROXY_SERVICE = UUID.fromString("00001828-0000-1000-8000-00805f9b34fb")
        private val PROXY_IN = UUID.fromString("00002add-0000-1000-8000-00805f9b34fb")
        private val PROXY_OUT = UUID.fromString("00002ade-0000-1000-8000-00805f9b34fb")
        private val CCCD = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")
    }

    private data class Candidate(val device: BluetoothDevice, val uuid: UUID?, val provisioned: Boolean)

    private val appContext = context.applicationContext
    private val thread = HandlerThread("smarthome-mesh-io").apply { start() }
    private val handler = Handler(thread.looper)
    private val state = MeshSessionStateMachine()
    private val manager = MeshManagerApi(appContext)
    private val candidates = LinkedHashMap<String, Candidate>()
    private val writeQueue = ArrayDeque<ByteArray>()
    private var network: MeshNetwork? = null
    private var gatt: BluetoothGatt? = null
    private var dataIn: BluetoothGattCharacteristic? = null
    private var dataOut: BluetoothGattCharacteristic? = null
    private var active: Candidate? = null
    private var pendingAddress: String? = null
    private var pendingConfigurationNode: Int? = null
    private var pendingAuthData: ByteArray? = null
    private var pendingNodeName: String? = null
    private var packetSize = DEFAULT_PACKET_SIZE
    private var writeActive = false
    @Volatile private var ready = false

    /**
     * Set immediately before the deliberate post-provisioning `gatt.disconnect()`.
     *
     * PB-GATT and Proxy are two different GATT services on the same node, so the bearer
     * must be torn down and re-established after provisioning completes. That disconnect
     * arrives through the very same [BluetoothGattCallback.onConnectionStateChange] path
     * as a real link loss; without this flag it was reported as an error, which aborted
     * the QR pairing attempt before the sealed Wi-Fi config could ever be sent.
     */
    private var expectedDisconnect = false

    /**
     * Relaxes the post-provisioning reconnect from "only [pendingAddress]" to "any Proxy".
     *
     * A freshly provisioned node may come back under a different BD address (BLE privacy
     * allows a resolvable private address), in which case the targeted match would never
     * fire. After [PROXY_REDISCOVERY_GRACE_MS] we therefore accept any Proxy advertiser
     * and let the mesh layer route the configuration messages.
     */
    private var allowAnyProxyReconnect = false

    init {
        manager.setMeshManagerCallbacks(this)
        manager.setProvisioningStatusCallbacks(this)
        manager.setMeshStatusCallbacks(this)
    }

    fun load() = handler.post { manager.loadMeshNetwork() }

    fun acceptScanResult(result: ScanResult) = handler.post {
        val record = result.scanRecord ?: return@post
        val provisioningData = record.getServiceData(ParcelUuid(PROVISIONING_SERVICE))
        val isProvisioning = record.serviceUuids?.contains(ParcelUuid(PROVISIONING_SERVICE)) == true
        val isProxy = record.serviceUuids?.contains(ParcelUuid(PROXY_SERVICE)) == true
        if (!isProvisioning && !isProxy) return@post
        val uuid = if (isProvisioning && provisioningData != null) {
            try { manager.getDeviceUuid(provisioningData) } catch (_: IllegalArgumentException) { null }
        } else null
        val address = try { result.device.address } catch (_: SecurityException) { return@post }
        val candidate = Candidate(result.device, uuid, isProxy)
        candidates[address] = candidate
        listener.onCandidate(address, isProxy)
        if (state.state() != MeshSessionStateMachine.State.SCANNING) return@post
        val targeted = pendingAddress
        // While a node is awaiting AppKey Add / Model App Bind we must land on its Proxy
        // service, not on a stale unprovisioned PB-GATT advertisement.
        val needProxy = pendingConfigurationNode != null
        val matchesTarget = targeted != null && targeted.equals(address, ignoreCase = true) &&
            (!needProxy || isProxy)
        val fallbackToAnyProxy = targeted != null && isProxy && allowAnyProxyReconnect
        if (matchesTarget || fallbackToAnyProxy || (targeted == null && isProxy)) {
            connect(candidate)
        }
    }

    fun provisionNode(deviceAddress: String, authData: ByteArray? = null, nodeName: String = "SmartHome Node"): Boolean {
        val normalized = deviceAddress.uppercase()
        return handler.post {
            val candidate = candidates.entries.firstOrNull { it.key.uppercase() == normalized }?.value
            if (candidate == null || candidate.provisioned || candidate.uuid == null) {
                listener.onError("PB-GATT candidate not found or has no valid device UUID")
                return@post
            }
            pendingAuthData = authData?.clone()
            pendingNodeName = nodeName
            pendingAddress = deviceAddress
            pendingConfigurationNode = null
            allowAnyProxyReconnect = false
            expectedDisconnect = false
            connect(candidate)
        }
    }

    fun getCandidateUuid(deviceAddress: String): UUID? {
        val normalized = deviceAddress.uppercase()
        return candidates.entries.firstOrNull { it.key.uppercase() == normalized }?.value?.uuid
    }

    /**
     * Raw 16-byte Mesh device UUID of a provisioned node, in advertising byte order.
     *
     * This is the only trustworthy source of `node_uuid`: it comes from the node's own
     * Mesh Provisioning Service data and is byte-for-byte the `dev_uuid` the firmware
     * feeds into HKDF. Never synthesise this value -- a mismatch silently breaks
     * AES-GCM authentication on the node.
     */
    fun getNodeUuid(unicastAddress: Int): ByteArray? {
        val node = network?.nodes?.firstOrNull { it.unicastAddress == unicastAddress } ?: return null
        return parseUuidBytes(node.uuid)
    }

    /** Unicast address of the provisioned node whose device UUID matches [uuid], if any. */
    fun findNodeAddressByUuid(uuid: UUID): Int? {
        val nodes = network?.nodes ?: return null
        val target = MeshParserUtils.uuidToBytes(uuid) ?: return null
        return nodes.firstOrNull { parseUuidBytes(it.uuid)?.contentEquals(target) == true }
            ?.unicastAddress
    }

    private fun parseUuidBytes(uuid: String?): ByteArray? {
        val text = uuid?.takeIf { it.isNotBlank() } ?: return null
        return try {
            MeshParserUtils.uuidToBytes(UUID.fromString(MeshParserUtils.formatUuid(text) ?: text))
                ?.takeIf { it.size == 16 }
        } catch (_: IllegalArgumentException) {
            null
        }
    }


    /**
     * Queues a vendor message for [destination].
     *
     * A `true` return only means the message was accepted onto the mesh I/O thread; the
     * PDU is built, encrypted and written asynchronously. Callers that need proof of
     * delivery must wait for the node's own `OP_STATUS` reply (see
     * [QrProvisioningCoordinator]) -- never treat this return value as an acknowledgement.
     */
    fun sendVendor(destination: Int, opcode: Int, payload: ByteArray): Boolean {
        if (!ready || destination !in 1..0x7fff) return false
        return handler.post {
            val appKey = network?.appKeys?.firstOrNull()
            if (appKey == null || !ready) {
                listener.onError("Mesh AppKey is unavailable; vendor message denied")
                return@post
            }
            try {
                val message = VendorModelMessageUnacked(
                    appKey, MODEL_ID_SERVER, MeshVendorCodec.COMPANY_ID, opcode, payload.clone()
                )
                manager.createMeshPdu(destination, message)
            } catch (error: IllegalArgumentException) {
                listener.onError("Vendor message rejected: ${error.message ?: "invalid parameters"}")
            }
        }
    }

    fun isReady(): Boolean = ready

    @SuppressLint("MissingPermission")
    private fun connect(candidate: Candidate) {
        if (state.state() == MeshSessionStateMachine.State.CONNECTING || active != null) return
        if (state.deviceFound() != MeshSessionStateMachine.Action.CONNECT) return
        active = candidate
        ready = false
        listener.onState(state.state(), "Connecting ${candidate.device.address}")
        try {
            gatt = candidate.device.connectGatt(appContext, false, gattCallbacks,
                BluetoothDevice.TRANSPORT_LE)
        } catch (error: SecurityException) {
            fail("BLUETOOTH_CONNECT denied: ${error.message}")
        }
    }

    @SuppressLint("MissingPermission")
    private fun discoverServices() {
        if (gatt?.discoverServices() != true) fail("GATT service discovery did not start")
    }

    private fun findBearer(gatt: BluetoothGatt): Pair<BluetoothGattCharacteristic, BluetoothGattCharacteristic>? {
        fun from(service: BluetoothGattService?, input: UUID, output: UUID): Pair<BluetoothGattCharacteristic, BluetoothGattCharacteristic>? {
            val dataIn = service?.getCharacteristic(input) ?: return null
            val dataOut = service.getCharacteristic(output) ?: return null
            val write = dataIn.properties and BluetoothGattCharacteristic.PROPERTY_WRITE_NO_RESPONSE != 0
            val notify = dataOut.properties and BluetoothGattCharacteristic.PROPERTY_NOTIFY != 0
            return if (write && notify) dataIn to dataOut else null
        }
        return from(gatt.getService(PROXY_SERVICE), PROXY_IN, PROXY_OUT)
            ?: from(gatt.getService(PROVISIONING_SERVICE), PROVISIONING_IN, PROVISIONING_OUT)
    }

    @SuppressLint("MissingPermission")
    private fun enableNotifications() {
        val localGatt = gatt ?: return fail("GATT missing during notification setup")
        val output = dataOut ?: return fail("Mesh Data Out characteristic missing")
        val descriptor = output.getDescriptor(CCCD) ?: return fail("Mesh CCCD missing")
        try {
            if (!localGatt.setCharacteristicNotification(output, true)) return fail("Local notification enable failed")
            @Suppress("DEPRECATION")
            descriptor.value = BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE
            @Suppress("DEPRECATION")
            if (!localGatt.writeDescriptor(descriptor)) fail("CCCD write did not start")
        } catch (error: SecurityException) { fail("BLUETOOTH_CONNECT denied: ${error.message}") }
    }

    @SuppressLint("MissingPermission")
    private fun enqueuePdu(pdu: ByteArray) {
        if (!ready && state.state() != MeshSessionStateMachine.State.NOTIFICATIONS) {
            // The mesh library assumes every PDU it hands the bearer is transmitted.
            // Dropping one silently left provisioning waiting for a reply that could never
            // arrive, until the caller's own timeout expired. Tear the session down instead.
            fail("Mesh PDU dropped: bearer not ready (state=${state.state()})")
            return
        }
        var offset = 0
        while (offset < pdu.size) {
            val end = minOf(pdu.size, offset + packetSize)
            writeQueue.addLast(pdu.copyOfRange(offset, end)); offset = end
        }
        writeNext()
    }

    @SuppressLint("MissingPermission")
    private fun writeNext() {
        if (writeActive) return
        val chunk = writeQueue.pollFirst() ?: return
        val localGatt = gatt ?: return fail("GATT missing during write")
        val input = dataIn ?: return fail("Mesh Data In characteristic missing")
        try {
            input.writeType = BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE
            @Suppress("DEPRECATION")
            input.value = chunk
            writeActive = true
            @Suppress("DEPRECATION")
            if (!localGatt.writeCharacteristic(input)) {
                writeActive = false; fail("Mesh GATT write did not start")
            }
        } catch (error: SecurityException) {
            writeActive = false; fail("BLUETOOTH_CONNECT denied: ${error.message}")
        }
    }

    private fun fail(detail: String) = teardown(detail, notifyError = true)

    /**
     * Drops the current GATT link and schedules a rescan.
     *
     * [notifyError] is false for the deliberate post-provisioning bearer switch, which is
     * a normal step of the flow and must not be reported to the QR coordinator as a
     * provisioning failure.
     */
    @SuppressLint("MissingPermission")
    private fun teardown(detail: String, notifyError: Boolean) {
        ready = false
        writeQueue.clear(); writeActive = false
        if (notifyError) listener.onError(detail)
        val generation = state.generation()
        state.linkLost()
        listener.onState(state.state(), detail)
        try { gatt?.disconnect(); gatt?.close() } catch (_: SecurityException) { }
        gatt = null; dataIn = null; dataOut = null; active = null
        handler.postDelayed({
            if (state.retry(generation) == MeshSessionStateMachine.Action.START_SCAN) {
                listener.onState(state.state(), "Retry scan")
            }
        }, state.retryDelayMillis())
    }

    private val gattCallbacks = object : BluetoothGattCallback() {
        override fun onConnectionStateChange(g: BluetoothGatt, status: Int, newState: Int) {
            handler.post {
                if (newState == BluetoothProfile.STATE_CONNECTED && status == BluetoothGatt.GATT_SUCCESS) {
                    if (state.connected(true) == MeshSessionStateMachine.Action.DISCOVER) discoverServices()
                } else if (gatt === g) {
                    val expected = expectedDisconnect
                    expectedDisconnect = false
                    if (expected) {
                        teardown("Switching to Proxy bearer after provisioning", notifyError = false)
                    } else {
                        fail("Mesh GATT disconnected status=$status")
                    }
                }
            }
        }
        override fun onServicesDiscovered(g: BluetoothGatt, status: Int) {
            handler.post {
                val bearer = if (status == BluetoothGatt.GATT_SUCCESS) findBearer(g) else null
                if (state.servicesDiscovered(bearer != null) != MeshSessionStateMachine.Action.REQUEST_MTU) {
                    fail("Required Mesh GATT service/characteristics missing"); return@post
                }
                dataIn = bearer!!.first; dataOut = bearer.second
                try { if (!g.requestMtu(MAX_GATT_MTU)) onMtuChanged(g, 23, BluetoothGatt.GATT_SUCCESS) }
                catch (error: SecurityException) { fail("MTU request denied: ${error.message}") }
            }
        }
        override fun onMtuChanged(g: BluetoothGatt, mtu: Int, status: Int) {
            handler.post {
                packetSize = if (status == BluetoothGatt.GATT_SUCCESS) maxOf(DEFAULT_PACKET_SIZE, mtu - 3) else DEFAULT_PACKET_SIZE
                if (state.mtuReady(true) == MeshSessionStateMachine.Action.ENABLE_NOTIFICATIONS) enableNotifications()
            }
        }
        override fun onDescriptorWrite(g: BluetoothGatt, descriptor: BluetoothGattDescriptor, status: Int) {
            handler.post {
                if (descriptor.uuid != CCCD) return@post
                if (state.notificationsReady(status == BluetoothGatt.GATT_SUCCESS) != MeshSessionStateMachine.Action.READY) {
                    fail("Mesh notification setup failed status=$status"); return@post
                }
            ready = true; listener.onState(state.state(), if (active?.provisioned == true) "Proxy ready" else "PB-GATT ready")
            if (active?.provisioned == true) startPendingConfiguration()
                val uuid = active?.uuid
                if (active?.provisioned == false && uuid != null) {
                    try { manager.identifyNode(uuid, MAX_ATTENTION_SECONDS) }
                    catch (error: IllegalArgumentException) { fail("Identify failed: ${error.message}") }
                }
            }
        }
        @Deprecated("API callback retained for Android 8-12")
        override fun onCharacteristicChanged(g: BluetoothGatt, characteristic: BluetoothGattCharacteristic) {
            val copy = characteristic.value?.clone() ?: return
            handler.post { manager.handleNotifications(packetSize, copy) }
        }
        override fun onCharacteristicChanged(g: BluetoothGatt, characteristic: BluetoothGattCharacteristic, value: ByteArray) {
            val copy = value.clone(); handler.post { manager.handleNotifications(packetSize, copy) }
        }
        @Deprecated("API callback retained for Android 8-12")
        override fun onCharacteristicWrite(g: BluetoothGatt, characteristic: BluetoothGattCharacteristic, status: Int) {
            val copy = characteristic.value?.clone() ?: byteArrayOf()
            handler.post { completeWrite(status, copy) }
        }
    }

    private fun completeWrite(status: Int, data: ByteArray) {
        writeActive = false
        if (status != BluetoothGatt.GATT_SUCCESS) return fail("Mesh GATT write failed status=$status")
        manager.handleWriteCallbacks(packetSize, data)
        writeNext()
    }

    private fun startPendingConfiguration() {
        val destination = pendingConfigurationNode ?: return
        val mesh = network ?: return fail("Mesh network unavailable for node configuration")
        val appKey = mesh.appKeys.firstOrNull() ?: return fail("AppKey unavailable for node configuration")
        val netKey = mesh.primaryNetworkKey ?: return fail("Primary NetKey unavailable for node configuration")
        try { manager.createMeshPdu(destination, ConfigAppKeyAdd(netKey, appKey)) }
        catch (error: IllegalArgumentException) { fail("AppKey Add rejected: ${error.message}") }
    }

    override fun onNetworkLoaded(meshNetwork: MeshNetwork) {
        handler.post {
            network = meshNetwork
            if (meshNetwork.appKeys.isEmpty()) meshNetwork.addAppKey(meshNetwork.createAppKey())
            if (state.start() == MeshSessionStateMachine.Action.START_SCAN) listener.onState(state.state(), "Mesh network loaded")
        }
    }
    override fun onNetworkUpdated(meshNetwork: MeshNetwork) { network = meshNetwork }
    override fun onNetworkLoadFailed(error: String) {
        handler.post {
            // First install has no selected network. Corrupt/import failures are not overwritten.
            if (error.contains("not found", true) || error.contains("no network", true)) manager.createMeshNetwork()
            else listener.onError("Mesh network load failed: $error")
        }
    }
    override fun onNetworkImported(meshNetwork: MeshNetwork) { network = meshNetwork }
    override fun onNetworkImportFailed(error: String) { listener.onError("Mesh network import failed: $error") }
    override fun sendProvisioningPdu(meshNode: UnprovisionedMeshNode, pdu: ByteArray) = enqueuePdu(pdu)
    override fun onMeshPduCreated(pdu: ByteArray) = enqueuePdu(pdu)
    override fun getMtu(): Int = packetSize

    override fun onProvisioningStateChanged(node: UnprovisionedMeshNode, status: ProvisioningState.States, data: ByteArray?) {
        if (status == ProvisioningState.States.PROVISIONING_AUTHENTICATION_STATIC_OOB_WAITING) {
            val auth = pendingAuthData
            if (auth != null) {
                try {
                    val hex = no.nordicsemi.android.mesh.utils.MeshParserUtils.bytesToHex(auth, false)
                    manager.setProvisioningAuthentication(hex)
                } catch (e: Exception) {
                    fail("Failed to set static OOB auth data: ${e.message}")
                }
            } else {
                fail("Static OOB required by node but none was provided")
            }
            return
        }
        if (status != ProvisioningState.States.PROVISIONING_CAPABILITIES) return
        handler.post {
            val capabilities = node.provisioningCapabilities ?: return@post fail("Missing provisioning capabilities")
            val methods = capabilities.availableOOBTypes
            val supportsStaticOob = methods.contains(AuthenticationOOBMethods.STATIC_OOB_AUTHENTICATION)
            val supportsNoOob = methods.contains(AuthenticationOOBMethods.NO_OOB_AUTHENTICATION)

            if (capabilities.isPublicKeyOobSupported || (!supportsStaticOob && !supportsNoOob)) {
                fail("Node requires unsupported OOB method; provisioning denied")
                return@post
            }

            val mesh = network ?: return@post fail("Mesh network unavailable")
            try {
                mesh.assignUnicastAddress(mesh.nextAvailableUnicastAddress(capabilities.numberOfElements.toInt(), mesh.selectedProvisioner))
                node.nodeName = pendingNodeName ?: "SmartHome Node"
                if (supportsStaticOob && pendingAuthData != null) {
                    manager.startProvisioningWithStaticOOB(node)
                } else {
                    manager.startProvisioning(node)
                }
            } catch (error: IllegalArgumentException) { fail("Provisioning start failed: ${error.message}") }
        }
    }

    override fun onProvisioningFailed(node: UnprovisionedMeshNode, status: ProvisioningState.States, data: ByteArray) {
        handler.post {
            pendingAuthData?.let { java.util.Arrays.fill(it, 0.toByte()) }
            pendingAuthData = null
            pendingNodeName = null
            fail("Provisioning failed: $status")
        }
    }
    override fun onProvisioningCompleted(node: ProvisionedMeshNode, status: ProvisioningState.States, data: ByteArray) {
        handler.post {
            pendingAuthData?.let { java.util.Arrays.fill(it, 0.toByte()) }
            pendingAuthData = null
            pendingNodeName = null
            listener.onProvisioned(node.unicastAddress)
            pendingConfigurationNode = node.unicastAddress
            allowAnyProxyReconnect = false
            val configuring = node.unicastAddress
            handler.postDelayed({
                if (pendingConfigurationNode == configuring) allowAnyProxyReconnect = true
            }, PROXY_REDISCOVERY_GRACE_MS)
            // pendingAddress is deliberately kept: the AppKey Add / Model App Bind that
            // follows must reach THIS node. Both nodes run with Relay disabled, so a
            // proxy link to a different node cannot forward configuration to it.
            expectedDisconnect = true
            try { gatt?.disconnect() } catch (_: SecurityException) { }
        }
    }


    override fun onTransactionFailed(dst: Int, hasIncompleteTimerExpired: Boolean) { listener.onError("Mesh transaction failed dst=0x${dst.toString(16)}") }
    override fun onUnknownPduReceived(src: Int, accessPayload: ByteArray) { listener.onError("Unknown Mesh PDU from 0x${src.toString(16)}") }
    override fun onBlockAcknowledgementProcessed(dst: Int, message: ControlMessage) = Unit
    override fun onBlockAcknowledgementReceived(src: Int, message: ControlMessage) = Unit
    override fun onHeartbeatMessageReceived(src: Int, message: ControlMessage) = Unit
    override fun onMeshMessageProcessed(dst: Int, meshMessage: MeshMessage) = Unit
    override fun onMeshMessageReceived(src: Int, meshMessage: MeshMessage) {
        val configurationNode = pendingConfigurationNode
        if (configurationNode != null && src == configurationNode) {
            when (meshMessage) {
                is ConfigAppKeyStatus -> {
                    if (!meshMessage.isSuccessful) return fail("Config AppKey Add denied by node")
                    val appKey = network?.appKeys?.firstOrNull() ?: return fail("AppKey disappeared during configuration")
                    try { manager.createMeshPdu(src, ConfigModelAppBind(src, VENDOR_MODEL_ID_SERVER, appKey.keyIndex)) }
                    catch (error: IllegalArgumentException) { return fail("Vendor Model App Bind rejected: ${error.message}") }
                    return
                }
                is ConfigModelAppStatus -> {
                    if (!meshMessage.isSuccessful || meshMessage.modelIdentifier != VENDOR_MODEL_ID_SERVER) {
                        return fail("Vendor Model App Bind denied by node")
                    }
                    pendingConfigurationNode = null
                    pendingAddress = null
                    allowAnyProxyReconnect = false
                    listener.onConfigured(src)
                    return
                }
            }
        }
        val vendor = meshMessage as? VendorModelMessageStatus ?: return
        if (vendor.companyIdentifier != MeshVendorCodec.COMPANY_ID) return
        val access = vendor.accessPayload
        if (access.size < 4) return
        val opcode = vendor.opCode and 0x3f
        try { listener.onVendorMessage(src, opcode, MeshVendorCodec.decode(opcode, access.copyOfRange(3, access.size))) }
        catch (error: ProtocolException) { listener.onError("Rejected vendor payload from 0x${src.toString(16)}: ${error.message}") }
    }
    override fun onMessageDecryptionFailed(meshLayer: String, errorMessage: String) { listener.onError("Mesh decrypt failed at $meshLayer") }

    @SuppressLint("MissingPermission")
    override fun close() {
        ready = false
        handler.post {
            state.stop(); writeQueue.clear()
            try { gatt?.disconnect(); gatt?.close() } catch (_: SecurityException) { }
            gatt = null
            thread.quitSafely()
        }
    }
}
