package com.example.smart_home_mobile_app.settings;

import androidx.annotation.DrawableRes;
import androidx.annotation.StringRes;

import com.example.smart_home_mobile_app.R;

/**
 * Bảng theme dùng chung với app AOSP (com.android.smarthome.gateway.ui.AppThemeMode).
 * Mã {@link #code} phải khớp từng ký tự để hai app đọc được cùng một giá trị đã lưu.
 */
public enum AppThemeMode {
    GOLD_DARKEN_LIQUID("gold_darken_liquid", R.string.theme_gold_darken_liquid, R.drawable.bg_swatch_gold),
    OBSIDIAN_DARK("obsidian_dark", R.string.theme_obsidian_dark, R.drawable.bg_swatch_obsidian),
    NEON_CYBERPUNK("neon_cyberpunk", R.string.theme_neon_cyberpunk, R.drawable.bg_swatch_neon),
    APPLE_LIGHT("apple_light", R.string.theme_apple_light, R.drawable.bg_swatch_apple);

    public final String code;
    @StringRes public final int titleRes;
    @DrawableRes public final int swatchRes;

    AppThemeMode(String code, @StringRes int titleRes, @DrawableRes int swatchRes) {
        this.code = code;
        this.titleRes = titleRes;
        this.swatchRes = swatchRes;
    }

    /** Trả về {@link #GOLD_DARKEN_LIQUID} khi mã không nhận dạng được. */
    public static AppThemeMode fromCode(String code) {
        for (AppThemeMode mode : values()) {
            if (mode.code.equals(code)) return mode;
        }
        return GOLD_DARKEN_LIQUID;
    }
}
