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

// 1:1 Desktop v0.11.1/v0.11.2 Dark-Glass Palette (#11151B panel, #181E27 elevated, #39465A border, #FFAE19 GoldSrc amber)
object GoldSrcColors {
    val Background = Color(0xFF0B0E12)
    val Surface = Color(0xFF11151B)
    val SurfaceElevated = Color(0xFF181E27)
    val SurfaceVariant = Color(0xFF202836)
    val GlassHUD = Color(0xCC11151B)
    val Amber = Color(0xFFFFAE19)
    val AmberDark = Color(0xFFC9820E)
    val AmberMuted = Color(0x33FFAE19)
    val TealAccent = Color(0xFF56B6C8)
    val GreenReady = Color(0xFF3FB978)
    val RedAlert = Color(0xFFE0524C)
    val TextPrimary = Color(0xFFEDF1F7)
    val TextSecondary = Color(0xFF9BA6B8)
    val Outline = Color(0xFF39465A)
}

private val GoldSrcDarkColorScheme = darkColorScheme(
    primary = GoldSrcColors.Amber,
    onPrimary = Color(0xFF181104),
    primaryContainer = Color(0xFF47300A),
    onPrimaryContainer = Color(0xFFFFE1AD),
    secondary = GoldSrcColors.TealAccent,
    onSecondary = Color(0xFF081B20),
    secondaryContainer = Color(0xFF1A343D),
    onSecondaryContainer = Color(0xFFCBEFF7),
    tertiary = GoldSrcColors.GreenReady,
    onTertiary = Color(0xFF082012),
    background = GoldSrcColors.Background,
    onBackground = GoldSrcColors.TextPrimary,
    surface = GoldSrcColors.Surface,
    onSurface = GoldSrcColors.TextPrimary,
    surfaceVariant = GoldSrcColors.SurfaceVariant,
    onSurfaceVariant = GoldSrcColors.TextSecondary,
    outline = GoldSrcColors.Outline,
    outlineVariant = Color(0xFF273140),
    error = GoldSrcColors.RedAlert,
    onError = Color.White
)

private val GoldSrcTypography = Typography(
    headlineMedium = TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontWeight = FontWeight.Bold,
        fontSize = 21.sp,
        lineHeight = 26.sp,
        letterSpacing = 0.6.sp
    ),
    titleLarge = TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontWeight = FontWeight.Bold,
        fontSize = 17.sp,
        lineHeight = 23.sp,
        letterSpacing = 0.4.sp
    ),
    titleMedium = TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontWeight = FontWeight.SemiBold,
        fontSize = 14.sp,
        lineHeight = 19.sp,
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
