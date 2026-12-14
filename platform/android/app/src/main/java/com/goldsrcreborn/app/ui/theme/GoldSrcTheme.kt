package com.goldsrcreborn.app.ui.theme

import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Typography
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.sp

object GoldSrcColors {
    val Background = Color(0xFF121417)
    val Surface = Color(0xFF1C2026)
    val SurfaceElevated = Color(0xFF232830)
    val SurfaceVariant = Color(0xFF2B313B)
    val Amber = Color(0xFFF09C24)
    val AmberDark = Color(0xFFC87B10)
    val AmberMuted = Color(0x33F09C24)
    val TealAccent = Color(0xFF4CA6B8)
    val GreenReady = Color(0xFF3CB371)
    val RedAlert = Color(0xFFD9534F)
    val TextPrimary = Color(0xFFF1F3F5)
    val TextSecondary = Color(0xFFA0A8B4)
    val Outline = Color(0xFF343B46)
}

private val GoldSrcDarkColorScheme = darkColorScheme(
    primary = GoldSrcColors.Amber,
    onPrimary = Color(0xFF1A1205),
    primaryContainer = Color(0xFF4A3108),
    onPrimaryContainer = Color(0xFFFFDDA8),
    secondary = GoldSrcColors.TealAccent,
    onSecondary = Color(0xFF0A1D22),
    secondaryContainer = Color(0xFF1C353C),
    onSecondaryContainer = Color(0xFFC6ECF4),
    tertiary = GoldSrcColors.GreenReady,
    onTertiary = Color(0xFF082012),
    background = GoldSrcColors.Background,
    onBackground = GoldSrcColors.TextPrimary,
    surface = GoldSrcColors.Surface,
    onSurface = GoldSrcColors.TextPrimary,
    surfaceVariant = GoldSrcColors.SurfaceVariant,
    onSurfaceVariant = GoldSrcColors.TextSecondary,
    outline = GoldSrcColors.Outline,
    outlineVariant = Color(0xFF262B34),
    error = GoldSrcColors.RedAlert,
    onError = Color.White
)

private val GoldSrcTypography = Typography(
    headlineMedium = TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontWeight = FontWeight.Bold,
        fontSize = 22.sp,
        lineHeight = 28.sp,
        letterSpacing = 0.5.sp
    ),
    titleLarge = TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontWeight = FontWeight.Bold,
        fontSize = 18.sp,
        lineHeight = 24.sp,
        letterSpacing = 0.4.sp
    ),
    titleMedium = TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontWeight = FontWeight.SemiBold,
        fontSize = 15.sp,
        lineHeight = 20.sp,
        letterSpacing = 0.25.sp
    ),
    bodyMedium = TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontWeight = FontWeight.Normal,
        fontSize = 13.sp,
        lineHeight = 18.sp
    ),
    bodySmall = TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontWeight = FontWeight.Normal,
        fontSize = 12.sp,
        lineHeight = 16.sp
    ),
    labelLarge = TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontWeight = FontWeight.SemiBold,
        fontSize = 13.sp,
        lineHeight = 18.sp,
        letterSpacing = 0.4.sp
    ),
    labelSmall = TextStyle(
        fontFamily = FontFamily.Monospace,
        fontWeight = FontWeight.Medium,
        fontSize = 11.sp,
        lineHeight = 14.sp
    )
)

@Composable
fun GoldSrcTheme(content: @Composable () -> Unit) {
    MaterialTheme(
        colorScheme = GoldSrcDarkColorScheme,
        typography = GoldSrcTypography,
        content = content
    )
}
