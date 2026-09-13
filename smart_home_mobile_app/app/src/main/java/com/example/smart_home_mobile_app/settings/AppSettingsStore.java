package com.example.smart_home_mobile_app.settings;

import android.content.Context;
import android.content.SharedPreferences;

import java.util.regex.Pattern;

/**
 * Lưu trữ tuỳ chọn cục bộ của app điện thoại.
 *
 * <p>Tên file preferences và tên khoá được giữ trùng với app AOSP
 * ({@code ThemeManager}, {@code LanguageManager}, {@code CameraConfigStore}) để hai bên
 * mô tả cùng một khái niệm bằng cùng một tên. Đây là bộ nhớ riêng của từng app —
 * không phải kênh đồng bộ giữa hai thiết bị.
 *
 * <p>Khoá xác thực RTSP là thông tin nhạy cảm: không bao giờ ghi ra log.
 */
public final class AppSettingsStore {

    private static final String THEME_PREFS = "smarthome_theme_prefs";
    private static final String KEY_THEME = "selected_app_theme";
    private static final String KEY_GLASS_OPACITY = "selected_glass_opacity";

    private static final String LANGUAGE_PREFS = "smarthome_language_prefs";
    private static final String KEY_LANGUAGE = "selected_app_language";

    private static final String CAMERA_PREFS = "smarthome_camera_config";
    private static final String KEY_RTSP_URL = "camera_rtsp_url";
    private static final String KEY_RTSP_PORT = "camera_rtsp_port";
    private static final String KEY_RTSP_AUTH_KEY = "camera_auth_key";
    private static final String KEY_USE_REMOTE = "camera_use_remote";

    public static final float MIN_GLASS_OPACITY = 0.40f;
    public static final float MAX_GLASS_OPACITY = 1.0f;
    public static final float DEFAULT_GLASS_OPACITY = 0.88f;

    public static final String DEFAULT_RTSP_URL = "rtsp://192.168.1.150:554/live";
    public static final int DEFAULT_RTSP_PORT = 554;
    public static final int MIN_PORT = 1;
    public static final int MAX_PORT = 65535;

    /** Khoá xác thực camera là 64 ký tự hex, giống ràng buộc phía AOSP. */
    private static final Pattern AUTH_KEY_PATTERN = Pattern.compile("[0-9A-Fa-f]{64}");
    private static final int MAX_URL_LENGTH = 2048;

    private final Context appContext;

    public AppSettingsStore(Context context) {
        this.appContext = context.getApplicationContext();
    }

    // ---------- Giao diện ----------

    public AppThemeMode themeMode() {
        return AppThemeMode.fromCode(
                themePrefs().getString(KEY_THEME, AppThemeMode.GOLD_DARKEN_LIQUID.code));
    }

    public void setThemeMode(AppThemeMode mode) {
        themePrefs().edit().putString(KEY_THEME, mode.code).apply();
    }

    public float glassOpacity() {
        return clampOpacity(themePrefs().getFloat(KEY_GLASS_OPACITY, DEFAULT_GLASS_OPACITY));
    }

    public void setGlassOpacity(float value) {
        themePrefs().edit().putFloat(KEY_GLASS_OPACITY, clampOpacity(value)).apply();
    }

    public static float clampOpacity(float value) {
        if (Float.isNaN(value)) return DEFAULT_GLASS_OPACITY;
        return Math.max(MIN_GLASS_OPACITY, Math.min(MAX_GLASS_OPACITY, value));
    }

    // ---------- Ngôn ngữ ----------

    public AppLanguage language() {
        return AppLanguage.fromCode(
                languagePrefs().getString(KEY_LANGUAGE, AppLanguage.AUTO.code));
    }

    public void setLanguage(AppLanguage language) {
        languagePrefs().edit().putString(KEY_LANGUAGE, language.code).apply();
    }

    // ---------- Camera RTSP ----------

    public CameraConfig cameraConfig() {
        SharedPreferences prefs = cameraPrefs();
        String url = prefs.getString(KEY_RTSP_URL, DEFAULT_RTSP_URL);
        if (url == null || url.isEmpty()) url = DEFAULT_RTSP_URL;
        String authKey = prefs.getString(KEY_RTSP_AUTH_KEY, "");
        return new CameraConfig(
                url,
                prefs.getInt(KEY_RTSP_PORT, DEFAULT_RTSP_PORT),
                authKey == null ? "" : authKey,
                prefs.getBoolean(KEY_USE_REMOTE, true));
    }

    public void saveCameraConfig(CameraConfig config) {
        cameraPrefs().edit()
                .putString(KEY_RTSP_URL, config.url)
                .putInt(KEY_RTSP_PORT, config.port)
                .putString(KEY_RTSP_AUTH_KEY, config.authKey)
                .putBoolean(KEY_USE_REMOTE, config.useRemote)
                .apply();
    }

    /** Cổng hợp lệ 1..65535; giá trị ngoài khoảng hoặc không phải số trả về mặc định 554. */
    public static int parsePort(String raw) {
        if (raw == null) return DEFAULT_RTSP_PORT;
        try {
            int port = Integer.parseInt(raw.trim());
            return (port >= MIN_PORT && port <= MAX_PORT) ? port : DEFAULT_RTSP_PORT;
        } catch (NumberFormatException error) {
            return DEFAULT_RTSP_PORT;
        }
    }

    /** Rỗng là hợp lệ (không dùng xác thực); ngược lại phải đúng 64 ký tự hex. */
    public static boolean isAuthKeyAcceptable(String raw) {
        if (raw == null) return true;
        String trimmed = raw.trim();
        return trimmed.isEmpty() || AUTH_KEY_PATTERN.matcher(trimmed).matches();
    }

    public static boolean isUrlLengthAcceptable(String raw) {
        return raw != null && raw.length() <= MAX_URL_LENGTH;
    }

    private SharedPreferences themePrefs() {
        return appContext.getSharedPreferences(THEME_PREFS, Context.MODE_PRIVATE);
    }

    private SharedPreferences languagePrefs() {
        return appContext.getSharedPreferences(LANGUAGE_PREFS, Context.MODE_PRIVATE);
    }

    private SharedPreferences cameraPrefs() {
        return appContext.getSharedPreferences(CAMERA_PREFS, Context.MODE_PRIVATE);
    }

    /** Ảnh chụp bất biến của cấu hình camera. */
    public static final class CameraConfig {
        public final String url;
        public final int port;
        public final String authKey;
        public final boolean useRemote;

        public CameraConfig(String url, int port, String authKey, boolean useRemote) {
            this.url = url;
            this.port = port;
            this.authKey = authKey;
            this.useRemote = useRemote;
        }
    }
}
