package com.android.smarthome.gateway.ui

import android.content.Context
import android.content.SharedPreferences
import androidx.compose.runtime.*
import java.util.Locale

enum class AppLanguage(val code: String, val displayNameVi: String, val displayNameEn: String) {
    AUTO("auto", "Tự động (Theo AOSP)", "Auto (Sync AOSP)"),
    VIETNAMESE("vi", "Tiếng Việt", "Vietnamese"),
    ENGLISH("en", "Tiếng Anh", "English")
}

object LanguageManager {
    private const val PREFS_NAME = "smarthome_language_prefs"
    private const val KEY_LANGUAGE = "selected_app_language"

    var currentLanguageMode by mutableStateOf(AppLanguage.AUTO)
        private set

    private var prefs: SharedPreferences? = null

    fun init(context: Context) {
        prefs = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
        val savedCode = prefs?.getString(KEY_LANGUAGE, AppLanguage.AUTO.code) ?: AppLanguage.AUTO.code
        currentLanguageMode = AppLanguage.entries.firstOrNull { it.code == savedCode } ?: AppLanguage.AUTO
    }

    fun setLanguage(mode: AppLanguage) {
        currentLanguageMode = mode
        prefs?.edit()?.putString(KEY_LANGUAGE, mode.code)?.apply()
    }

    val isVietnamese: Boolean
        get() {
            return when (currentLanguageMode) {
                AppLanguage.VIETNAMESE -> true
                AppLanguage.ENGLISH -> false
                AppLanguage.AUTO -> {
                    val sysLang = Locale.getDefault().language
                    sysLang.equals("vi", ignoreCase = true)
                }
            }
        }

    val currentLocaleName: String
        get() {
            val isVi = isVietnamese
            val sysLang = Locale.getDefault().displayLanguage
            return if (isVi) "Tiếng Việt ($sysLang)" else "English ($sysLang)"
        }
}

/** Bilingual String Resource Helper */
fun tr(vi: String, en: String): String {
    return if (LanguageManager.isVietnamese) vi else en
}
