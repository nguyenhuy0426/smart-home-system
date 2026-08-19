package com.android.smarthome.video

import android.content.Context
import android.content.SharedPreferences
import android.util.Log
import org.json.JSONArray
import org.json.JSONObject
import java.net.URI

/**
 * Manages persistent RTSP camera source configurations.
 * Saves and retrieves RTSP URLs, ports, and authentication tokens across app and gateway reboots.
 */
object CameraConfigStore {
    private const val TAG = "CameraConfigStore"
    private const val PREFS_NAME = "smarthome_camera_config"
    private const val KEY_RTSP_URL = "camera_rtsp_url"
    private const val KEY_RTSP_PORT = "camera_rtsp_port"
    private const val KEY_RTSP_AUTH_KEY = "camera_auth_key"
    private const val KEY_USE_REMOTE = "camera_use_remote"

    const val DEFAULT_RTSP_URL = "rtsp://192.168.1.150:554/live"
    const val DEFAULT_RTSP_PORT = 554

    data class CameraConfig(
        val url: String,
        val port: Int,
        val authKey: String,
        val useRemote: Boolean
    )

    private fun prefs(context: Context): SharedPreferences {
        return context.applicationContext.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
    }

    fun saveConfig(context: Context, url: String, port: Int, authKey: String, useRemote: Boolean = true) {
        prefs(context).edit()
            .putString(KEY_RTSP_URL, url.trim())
            .putInt(KEY_RTSP_PORT, if (port in 1..65535) port else DEFAULT_RTSP_PORT)
            .putString(KEY_RTSP_AUTH_KEY, authKey.trim())
            .putBoolean(KEY_USE_REMOTE, useRemote)
            .apply()
        Log.i(TAG, "Saved camera RTSP configuration: url=$url, port=$port, remote=$useRemote")
    }

    fun loadConfig(context: Context): CameraConfig {
        val p = prefs(context)
        val url = p.getString(KEY_RTSP_URL, null) ?: DEFAULT_RTSP_URL
        val port = p.getInt(KEY_RTSP_PORT, DEFAULT_RTSP_PORT)
        val authKey = p.getString(KEY_RTSP_AUTH_KEY, "") ?: ""
        val useRemote = p.getBoolean(KEY_USE_REMOTE, true)
        return CameraConfig(url, port, authKey, useRemote)
    }

    /**
     * Converts a user-provided RTSP URL (e.g. rtsp://192.168.1.150:554/live) into a CameraSource.
     */
    fun parseToCameraSource(
        nodeId: String = "cam_01",
        roomId: String = "living_room",
        rtspUrl: String,
        fallbackPort: Int = DEFAULT_RTSP_PORT,
        authKey: String = ""
    ): RtspFrameReceiver.CameraSource? {
        return try {
            val uri = URI(rtspUrl.trim())
            val host = uri.host ?: return null
            val port = if (uri.port > 0) uri.port else fallbackPort
            val path = if (!uri.path.isNullOrBlank()) uri.path else "/live"
            val validKey = if (authKey.matches(Regex("[0-9A-Fa-f]{64}"))) authKey else "00".repeat(32)

            RtspFrameReceiver.CameraSource(
                nodeId = nodeId,
                roomId = roomId,
                host = host,
                port = port,
                streamPath = if (path.startsWith("/")) path else "/$path",
                authKey = validKey
            )
        } catch (e: Exception) {
            Log.e(TAG, "Failed to parse RTSP URL: $rtspUrl", e)
            null
        }
    }
}
