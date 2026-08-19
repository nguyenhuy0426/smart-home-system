package com.android.smarthome.gateway.ui

import android.content.Context
import android.content.SharedPreferences
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.*
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color

enum class AppThemeMode(val code: String, val titleVi: String, val titleEn: String) {
    GOLD_DARKEN_LIQUID("gold_darken_liquid", "Liquid Gold Tối (Vàng Hoàng Gia)", "Gold Darken Liquid (Luxury Gold)"),
    OBSIDIAN_DARK("obsidian_dark", "Obsidian Monochrome (Đen Đơn Sắc)", "Obsidian Monochrome (#0A0A0A)"),
    NEON_CYBERPUNK("neon_cyberpunk", "Neon Cyberpunk (Hong Kong Night)", "Neon Cyberpunk (Hong Kong Night)"),
    APPLE_LIGHT("apple_light", "Liquid Sáng (Apple)", "Liquid Light (Apple)")
}

object ThemeManager {
    private const val PREFS_NAME = "smarthome_theme_prefs"
    private const val KEY_THEME = "selected_app_theme"
    private const val KEY_GLASS_OPACITY = "selected_glass_opacity"

    var currentTheme by mutableStateOf(AppThemeMode.GOLD_DARKEN_LIQUID)
        private set

    var glassOpacity by mutableFloatStateOf(0.88f)
        private set

    private var prefs: SharedPreferences? = null

    fun init(context: Context) {
        prefs = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
        val saved = prefs?.getString(KEY_THEME, AppThemeMode.GOLD_DARKEN_LIQUID.code) ?: AppThemeMode.GOLD_DARKEN_LIQUID.code
        currentTheme = AppThemeMode.entries.firstOrNull { it.code == saved } ?: AppThemeMode.GOLD_DARKEN_LIQUID
        glassOpacity = prefs?.getFloat(KEY_GLASS_OPACITY, 0.88f) ?: 0.88f
    }

    fun setTheme(mode: AppThemeMode) {
        currentTheme = mode
        prefs?.edit()?.putString(KEY_THEME, mode.code)?.apply()
    }

    fun updateGlassOpacity(value: Float) {
        val clamped = value.coerceIn(0.40f, 1.0f)
        glassOpacity = clamped
        prefs?.edit()?.putFloat(KEY_GLASS_OPACITY, clamped)?.apply()
    }
}

object SmartHomeColors {
    val currentTheme: AppThemeMode
        get() = ThemeManager.currentTheme

    val Background: Color
        @Composable get() = when (ThemeManager.currentTheme) {
            AppThemeMode.GOLD_DARKEN_LIQUID -> Color(0xFF000000)
            AppThemeMode.OBSIDIAN_DARK -> Color(0xFF0A0A0A)
            AppThemeMode.NEON_CYBERPUNK -> Color(0xFF0A0414)
            AppThemeMode.APPLE_LIGHT -> Color(0xFFF4F6F9)
        }

    val BackgroundSoft: Color
        @Composable get() = when (ThemeManager.currentTheme) {
            AppThemeMode.GOLD_DARKEN_LIQUID -> Color(0xFF0A0907)
            AppThemeMode.OBSIDIAN_DARK -> Color(0xFF161616)
            AppThemeMode.NEON_CYBERPUNK -> Color(0xFF140924)
            AppThemeMode.APPLE_LIGHT -> Color(0xFFE9ECF2)
        }

    val Card: Color
        @Composable get() = when (ThemeManager.currentTheme) {
            AppThemeMode.GOLD_DARKEN_LIQUID -> Color(0xFF12100C).copy(alpha = ThemeManager.glassOpacity)
            AppThemeMode.OBSIDIAN_DARK -> Color(0xFF1D1C1C).copy(alpha = ThemeManager.glassOpacity)
            AppThemeMode.NEON_CYBERPUNK -> Color(0xFF1C0E33).copy(alpha = ThemeManager.glassOpacity)
            AppThemeMode.APPLE_LIGHT -> Color(0xFFFFFFFF).copy(alpha = ThemeManager.glassOpacity)
        }

    val CardAlt: Color
        @Composable get() = when (ThemeManager.currentTheme) {
            AppThemeMode.GOLD_DARKEN_LIQUID -> Color(0xFF1B1812).copy(alpha = ThemeManager.glassOpacity)
            AppThemeMode.OBSIDIAN_DARK -> Color(0xFF232323).copy(alpha = ThemeManager.glassOpacity)
            AppThemeMode.NEON_CYBERPUNK -> Color(0xFF271345).copy(alpha = ThemeManager.glassOpacity)
            AppThemeMode.APPLE_LIGHT -> Color(0xFFF0F3F8).copy(alpha = ThemeManager.glassOpacity)
        }

    val Stroke: Color
        @Composable get() = when (ThemeManager.currentTheme) {
            AppThemeMode.GOLD_DARKEN_LIQUID -> Color(0xFF332A18)
            AppThemeMode.OBSIDIAN_DARK -> Color(0xFF2C2C2C)
            AppThemeMode.NEON_CYBERPUNK -> Color(0xFF4A1E6D)
            AppThemeMode.APPLE_LIGHT -> Color(0xFFE2E8F0)
        }

    val StrokeHighlight: Color
        @Composable get() = when (ThemeManager.currentTheme) {
            AppThemeMode.GOLD_DARKEN_LIQUID -> Color(0xFFFFC107)
            AppThemeMode.OBSIDIAN_DARK -> Color(0xFFFFFFFF)
            AppThemeMode.NEON_CYBERPUNK -> Color(0xFFFF007F)
            AppThemeMode.APPLE_LIGHT -> Color(0xFF007AFF)
        }

    val Accent: Color
        @Composable get() = when (ThemeManager.currentTheme) {
            AppThemeMode.GOLD_DARKEN_LIQUID -> Color(0xFFF59E0B)
            AppThemeMode.OBSIDIAN_DARK -> Color(0xFFFFFFFF)
            AppThemeMode.NEON_CYBERPUNK -> Color(0xFFFF007F)
            AppThemeMode.APPLE_LIGHT -> Color(0xFF007AFF)
        }

    val AccentDark: Color
        @Composable get() = when (ThemeManager.currentTheme) {
            AppThemeMode.GOLD_DARKEN_LIQUID -> Color(0xFFB45309)
            AppThemeMode.OBSIDIAN_DARK -> Color(0xFF737373)
            AppThemeMode.NEON_CYBERPUNK -> Color(0xFFC026D3)
            AppThemeMode.APPLE_LIGHT -> Color(0xFF0051A8)
        }

    val AccentSoft: Color
        @Composable get() = when (ThemeManager.currentTheme) {
            AppThemeMode.GOLD_DARKEN_LIQUID -> Color(0x33F59E0B)
            AppThemeMode.OBSIDIAN_DARK -> Color(0x22FFFFFF)
            AppThemeMode.NEON_CYBERPUNK -> Color(0x33FF007F)
            AppThemeMode.APPLE_LIGHT -> Color(0x18007AFF)
        }

    val Success: Color
        @Composable get() = when (ThemeManager.currentTheme) {
            AppThemeMode.GOLD_DARKEN_LIQUID -> Color(0xFF10B981)
            AppThemeMode.OBSIDIAN_DARK -> Color(0xFF10B981)
            AppThemeMode.NEON_CYBERPUNK -> Color(0xFF00F5D4)
            AppThemeMode.APPLE_LIGHT -> Color(0xFF34C759)
        }

    val Danger: Color
        @Composable get() = when (ThemeManager.currentTheme) {
            AppThemeMode.GOLD_DARKEN_LIQUID -> Color(0xFFEF4444)
            AppThemeMode.OBSIDIAN_DARK -> Color(0xFFEF4444)
            AppThemeMode.NEON_CYBERPUNK -> Color(0xFFFF1744)
            AppThemeMode.APPLE_LIGHT -> Color(0xFFFF3B30)
        }

    val Warning: Color
        @Composable get() = when (ThemeManager.currentTheme) {
            AppThemeMode.GOLD_DARKEN_LIQUID -> Color(0xFFF59E0B)
            AppThemeMode.OBSIDIAN_DARK -> Color(0xFFF59E0B)
            AppThemeMode.NEON_CYBERPUNK -> Color(0xFFFFB703)
            AppThemeMode.APPLE_LIGHT -> Color(0xFFFF9500)
        }

    val Info: Color
        @Composable get() = when (ThemeManager.currentTheme) {
            AppThemeMode.GOLD_DARKEN_LIQUID -> Color(0xFFD97706)
            AppThemeMode.OBSIDIAN_DARK -> Color(0xFF38BDF8)
            AppThemeMode.NEON_CYBERPUNK -> Color(0xFF0066FF)
            AppThemeMode.APPLE_LIGHT -> Color(0xFF007AFF)
        }

    val TextPrimary: Color
        @Composable get() = when (ThemeManager.currentTheme) {
            AppThemeMode.GOLD_DARKEN_LIQUID -> Color(0xFFFFFBEB)
            AppThemeMode.OBSIDIAN_DARK -> Color(0xFFFFFFFF)
            AppThemeMode.NEON_CYBERPUNK -> Color(0xFFF8FAFC)
            AppThemeMode.APPLE_LIGHT -> Color(0xFF0F172A)
        }

    val TextSecondary: Color
        @Composable get() = when (ThemeManager.currentTheme) {
            AppThemeMode.GOLD_DARKEN_LIQUID -> Color(0xFFD4C5A9)
            AppThemeMode.OBSIDIAN_DARK -> Color(0xFFA3A3A3)
            AppThemeMode.NEON_CYBERPUNK -> Color(0xFFC084FC)
            AppThemeMode.APPLE_LIGHT -> Color(0xFF64748B)
        }

    val TextMuted: Color
        @Composable get() = when (ThemeManager.currentTheme) {
            AppThemeMode.GOLD_DARKEN_LIQUID -> Color(0xFF8C7E66)
            AppThemeMode.OBSIDIAN_DARK -> Color(0xFF6B7280)
            AppThemeMode.NEON_CYBERPUNK -> Color(0xFF7E22CE)
            AppThemeMode.APPLE_LIGHT -> Color(0xFF94A3B8)
        }

    val Disabled: Color
        @Composable get() = when (ThemeManager.currentTheme) {
            AppThemeMode.GOLD_DARKEN_LIQUID -> Color(0xFF383124)
            AppThemeMode.OBSIDIAN_DARK -> Color(0xFF454444)
            AppThemeMode.NEON_CYBERPUNK -> Color(0xFF4C1D95)
            AppThemeMode.APPLE_LIGHT -> Color(0xFFCBD5E1)
        }

    val CardGradient: Brush
        @Composable get() = Brush.verticalGradient(
            colors = listOf(Card, CardAlt)
        )
}

@Composable
fun SmartHomeTheme(content: @Composable () -> Unit) {
    val theme = ThemeManager.currentTheme
    val isDark = theme != AppThemeMode.APPLE_LIGHT

    val colorScheme = if (isDark) {
        darkColorScheme(
            primary = SmartHomeColors.Accent,
            onPrimary = SmartHomeColors.Background,
            secondary = SmartHomeColors.AccentSoft,
            onSecondary = SmartHomeColors.TextPrimary,
            background = SmartHomeColors.Background,
            onBackground = SmartHomeColors.TextPrimary,
            surface = SmartHomeColors.Card,
            onSurface = SmartHomeColors.TextPrimary,
            surfaceVariant = SmartHomeColors.CardAlt,
            onSurfaceVariant = SmartHomeColors.TextSecondary,
            error = SmartHomeColors.Danger
        )
    } else {
        lightColorScheme(
            primary = SmartHomeColors.Accent,
            onPrimary = Color.White,
            secondary = SmartHomeColors.AccentSoft,
            onSecondary = SmartHomeColors.TextPrimary,
            background = SmartHomeColors.Background,
            onBackground = SmartHomeColors.TextPrimary,
            surface = SmartHomeColors.Card,
            onSurface = SmartHomeColors.TextPrimary,
            surfaceVariant = SmartHomeColors.CardAlt,
            onSurfaceVariant = SmartHomeColors.TextSecondary,
            error = SmartHomeColors.Danger
        )
    }

    MaterialTheme(colorScheme = colorScheme, content = content)
}
