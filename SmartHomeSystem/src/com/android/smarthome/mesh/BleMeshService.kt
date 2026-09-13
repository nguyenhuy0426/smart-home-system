package com.android.smarthome.mesh

import android.app.Service
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothManager
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanFilter
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.Context
import android.content.Intent
import android.os.Binder
import android.os.IBinder
import android.os.ParcelUuid
import android.util.Log
import java.util.UUID

class BleMeshService : Service() {

    private val binder = LocalBinder()
    private var bluetoothAdapter: BluetoothAdapter? = null
    private var isScanning = false
    private lateinit var controller: NordicMeshController
    private var qrProvisioning: QrProvisioningCoordinator? = null
    private val vendorListeners = LinkedHashSet<(Int, Int, Any) -> Unit>()

    companion object {
        private const val TAG = "BleMeshService"
        // Bluetooth Mesh Provisioning Service UUID for PB-GATT discovery.
        val MESH_SERVICE_UUID: UUID = UUID.fromString("00001827-0000-1000-8000-00805f9b34fb")
        val MESH_PROXY_UUID: UUID = UUID.fromString("00001828-0000-1000-8000-00805f9b34fb")
    }

    inner class LocalBinder : Binder() {
        fun getService(): BleMeshService = this@BleMeshService
    }

    override fun onCreate() {
        super.onCreate()
        Log.i(TAG, "BLE Mesh Service initializing...")
        val bluetoothManager = getSystemService(Context.BLUETOOTH_SERVICE) as BluetoothManager
        bluetoothAdapter = bluetoothManager.adapter
        controller = NordicMeshController(this, object : NordicMeshController.Listener {
            override fun onState(state: MeshSessionStateMachine.State, detail: String) {
                Log.i(TAG, "Mesh state=$state detail=$detail")
                if (state == MeshSessionStateMachine.State.SCANNING) startScanning()
                if (state == MeshSessionStateMachine.State.CONNECTING) stopScanning()
            }
            override fun onCandidate(address: String, provisioned: Boolean) {
                Log.i(TAG, "Mesh candidate address=$address proxy=$provisioned")
            }
            override fun onProvisioned(nodeAddress: Int) {
                Log.i(TAG, "Mesh provisioning complete node=0x${nodeAddress.toString(16)}")
                startScanning()
            }
            override fun onConfigured(nodeAddress: Int) {
                Log.i(TAG, "AppKey bound to access vendor model node=0x${nodeAddress.toString(16)}")
                qrProvisioning?.onConfigured(nodeAddress)
            }
            override fun onVendorMessage(source: Int, opcode: Int, value: Any) {
                // A running QR attempt has to see the node's OP_STATUS answer; without it
                // provisioning could only ever report "sent", never "accepted".
                qrProvisioning?.onVendorMessage(source, opcode, value)
                synchronized(vendorListeners) { vendorListeners.toList() }
                    .forEach { it(source, opcode, value) }
            }
            override fun onError(detail: String) {
                Log.e(TAG, detail)
                qrProvisioning?.onProvisioningFailed(detail)
            }
        })
        qrProvisioning = QrProvisioningCoordinator(controller)
        controller.load()
        startScanning()
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        return START_STICKY;
    }

    override fun onBind(intent: Intent?): IBinder {
        return binder
    }

    fun startScanning() {
        if (isScanning) return
        val scanner = bluetoothAdapter?.bluetoothLeScanner
        if (scanner == null) {
            Log.e(TAG, "BluetoothLeScanner not available (Bluetooth disabled or unsupported)")
            return
        }

        val filters = listOf(
            ScanFilter.Builder()
                .setServiceUuid(ParcelUuid(MESH_SERVICE_UUID))
                .build(),
            ScanFilter.Builder()
                .setServiceUuid(ParcelUuid(MESH_PROXY_UUID))
                .build()
        )
        val settings = ScanSettings.Builder()
            .setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY)
            .build()

        try {
            isScanning = true
            scanner.startScan(filters, settings, scanCallback)
            Log.i(TAG, "Started BLE Mesh scanning for unprovisioned nodes")
        } catch (e: SecurityException) {
            Log.e(TAG, "Permission denied for BLE scanning", e)
        }
    }

    fun stopScanning() {
        if (!isScanning) return
        val scanner = bluetoothAdapter?.bluetoothLeScanner
        try {
            scanner?.stopScan(scanCallback)
            isScanning = false
            Log.i(TAG, "Stopped BLE Mesh scanning")
        } catch (e: SecurityException) {
            Log.e(TAG, "Permission denied for stopping BLE scanning", e)
        }
    }

    fun provisionNode(deviceAddress: String, authData: ByteArray? = null, nodeName: String = "SmartHome Node"): Boolean =
        controller.provisionNode(deviceAddress, authData, nodeName)

    fun getCandidateUuid(deviceAddress: String): UUID? = controller.getCandidateUuid(deviceAddress)

    fun sendVendor(destination: Int, opcode: Int, payload: ByteArray): Boolean =
        controller.sendVendor(destination, opcode, payload)

    fun isReady(): Boolean = controller.isReady()


    fun addVendorListener(listener: (Int, Int, Any) -> Unit) {
        synchronized(vendorListeners) { vendorListeners.add(listener) }
    }

    fun removeVendorListener(listener: (Int, Int, Any) -> Unit) {
        synchronized(vendorListeners) { vendorListeners.remove(listener) }
    }

    data class DiscoveredNode(
        val address: String,
        val name: String,
        val rssi: Int,
        val isProxy: Boolean
    )

    private val discoveredNodesMap = LinkedHashMap<String, DiscoveredNode>()
    private val discoveryListeners = LinkedHashSet<(List<DiscoveredNode>) -> Unit>()

    fun getDiscoveredNodes(): List<DiscoveredNode> {
        synchronized(discoveredNodesMap) {
            return discoveredNodesMap.values.toList()
        }
    }

    fun addDiscoveryListener(listener: (List<DiscoveredNode>) -> Unit) {
        synchronized(discoveryListeners) {
            discoveryListeners.add(listener)
            listener(getDiscoveredNodes())
        }
    }

    fun removeDiscoveryListener(listener: (List<DiscoveredNode>) -> Unit) {
        synchronized(discoveryListeners) {
            discoveryListeners.remove(listener)
        }
    }

    /**
     * Runs the full QR pairing sequence: match the advertising node against the scanned
     * NODEID, provision it with the QR's Static OOB secret, then seal the credentials
     * against the node's real device UUID and deliver them.
     *
     * There is deliberately no plaintext counterpart. `OP_SET_CONFIG` carries Wi-Fi
     * credentials, and the firmware rejects any payload that is not sealed (version 0x02).
     */
    fun provisionWithQr(
        nodeId: String,
        oobSecret: ByteArray,
        ssid: CharArray,
        pass: CharArray,
        gatewayIp: String,
        roomId: String,
        authKey: String,
        callback: (Boolean, String) -> Unit
    ): Boolean = qrProvisioning?.start(
        nodeId = nodeId,
        oobSecret = oobSecret,
        ssid = ssid,
        password = pass,
        gatewayIp = gatewayIp,
        roomId = roomId,
        authKey = authKey,
        knownNodes = getDiscoveredNodes(),
        callback = callback,
    ) ?: false


    fun sendKeypadCommand(destination: Int = 0x0002, cmd: String): Boolean {
        val payload = cmd.toByteArray(java.nio.charset.StandardCharsets.UTF_8)
        return sendVendor(destination, MeshVendorCodec.OP_KEYPAD_CMD, payload)
    }

    fun sendRelayControl(destination: Int = 0x0002, unlock: Boolean): Boolean {
        val payload = byteArrayOf(if (unlock) 1 else 0)
        return sendVendor(destination, MeshVendorCodec.OP_RELAY_CTRL, payload)
    }

    private val scanCallback = object : ScanCallback() {
        override fun onScanResult(callbackType: Int, result: ScanResult?) {
            result?.let(controller::acceptScanResult)
            result?.device?.let { device ->
                try {
                    val address = device.address
                    val name = result.scanRecord?.deviceName
                        ?: (if (device.name.isNullOrBlank()) "SmartHome Node" else device.name)
                    val rssi = result.rssi
                    val isProxy = result.scanRecord?.serviceUuids?.contains(ParcelUuid(MESH_PROXY_UUID)) == true
                    val node = DiscoveredNode(address, name, rssi, isProxy)
                    synchronized(discoveredNodesMap) {
                        discoveredNodesMap[address] = node
                    }
                    val currentList = getDiscoveredNodes()
                    synchronized(discoveryListeners) { discoveryListeners.toList() }
                        .forEach { it(currentList) }
                    Log.i(TAG, "Found BLE node: $name [$address] (rssi: $rssi dBm, proxy: $isProxy)")
                    qrProvisioning?.onCandidate(address, result.scanRecord?.deviceName, isProxy)
                } catch (e: SecurityException) {
                    Log.w(TAG, "Cannot read device details due to permission restrictions")
                }
            }
        }

        override fun onScanFailed(errorCode: Int) {
            Log.e(TAG, "BLE Scan failed with error code $errorCode")
        }
    }

    override fun onDestroy() {
        stopScanning()
        if (::controller.isInitialized) controller.close()
        super.onDestroy()
    }
}
