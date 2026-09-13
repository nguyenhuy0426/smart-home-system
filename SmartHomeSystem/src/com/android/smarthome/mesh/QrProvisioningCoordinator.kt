package com.android.smarthome.mesh

import android.os.Handler
import android.os.Looper
import android.util.Log
import java.util.Arrays

/**
 * Drives one end-to-end QR provisioning attempt, in the order the protocol requires:
 *
 *  1. match a scanned unprovisioned node against the NODEID decoded from the QR,
 *  2. run BLE Mesh Static OOB provisioning using the 16-byte OOB secret from the QR,
 *  3. wait for AppKey add + vendor model bind to finish,
 *  4. read back the node's **real** device UUID and only then seal and send the
 *     Wi-Fi credentials with `K_seal = HKDF(oob, salt = node_uuid)`,
 *  5. wait for the node's OP_STATUS acknowledgement before reporting success.
 *
 * Step 4 must never run against a synthesised UUID: the node derives its half of the
 * key from its own `dev_uuid`, so any other value produces a key and an AAD the node
 * cannot reproduce, and the sealed configuration is silently discarded.
 *
 * Credentials live in caller-owned `CharArray`s for the lifetime of the attempt and are
 * zeroized on every exit path, success or failure.
 */
class QrProvisioningCoordinator(
    private val controller: NordicMeshController,
    private val mainHandler: Handler = Handler(Looper.getMainLooper()),
) {

    companion object {
        private const val TAG = "QrProvisioning"

        /** Node keeps its pairing window open for 120 s; give up comfortably inside it. */
        const val ATTEMPT_TIMEOUT_MS = 100_000L

        /**
         * How long to wait for the node's OP_STATUS answer to OP_SET_CONFIG. The node
         * replies from the vendor model callback, before its 1500 ms reboot delay, so a
         * healthy link answers in well under a second; the margin covers segmented
         * transport retransmissions over the proxy link.
         */
        const val ACK_TIMEOUT_MS = 15_000L
    }

    private class Attempt(
        val nodeId: String,
        val oobSecret: ByteArray,
        val ssid: CharArray,
        val password: CharArray,
        val gatewayIp: String,
        val roomId: String,
        val authKey: String,
        val callback: (Boolean, String) -> Unit,
    ) {
        var provisioningStarted = false
        var finished = false

        /** Unicast of the node the sealed OP_SET_CONFIG went to; 0 until it is sent. */
        var targetAddress = 0
        var configSent = false
    }

    private val lock = Any()
    private var attempt: Attempt? = null

    private val timeoutRunnable = Runnable {
        finish(false, "Hết thời gian ghép nối. Hãy bật lại chế độ pairing trên node và thử lại.")
    }

    /**
     * The configuration left the phone but the node never acknowledged it. That is not a
     * confirmed success: the message may have been lost on the proxy link, or the node may
     * have rejected it after we stopped listening. Report it as such rather than claiming
     * the node is configured.
     */
    private val ackTimeoutRunnable = Runnable {
        finish(false, "Đã gửi cấu hình nhưng node không phản hồi. Hãy kiểm tra node và thử lại.")
    }

    /**
     * @return false if another attempt is already running (they must not interleave:
     *         the controller tracks a single pending provisioning target).
     */
    fun start(
        nodeId: String,
        oobSecret: ByteArray,
        ssid: CharArray,
        password: CharArray,
        gatewayIp: String,
        roomId: String,
        authKey: String,
        knownNodes: List<BleMeshService.DiscoveredNode>,
        callback: (Boolean, String) -> Unit,
    ): Boolean {
        val pending = Attempt(
            nodeId = nodeId,
            oobSecret = oobSecret.copyOf(),
            ssid = ssid,
            password = password,
            gatewayIp = gatewayIp,
            roomId = roomId,
            authKey = authKey,
            callback = callback,
        )
        synchronized(lock) {
            if (attempt != null) return false
            attempt = pending
        }
        mainHandler.postDelayed(timeoutRunnable, ATTEMPT_TIMEOUT_MS)
        knownNodes.forEach { onCandidate(it.address, it.name, it.isProxy) }
        return true
    }

    fun isBusy(): Boolean = synchronized(lock) { attempt != null }

    /** Fed from the BLE scan callback for every advertisement seen. */
    fun onCandidate(address: String, advertisedName: String?, provisioned: Boolean) {
        val current = synchronized(lock) {
            val a = attempt ?: return
            if (a.provisioningStarted || provisioned) return
            if (!a.nodeId.equals(advertisedName?.trim(), ignoreCase = true)) return
            a.provisioningStarted = true
            a
        }
        Log.i(TAG, "Matched QR NODEID to advertising node; starting Static OOB provisioning")
        if (!controller.provisionNode(address, current.oobSecret, current.nodeId)) {
            finish(false, "Không thể bắt đầu phiên provisioning BLE Mesh")
        }
    }

    fun onProvisioningFailed(detail: String) {
        val current = synchronized(lock) { attempt ?: return }
        if (!current.provisioningStarted) return
        if (current.configSent) {
            // Expected at this point: the node reboots ~1500 ms after acknowledging, which
            // drops the proxy link. Let the ack (or [ackTimeoutRunnable]) decide the verdict.
            Log.i(TAG, "Ignoring link error while waiting for SET_CONFIG ack: $detail")
            return
        }
        finish(false, detail)
    }

    /**
     * Vendor traffic from the mesh. Only the node's OP_STATUS answer to our OP_SET_CONFIG
     * concludes an attempt; everything else belongs to normal operation and is ignored.
     */
    fun onVendorMessage(source: Int, opcode: Int, value: Any) {
        val current = synchronized(lock) { attempt ?: return }
        if (!current.configSent || source != current.targetAddress) return
        if (opcode != MeshVendorCodec.OP_STATUS) return
        val status = value as? MeshMessages.SetConfigStatus ?: return
        mainHandler.removeCallbacks(ackTimeoutRunnable)
        val detail = MeshVendorCodec.describeSetConfigStatus(status.code)
        finish(status.isOk, if (status.isOk) "${current.nodeId}: $detail" else detail)
    }

    /**
     * Called once the node has the AppKey bound to the vendor model, which is the first
     * moment a vendor message can actually reach it.
     */
    fun onConfigured(unicastAddress: Int) {
        val current = synchronized(lock) { attempt ?: return }

        val nodeUuid = controller.getNodeUuid(unicastAddress)
        if (nodeUuid == null) {
            finish(false, "Không đọc được UUID thật của node; từ chối gửi cấu hình")
            return
        }

        val payload = try {
            MeshVendorCodec.encodeSealedSetConfig(
                current.oobSecret,
                nodeUuid,
                current.ssid,
                current.password,
                current.gatewayIp,
                current.nodeId,
                current.roomId,
                current.authKey,
            )
        } catch (error: RuntimeException) {
            // sealConfig()'s bound checks name the offending field and its length,
            // never its value, so the message is safe to put in front of the user --
            // and it is the only thing that distinguishes "room id too long" from
            // "node out of range", since the node itself can only answer with an
            // undifferentiated parse failure.
            val detail = error.message?.takeIf { it.isNotBlank() } ?: error.javaClass.simpleName
            finish(false, "Không thể mã hoá cấu hình: $detail")
            return
        }

        val sent = try {
            controller.sendVendor(unicastAddress, MeshVendorCodec.OP_SET_CONFIG, payload)
        } finally {
            Arrays.fill(payload, 0.toByte())
        }

        if (!sent) {
            finish(false, "Không gửi được gói cấu hình tới ${current.nodeId}")
            return
        }

        // `sent` only means the PDU was queued on the mesh I/O thread. The attempt is not
        // a success until the node answers with MESH_VND_CFG_STATUS_OK.
        synchronized(lock) {
            if (attempt !== current || current.finished) return
            current.targetAddress = unicastAddress
            current.configSent = true
        }
        mainHandler.postDelayed(ackTimeoutRunnable, ACK_TIMEOUT_MS)
    }

    fun cancel(reason: String) {
        if (isBusy()) finish(false, reason)
    }

    private fun finish(success: Boolean, message: String) {
        val current = synchronized(lock) {
            val a = attempt ?: return
            if (a.finished) return
            a.finished = true
            attempt = null
            a
        }
        mainHandler.removeCallbacks(timeoutRunnable)
        mainHandler.removeCallbacks(ackTimeoutRunnable)
        Arrays.fill(current.oobSecret, 0.toByte())
        Arrays.fill(current.ssid, '\u0000')
        Arrays.fill(current.password, '\u0000')
        mainHandler.post { current.callback(success, message) }
    }
}
