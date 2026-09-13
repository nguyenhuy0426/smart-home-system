package com.android.smarthome.gateway

import android.util.Log
import com.android.smarthome.security.OAuthBackendHandler

/**
 * Single source of truth for `ingest_hmac_secret`, the HMAC-SHA256 key shared between
 * the gateway telemetry receiver and every node's `auth_key` NVS entry.
 *
 * Both sides read it from here: [WifiDataReceiver] to verify incoming telemetry, and the
 * QR provisioning flow to hand the key to a freshly paired node. Loading it in one place
 * keeps the two from drifting apart.
 *
 * There is no built-in default. If the operator has not provisioned the secret, every
 * caller fails closed: telemetry is rejected with HTTP 503 and provisioning refuses to
 * transmit. A shipped default would be a network-wide known key.
 */
object GatewayIngestSecret {

    private const val TAG = "GatewayIngestSecret"
    private const val KEY = "ingest_hmac_secret"

    /** Matches `MIN_AUTH_KEY_LENGTH` in the firmware's `ingest_auth.c`. */
    const val MIN_LENGTH = 32

    /** The node stores the key in a `char auth_key[65]`, so 64 chars is the ceiling. */
    const val MAX_LENGTH = 64

    /**
     * @return the configured secret, or null when it is absent or does not meet the
     *         length contract the firmware enforces. Never returns a placeholder.
     */
    fun load(): String? {
        val secret = OAuthBackendHandler.loadSecrets()
            ?.optString(KEY)
            ?.trim()
            ?.takeIf { it.isNotEmpty() }
        if (secret == null) {
            Log.w(TAG, "$KEY is not configured; ingest and provisioning fail closed")
            return null
        }
        if (secret.length !in MIN_LENGTH..MAX_LENGTH) {
            Log.w(TAG, "$KEY must be $MIN_LENGTH..$MAX_LENGTH characters; ignoring it")
            return null
        }
        return secret
    }
}
