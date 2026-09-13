package com.example.smart_home_mobile_app.settings;

import androidx.annotation.StringRes;

import com.example.smart_home_mobile_app.R;

/**
 * Bảng ngôn ngữ dùng chung với app AOSP (com.android.smarthome.gateway.ui.AppLanguage).
 * {@link #code} khớp với thẻ ngôn ngữ BCP-47 mà AppCompat cần, riêng AUTO là chuỗi rỗng.
 */
public enum AppLanguage {
    AUTO("auto", "", R.string.language_auto),
    VIETNAMESE("vi", "vi", R.string.language_vietnamese),
    ENGLISH("en", "en", R.string.language_english);

    /** Mã lưu trong SharedPreferences, khớp với app AOSP. */
    public final String code;
    /** Thẻ BCP-47 cho AppCompatDelegate; rỗng nghĩa là theo hệ thống. */
    public final String localeTag;
    @StringRes public final int titleRes;

    AppLanguage(String code, String localeTag, @StringRes int titleRes) {
        this.code = code;
        this.localeTag = localeTag;
        this.titleRes = titleRes;
    }

    /** Trả về {@link #AUTO} khi mã không nhận dạng được. */
    public static AppLanguage fromCode(String code) {
        for (AppLanguage language : values()) {
            if (language.code.equals(code)) return language;
        }
        return AUTO;
    }

    /** Suy ngược từ thẻ locale đang áp dụng; rỗng hoặc null nghĩa là AUTO. */
    public static AppLanguage fromLocaleTag(String tag) {
        if (tag == null || tag.isEmpty()) return AUTO;
        String primary = tag.split("-")[0];
        for (AppLanguage language : values()) {
            if (!language.localeTag.isEmpty() && language.localeTag.equals(primary)) return language;
        }
        return AUTO;
    }
}
