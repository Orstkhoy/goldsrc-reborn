package com.goldsrcreborn.app.ui.launcher

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.AutoAwesome
import androidx.compose.material.icons.rounded.FolderZip
import androidx.compose.material.icons.rounded.Info
import androidx.compose.material.icons.rounded.Restore
import androidx.compose.material.icons.rounded.Save
import androidx.compose.material.icons.rounded.Send
import androidx.compose.material.icons.rounded.SmartToy
import androidx.compose.material.icons.rounded.Terminal
import androidx.compose.material.icons.rounded.Tune
import androidx.compose.material.icons.rounded.VolumeUp
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.FilterChip
import androidx.compose.material3.FilterChipDefaults
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Slider
import androidx.compose.material3.SliderDefaults
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.goldsrcreborn.app.data.BotConfig
import com.goldsrcreborn.app.data.GameOptions
import com.goldsrcreborn.app.data.TouchLayoutConfig
import com.goldsrcreborn.app.ui.theme.GoldSrcColors
import com.goldsrcreborn.app.viewmodel.LauncherUiState
import java.util.Locale
import kotlin.math.roundToInt

@Composable
internal fun ControlsTab(
    touchConfig: TouchLayoutConfig,
    gameOptions: GameOptions,
    gyroHardwareAvailable: Boolean,
    onUpdateTouchConfig: ((TouchLayoutConfig) -> TouchLayoutConfig) -> Unit,
    onUpdateGameOptions: ((GameOptions) -> GameOptions) -> Unit
) {
    Column(
        modifier = Modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState()),
        verticalArrangement = Arrangement.spacedBy(12.dp)
    ) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Icon(Icons.Rounded.Tune, contentDescription = null, tint = GoldSrcColors.Amber)
                Text("Touch Comfort, Aim & Gyro", style = MaterialTheme.typography.titleLarge)
            }
            OutlinedButton(onClick = { onUpdateTouchConfig { TouchLayoutConfig() } }) {
                Icon(Icons.Rounded.Restore, contentDescription = null, modifier = Modifier.size(16.dp))
                Spacer(Modifier.width(6.dp))
                Text("Reset Defaults")
            }
        }

        GlassSectionCard {
            Text("Aiming & Thumbstick Comfort", style = MaterialTheme.typography.titleMedium, color = GoldSrcColors.Amber)
            LabeledSlider(
                label = "Base Look Sensitivity (sensitivity)",
                valueText = String.format(Locale.US, "%.2f", gameOptions.sensitivity),
                value = gameOptions.sensitivity,
                valueRange = 0.2f..4.0f,
                onValueChange = { v -> onUpdateGameOptions { it.copy(sensitivity = v) } }
            )
            LabeledSlider(
                label = "Touch Swipe Multiplier",
                valueText = String.format(Locale.US, "%.2fx", touchConfig.lookSensitivity),
                value = touchConfig.lookSensitivity,
                valueRange = 0.4f..2.5f,
                onValueChange = { v -> onUpdateTouchConfig { it.copy(lookSensitivity = v) } }
            )
            LabeledSlider(
                label = "Button & Thumbstick Scale",
                valueText = String.format(Locale.US, "%.2fx", touchConfig.controlScale),
                value = touchConfig.controlScale,
                valueRange = 0.65f..1.45f,
                onValueChange = { v -> onUpdateTouchConfig { it.copy(controlScale = v) } }
            )
            LabeledSlider(
                label = "Touch Control Opacity",
                valueText = "${(touchConfig.controlOpacity * 100).roundToInt()}%",
                value = touchConfig.controlOpacity,
                valueRange = 0.25f..1.0f,
                onValueChange = { v -> onUpdateTouchConfig { it.copy(controlOpacity = v) } }
            )
            LabeledSlider(
                label = "Thumbstick Deadzone",
                valueText = "${(touchConfig.stickDeadzone * 100).roundToInt()}%",
                value = touchConfig.stickDeadzone,
                valueRange = 0.02f..0.35f,
                onValueChange = { v -> onUpdateTouchConfig { it.copy(stickDeadzone = v) } }
            )

            HorizontalDivider(color = GoldSrcColors.Outline)

            Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(14.dp)) {
                Column(modifier = Modifier.weight(1f)) {
                    LabeledSwitch(
                        label = "Push-to-Edge Auto-Sprint",
                        checked = touchConfig.autoSprint,
                        onCheckedChange = { c -> onUpdateTouchConfig { it.copy(autoSprint = c) } }
                    )
                    LabeledSwitch(
                        label = "Hold-to-Crouch (vs Toggle)",
                        checked = touchConfig.crouchHoldMode,
                        onCheckedChange = { c -> onUpdateTouchConfig { it.copy(crouchHoldMode = c) } }
                    )
                    LabeledSwitch(
                        label = "1–5 Weapon Quick-Slot Bar",
                        checked = touchConfig.showWeaponStrip,
                        onCheckedChange = { c -> onUpdateTouchConfig { it.copy(showWeaponStrip = c) } }
                    )
                }
                Column(modifier = Modifier.weight(1f)) {
                    LabeledSwitch(
                        label = "Invert Vertical Look (m_invert_y)",
                        checked = gameOptions.invertY,
                        onCheckedChange = { c -> onUpdateGameOptions { it.copy(invertY = c) } }
                    )
                    LabeledSwitch(
                        label = "Left-Handed Touch Layout",
                        checked = touchConfig.leftHanded,
                        onCheckedChange = { c -> onUpdateTouchConfig { it.copy(leftHanded = c) } }
                    )
                    LabeledSwitch(
                        label = "Show Button Labels",
                        checked = touchConfig.showActionLabels,
                        onCheckedChange = { c -> onUpdateTouchConfig { it.copy(showActionLabels = c) } }
                    )
                }
            }
        }

        GlassSectionCard {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text("Hardware Gyroscope Aiming", style = MaterialTheme.typography.titleMedium, color = GoldSrcColors.Amber)
                Text(
                    text = if (gyroHardwareAvailable) "MEMS Gyro Ready" else "No Gyro Sensor Detected",
                    style = MaterialTheme.typography.labelSmall,
                    color = if (gyroHardwareAvailable) GoldSrcColors.GreenReady else GoldSrcColors.TextSecondary
                )
            }
            LabeledSwitch(
                label = "Enable Gyro Aiming (Landscape Rotation-Aware)",
                checked = touchConfig.gyroEnabled && gyroHardwareAvailable,
                onCheckedChange = { c ->
                    if (gyroHardwareAvailable) {
                        onUpdateTouchConfig { it.copy(gyroEnabled = c) }
                    }
                }
            )
            if (touchConfig.gyroEnabled && gyroHardwareAvailable) {
                LabeledSlider(
                    label = "Gyro Sensitivity",
                    valueText = String.format(Locale.US, "%.2fx", touchConfig.gyroSensitivity),
                    value = touchConfig.gyroSensitivity,
                    valueRange = 0.25f..3.0f,
                    onValueChange = { v -> onUpdateTouchConfig { it.copy(gyroSensitivity = v) } }
                )
            }
        }

        GlassSectionCard {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Icon(Icons.Rounded.Info, contentDescription = null, tint = GoldSrcColors.TealAccent)
                Text("Hardware Gamepad / Controller Mapping", style = MaterialTheme.typography.titleMedium)
            }
            Text(
                text = "Left Stick: Move/Strafe • Right Stick: Look • RT/R1: Fire • LT: Alt-Fire/Zoom • LB/R3: Use • A: Jump • B: Crouch • X: Reload • Y: Cycle Weapon • L3: Sprint • Start: Menu • Select: Scoreboard",
                style = MaterialTheme.typography.bodySmall,
                color = GoldSrcColors.TextSecondary
            )
        }
    }
}

@Composable
internal fun SettingsAndLogsTab(
    state: LauncherUiState,
    onUpdateGameOptions: ((GameOptions) -> GameOptions) -> Unit,
    onPickHdPack: () -> Unit,
    onOpenInEngineOptions: () -> Unit,
    onToggleNoclip: () -> Unit,
    onToggleFullbright: () -> Unit,
    onSaveSlot: (String) -> Unit,
    onLoadSlot: (String) -> Unit,
    onRunConsoleCommand: (String) -> Unit,
    onUpdateBotConfig: ((BotConfig) -> BotConfig) -> Unit,
    onApplyBotConfig: () -> Unit
) {
    // Sub-tabs matching Desktop's 6-tab Dark-Glass Options structure!
    val sections = listOf(
        0 to "Video & RT",
        1 to "HUD & Crosshair",
        2 to "Audio & Saves",
        3 to "Bots & Console"
    )
    var activeSection by remember { mutableIntStateOf(0) }
    val opts = state.gameOptions

    Column(
        modifier = Modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState()),
        verticalArrangement = Arrangement.spacedBy(12.dp)
    ) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            LazyRow(
                horizontalArrangement = Arrangement.spacedBy(8.dp),
                modifier = Modifier.weight(1f)
            ) {
                items(sections) { (idx, title) ->
                    FilterChip(
                        selected = activeSection == idx,
                        onClick = { activeSection = idx },
                        label = { Text(title, fontWeight = FontWeight.SemiBold) },
                        colors = FilterChipDefaults.filterChipColors(
                            selectedContainerColor = GoldSrcColors.AmberMuted,
                            selectedLabelColor = GoldSrcColors.Amber
                        )
                    )
                }
            }
            if (state.activeMapUri != null) {
                Spacer(Modifier.width(8.dp))
                OutlinedButton(onClick = onOpenInEngineOptions) {
                    Text("Open In-Engine VGUI", fontSize = 12.sp)
                }
            }
        }

        when (activeSection) {
            0 -> VideoAndRtSection(
                state = state,
                opts = opts,
                onUpdateGameOptions = onUpdateGameOptions,
                onPickHdPack = onPickHdPack,
                onToggleFullbright = onToggleFullbright
            )
            1 -> HudAndCrosshairSection(
                opts = opts,
                onUpdateGameOptions = onUpdateGameOptions
            )
            2 -> AudioAndSavesSection(
                state = state,
                opts = opts,
                onUpdateGameOptions = onUpdateGameOptions,
                onSaveSlot = onSaveSlot,
                onLoadSlot = onLoadSlot
            )
            else -> BotsAndConsoleSection(
                state = state,
                onToggleNoclip = onToggleNoclip,
                onRunConsoleCommand = onRunConsoleCommand,
                onUpdateBotConfig = onUpdateBotConfig,
                onApplyBotConfig = onApplyBotConfig
            )
        }
    }
}

@Composable
private fun VideoAndRtSection(
    state: LauncherUiState,
    opts: GameOptions,
    onUpdateGameOptions: ((GameOptions) -> GameOptions) -> Unit,
    onPickHdPack: () -> Unit,
    onToggleFullbright: () -> Unit
) {
    val rtSup = state.telemetry.rtSupported
    val gpuName = state.telemetry.gpuName

    // 1. Hardware Ray Tracing Card (Desktop Parity!)
    GlassSectionCard {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Icon(Icons.Rounded.AutoAwesome, contentDescription = null, tint = GoldSrcColors.Amber)
                Text("Hardware Ray Tracing (Vulkan 1.2 RayQuery)", style = MaterialTheme.typography.titleMedium, color = GoldSrcColors.Amber)
            }
            Text(
                text = if (!state.surfaceReady) {
                    "Checking GPU..."
                } else if (rtSup) {
                    "$gpuName • RT Ready"
                } else {
                    "$gpuName • Classic Raster"
                },
                style = MaterialTheme.typography.labelSmall,
                color = if (rtSup) GoldSrcColors.GreenReady else GoldSrcColors.TealAccent
            )
        }

        val rtModes = listOf(
            0 to "0: Classic Raster",
            1 to "1: Hybrid RT",
            2 to "2: Full RT Relight"
        )
        LazyRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            items(rtModes) { (mode, label) ->
                val enabledChip = (mode == 0) || !state.surfaceReady || rtSup
                FilterChip(
                    selected = opts.rtMode == mode,
                    enabled = enabledChip,
                    onClick = { onUpdateGameOptions { it.copy(rtMode = mode) } },
                    label = { Text(label) },
                    colors = FilterChipDefaults.filterChipColors(
                        selectedContainerColor = GoldSrcColors.AmberMuted,
                        selectedLabelColor = GoldSrcColors.Amber
                    )
                )
            }
        }

        if (state.surfaceReady && !rtSup) {
            Text(
                text = "This mobile GPU does not expose Vulkan 1.2 RayQuery extensions; engine automatically runs full-speed Classic Raster.",
                style = MaterialTheme.typography.bodySmall,
                color = GoldSrcColors.TextSecondary
            )
        } else if (opts.rtMode > 0) {
            Text("RT Spatial Render Scale (Mobile Performance Tuning)", style = MaterialTheme.typography.bodyMedium)
            val scales = listOf(
                "native" to "Native 100%",
                "quality" to "Quality 67%",
                "balanced" to "Balanced 58%",
                "performance" to "Performance 50%"
            )
            LazyRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                items(scales) { (key, label) ->
                    FilterChip(
                        selected = opts.rtUpscaleQuality == key,
                        onClick = { onUpdateGameOptions { it.copy(rtUpscaleQuality = key) } },
                        label = { Text(label) },
                        colors = FilterChipDefaults.filterChipColors(
                            selectedContainerColor = GoldSrcColors.AmberMuted,
                            selectedLabelColor = GoldSrcColors.Amber
                        )
                    )
                }
            }

            Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(14.dp)) {
                Column(modifier = Modifier.weight(1f)) {
                    LabeledSwitch("RT Soft Shadows", opts.rtShadows) { v -> onUpdateGameOptions { it.copy(rtShadows = v) } }
                    LabeledSwitch("RT Reflections", opts.rtReflections) { v -> onUpdateGameOptions { it.copy(rtReflections = v) } }
                    LabeledSwitch("Ray-Traced AO (RTAO)", opts.rtAo) { v -> onUpdateGameOptions { it.copy(rtAo = v) } }
                }
                Column(modifier = Modifier.weight(1f)) {
                    LabeledSwitch("1-Bounce Diffuse GI (Mode 2)", opts.rtGi) { v -> onUpdateGameOptions { it.copy(rtGi = v) } }
                    LabeledSwitch("Emissive lights.rad Surfaces", opts.rtEmissive) { v -> onUpdateGameOptions { it.copy(rtEmissive = v) } }
                    LabeledSwitch("SVGF Spatiotemporal Denoiser", opts.rtSvgfDenoiser) { v -> onUpdateGameOptions { it.copy(rtSvgfDenoiser = v) } }
                }
            }
        }
    }

    // 2. Display, Textures & HD Texture Packs
    GlassSectionCard {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Text("Display, Textures & Lighting", style = MaterialTheme.typography.titleMedium, color = GoldSrcColors.Amber)
            FilledTonalButton(onClick = onPickHdPack) {
                Icon(Icons.Rounded.FolderZip, contentDescription = null, modifier = Modifier.size(16.dp))
                Spacer(Modifier.width(6.dp))
                Text("Mount HD Pack (.ZIP)")
            }
        }

        LabeledSlider(
            label = "Field of View (default_fov)",
            valueText = "${opts.fov}°",
            value = opts.fov.toFloat(),
            valueRange = 60f..120f,
            onValueChange = { v -> onUpdateGameOptions { it.copy(fov = v.roundToInt()) } }
        )
        LabeledSlider(
            label = "Gamma",
            valueText = String.format(Locale.US, "%.2f", opts.gamma),
            value = opts.gamma,
            valueRange = 1.8f..3.0f,
            onValueChange = { v -> onUpdateGameOptions { it.copy(gamma = v) } }
        )
        LabeledSlider(
            label = "Brightness Lift",
            valueText = String.format(Locale.US, "%.2f", opts.brightness),
            value = opts.brightness,
            valueRange = 0.0f..1.0f,
            onValueChange = { v -> onUpdateGameOptions { it.copy(brightness = v) } }
        )
        LabeledSlider(
            label = "Lightmap Overbright",
            valueText = String.format(Locale.US, "%.2f", opts.overbright),
            value = opts.overbright,
            valueRange = 1.0f..2.5f,
            onValueChange = { v -> onUpdateGameOptions { it.copy(overbright = v) } }
        )

        Text("Anisotropic Filtering & Frame Rate Cap", style = MaterialTheme.typography.bodyMedium)
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            LazyRow(horizontalArrangement = Arrangement.spacedBy(6.dp), modifier = Modifier.weight(1f)) {
                items(listOf(1, 2, 4, 8, 16)) { aniso ->
                    FilterChip(
                        selected = opts.anisotropy == aniso,
                        onClick = { onUpdateGameOptions { it.copy(anisotropy = aniso) } },
                        label = { Text("${aniso}x") },
                        colors = FilterChipDefaults.filterChipColors(
                            selectedContainerColor = GoldSrcColors.AmberMuted,
                            selectedLabelColor = GoldSrcColors.Amber
                        )
                    )
                }
            }
            Spacer(Modifier.width(12.dp))
            LazyRow(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                items(listOf(0 to "Uncapped", 60 to "60 FPS", 90 to "90 FPS", 120 to "120 FPS")) { (cap, label) ->
                    FilterChip(
                        selected = opts.fpsMax == cap,
                        onClick = { onUpdateGameOptions { it.copy(fpsMax = cap) } },
                        label = { Text(label) },
                        colors = FilterChipDefaults.filterChipColors(
                            selectedContainerColor = GoldSrcColors.AmberMuted,
                            selectedLabelColor = GoldSrcColors.Amber
                        )
                    )
                }
            }
        }

        HorizontalDivider(color = GoldSrcColors.Outline)

        Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(14.dp)) {
            Column(modifier = Modifier.weight(1f)) {
                LabeledSwitch("Linear Texture Filtering", opts.textureFilter == 1) { v ->
                    onUpdateGameOptions { it.copy(textureFilter = if (v) 1 else 0) }
                }
                LabeledSwitch("External HD Textures (r_hd_textures)", opts.hdTextures) { v ->
                    onUpdateGameOptions { it.copy(hdTextures = v) }
                }
                LabeledSwitch("Micro-Detail Textures (r_detailtextures)", opts.detailTextures) { v ->
                    onUpdateGameOptions { it.copy(detailTextures = v) }
                }
            }
            Column(modifier = Modifier.weight(1f)) {
                LabeledSwitch("VSync (gl_vsync)", opts.vsync) { v ->
                    onUpdateGameOptions { it.copy(vsync = v) }
                }
                LabeledSwitch("Dynamic Lights (r_dynamic)", opts.dynamicLights) { v ->
                    onUpdateGameOptions { it.copy(dynamicLights = v) }
                }
                LabeledSwitch("Fullbright Debug", opts.fullbright) { onToggleFullbright() }
            }
        }
    }
}

@Composable
private fun HudAndCrosshairSection(
    opts: GameOptions,
    onUpdateGameOptions: ((GameOptions) -> GameOptions) -> Unit
) {
    GlassSectionCard {
        Text("Original HL1 / CS 1.6 HUD & Viewmodel", style = MaterialTheme.typography.titleMedium, color = GoldSrcColors.Amber)

        Text("HUD Sprite Scale (hud_scale)", style = MaterialTheme.typography.bodyMedium)
        val hudScales = listOf(0.0f to "Auto (DPI)", 1.0f to "1.0x", 1.5f to "1.5x", 2.0f to "2.0x", 2.5f to "2.5x")
        LazyRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            items(hudScales) { (sc, label) ->
                FilterChip(
                    selected = kotlin.math.abs(opts.hudScale - sc) < 0.1f,
                    onClick = { onUpdateGameOptions { it.copy(hudScale = sc) } },
                    label = { Text(label) },
                    colors = FilterChipDefaults.filterChipColors(
                        selectedContainerColor = GoldSrcColors.AmberMuted,
                        selectedLabelColor = GoldSrcColors.Amber
                    )
                )
            }
        }

        LabeledSlider(
            label = "Weapon Viewmodel FOV (vm_fov)",
            valueText = "${opts.viewmodelFov}°",
            value = opts.viewmodelFov.toFloat(),
            valueRange = 54f..95f,
            onValueChange = { v -> onUpdateGameOptions { it.copy(viewmodelFov = v.roundToInt()) } }
        )

        Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(14.dp)) {
            Column(modifier = Modifier.weight(1f)) {
                LabeledSwitch("Draw Original HUD (hud_draw)", opts.hudDraw) { v ->
                    onUpdateGameOptions { it.copy(hudDraw = v) }
                }
                LabeledSwitch("Fast Weapon Switch (hud_fastswitch)", opts.fastSwitch) { v ->
                    onUpdateGameOptions { it.copy(fastSwitch = v) }
                }
                LabeledSwitch("Right-Handed Weapon (cl_righthand)", opts.rightHand) { v ->
                    onUpdateGameOptions { it.copy(rightHand = v) }
                }
            }
            Column(modifier = Modifier.weight(1f)) {
                LabeledSwitch("Draw 3D Weapon Viewmodel", opts.drawViewmodel) { v ->
                    onUpdateGameOptions { it.copy(drawViewmodel = v) }
                }
                LabeledSwitch("In-Engine FPS Counter (cl_showfps)", opts.showEngineFps) { v ->
                    onUpdateGameOptions { it.copy(showEngineFps = v) }
                }
                LabeledSwitch("Top-Bar FPS / Speed Pill", opts.showPos) { v ->
                    onUpdateGameOptions { it.copy(showPos = v) }
                }
            }
        }
    }

    GlassSectionCard {
        Text("Crosshair Customization", style = MaterialTheme.typography.titleMedium, color = GoldSrcColors.Amber)

        Text("Crosshair Color", style = MaterialTheme.typography.bodyMedium)
        LazyRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            items(listOf("green", "amber", "red", "cyan", "white")) { col ->
                FilterChip(
                    selected = opts.crosshairColor.equals(col, ignoreCase = true),
                    onClick = { onUpdateGameOptions { it.copy(crosshairColor = col) } },
                    label = { Text(col.replaceFirstChar { it.uppercase(Locale.US) }) },
                    colors = FilterChipDefaults.filterChipColors(
                        selectedContainerColor = GoldSrcColors.AmberMuted,
                        selectedLabelColor = GoldSrcColors.Amber
                    )
                )
            }
        }

        Text("Crosshair Size", style = MaterialTheme.typography.bodyMedium)
        LazyRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            items(listOf("auto", "small", "medium", "large")) { sz ->
                FilterChip(
                    selected = opts.crosshairSize.equals(sz, ignoreCase = true),
                    onClick = { onUpdateGameOptions { it.copy(crosshairSize = sz) } },
                    label = { Text(sz.replaceFirstChar { it.uppercase(Locale.US) }) },
                    colors = FilterChipDefaults.filterChipColors(
                        selectedContainerColor = GoldSrcColors.AmberMuted,
                        selectedLabelColor = GoldSrcColors.Amber
                    )
                )
            }
        }

        Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(14.dp)) {
            Column(modifier = Modifier.weight(1f)) {
                LabeledSwitch("Enable Crosshair", opts.crosshair) { v ->
                    onUpdateGameOptions { it.copy(crosshair = v) }
                }
                LabeledSwitch("Dynamic Recoil Crosshair", opts.dynamicCrosshair) { v ->
                    onUpdateGameOptions { it.copy(dynamicCrosshair = v) }
                }
            }
            Column(modifier = Modifier.weight(1f)) {
                LabeledSwitch("Translucent Crosshair", opts.crosshairTranslucent) { v ->
                    onUpdateGameOptions { it.copy(crosshairTranslucent = v) }
                }
                LabeledSwitch("NetGraph Telemetry", opts.netGraph > 0) { v ->
                    onUpdateGameOptions { it.copy(netGraph = if (v) 1 else 0) }
                }
            }
        }
    }
}

@Composable
private fun AudioAndSavesSection(
    state: LauncherUiState,
    opts: GameOptions,
    onUpdateGameOptions: ((GameOptions) -> GameOptions) -> Unit,
    onSaveSlot: (String) -> Unit,
    onLoadSlot: (String) -> Unit
) {
    GlassSectionCard {
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Icon(Icons.Rounded.VolumeUp, contentDescription = null, tint = GoldSrcColors.Amber)
            Text("3D Spatial Audio, NDK MP3 & Room DSP", style = MaterialTheme.typography.titleMedium, color = GoldSrcColors.Amber)
        }

        LabeledSlider(
            label = "Master Sound Volume (volume)",
            valueText = "${(opts.volume * 100).roundToInt()}%",
            value = opts.volume,
            valueRange = 0f..1f,
            onValueChange = { v -> onUpdateGameOptions { it.copy(volume = v) } }
        )
        LabeledSlider(
            label = "MP3 Soundtrack & Stream Volume (MP3Volume)",
            valueText = "${(opts.mp3Volume * 100).roundToInt()}%",
            value = opts.mp3Volume,
            valueRange = 0f..1f,
            onValueChange = { v -> onUpdateGameOptions { it.copy(mp3Volume = v) } }
        )

        Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(14.dp)) {
            Column(modifier = Modifier.weight(1f)) {
                LabeledSwitch("GoldSrc Room Reverb DSP", opts.roomDsp) { v ->
                    onUpdateGameOptions { it.copy(roomDsp = v) }
                }
                LabeledSwitch("Material Footstep Audio", opts.footsteps) { v ->
                    onUpdateGameOptions { it.copy(footsteps = v) }
                }
            }
            Column(modifier = Modifier.weight(1f)) {
                LabeledSwitch("Mute All Audio (snd_mute)", opts.mute) { v ->
                    onUpdateGameOptions { it.copy(mute = v) }
                }
                LabeledSwitch("Auto Bunny-Hop (sv_autobunnyhopping)", opts.autoBunnyHop) { v ->
                    onUpdateGameOptions { it.copy(autoBunnyHop = v) }
                }
            }
        }
    }

    GlassSectionCard {
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Icon(Icons.Rounded.Save, contentDescription = null, tint = GoldSrcColors.Amber)
            Text("Campaign Save & Load Slots", style = MaterialTheme.typography.titleMedium, color = GoldSrcColors.Amber)
        }
        val slots = listOf("quick" to "Quick Save", "slot1" to "Save Slot 1", "slot2" to "Save Slot 2", "slot3" to "Save Slot 3")
        slots.forEach { (slotId, title) ->
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .clip(RoundedCornerShape(8.dp))
                    .background(GoldSrcColors.SurfaceElevated)
                    .padding(horizontal = 12.dp, vertical = 8.dp),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text(title, style = MaterialTheme.typography.bodyMedium, fontWeight = FontWeight.SemiBold)
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    FilledTonalButton(
                        onClick = { onSaveSlot(slotId) },
                        enabled = state.activeMapUri != null
                    ) { Text("Save") }
                    OutlinedButton(
                        onClick = { onLoadSlot(slotId) },
                        enabled = state.surfaceReady
                    ) { Text("Load") }
                }
            }
        }
    }
}

@Composable
private fun BotsAndConsoleSection(
    state: LauncherUiState,
    onToggleNoclip: () -> Unit,
    onRunConsoleCommand: (String) -> Unit,
    onUpdateBotConfig: ((BotConfig) -> BotConfig) -> Unit,
    onApplyBotConfig: () -> Unit
) {
    var cmdText by remember { mutableStateOf("") }
    val botCfg = state.botConfig

    GlassSectionCard {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Icon(Icons.Rounded.SmartToy, contentDescription = null, tint = GoldSrcColors.Amber)
                Text("Bots & Tactical AI", style = MaterialTheme.typography.titleMedium, color = GoldSrcColors.Amber)
            }
            Text("${botCfg.botQuota} bots", style = MaterialTheme.typography.labelSmall, color = GoldSrcColors.TealAccent)
        }

        LabeledSlider(
            label = "Bot Count (bot_quota)",
            valueText = "${botCfg.botQuota}",
            value = botCfg.botQuota.toFloat(),
            valueRange = 0f..16f,
            onValueChange = { v -> onUpdateBotConfig { it.copy(botQuota = v.roundToInt()) } }
        )

        Text("Difficulty (bot_difficulty)", style = MaterialTheme.typography.bodyMedium)
        val difficulties = listOf(0 to "Easy", 1 to "Normal", 2 to "Hard", 3 to "Expert")
        LazyRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            items(difficulties) { (level, label) ->
                FilterChip(
                    selected = botCfg.botDifficulty == level,
                    onClick = { onUpdateBotConfig { it.copy(botDifficulty = level) } },
                    label = { Text(label) },
                    colors = FilterChipDefaults.filterChipColors(
                        selectedContainerColor = GoldSrcColors.AmberMuted,
                        selectedLabelColor = GoldSrcColors.Amber
                    )
                )
            }
        }

        Text("Debug Overlay (bot_debug)", style = MaterialTheme.typography.bodyMedium)
        val debugModes = listOf(0 to "0 Off", 1 to "1 Telemetry", 2 to "2 Callouts", 3 to "3 AI Brain")
        LazyRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            items(debugModes) { (mode, label) ->
                FilterChip(
                    selected = botCfg.botDebug == mode,
                    onClick = { onUpdateBotConfig { it.copy(botDebug = mode) } },
                    label = { Text(label) },
                    colors = FilterChipDefaults.filterChipColors(
                        selectedContainerColor = GoldSrcColors.AmberMuted,
                        selectedLabelColor = GoldSrcColors.Amber
                    )
                )
            }
        }

        Button(
            onClick = onApplyBotConfig,
            modifier = Modifier.fillMaxWidth(),
            colors = ButtonDefaults.buttonColors(
                containerColor = GoldSrcColors.Amber,
                contentColor = Color(0xFF181104)
            )
        ) {
            Text("Apply Bots to Match", fontWeight = FontWeight.Bold)
        }
    }

    GlassSectionCard {
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Icon(Icons.Rounded.Terminal, contentDescription = null, tint = GoldSrcColors.Amber)
            Text("Developer Console & Logs", style = MaterialTheme.typography.titleMedium, color = GoldSrcColors.Amber)
        }
        LabeledSwitch("Noclip (Fly Mode)", state.noclip) { onToggleNoclip() }

        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            OutlinedTextField(
                value = cmdText,
                onValueChange = { cmdText = it },
                placeholder = { Text("e.g. r_rt_mode 2; impulse 101; sv_cheats 1") },
                singleLine = true,
                modifier = Modifier.weight(1f)
            )
            Button(
                onClick = {
                    if (cmdText.isNotBlank()) {
                        onRunConsoleCommand(cmdText)
                        cmdText = ""
                    }
                },
                colors = ButtonDefaults.buttonColors(containerColor = GoldSrcColors.Amber, contentColor = Color(0xFF181104))
            ) {
                Icon(Icons.Rounded.Send, contentDescription = "Run", modifier = Modifier.size(16.dp))
                Spacer(Modifier.width(4.dp))
                Text("Run", fontWeight = FontWeight.Bold)
            }
        }
        LazyRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            val presets = listOf("r_rt_mode 1", "r_rt_mode 2", "r_rt_mode 0", "impulse 101", "god", "sv_cheats 1")
            items(presets) { preset ->
                FilterChip(
                    selected = false,
                    onClick = { onRunConsoleCommand(preset) },
                    label = { Text(preset, fontFamily = FontFamily.Monospace, fontSize = 11.sp) }
                )
            }
        }

        Text(
            text = "GPU=${state.telemetry.gpuName} • Surface=${if (state.surfaceReady) "Ready" else "Idle"} • FPS=${state.telemetry.fps} • Speed=${state.telemetry.speedUps} ups",
            style = MaterialTheme.typography.labelSmall,
            color = GoldSrcColors.TealAccent
        )
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .height(140.dp)
                .clip(RoundedCornerShape(8.dp))
                .background(GoldSrcColors.Background)
                .border(1.dp, GoldSrcColors.Outline, RoundedCornerShape(8.dp))
                .padding(8.dp)
                .verticalScroll(rememberScrollState()),
            verticalArrangement = Arrangement.spacedBy(2.dp)
        ) {
            state.consoleLogs.asReversed().forEach { log ->
                Text(
                    text = "[${log.timestamp}] ${log.text}",
                    fontFamily = FontFamily.Monospace,
                    fontSize = 11.sp,
                    color = if (log.isCommand) GoldSrcColors.Amber else GoldSrcColors.TextSecondary
                )
            }
        }
    }
}

@Composable
internal fun GlassSectionCard(content: @Composable () -> Unit) {
    Card(
        colors = CardDefaults.cardColors(containerColor = GoldSrcColors.Surface),
        border = BorderStroke(1.dp, GoldSrcColors.Outline),
        shape = RoundedCornerShape(12.dp),
        modifier = Modifier.fillMaxWidth()
    ) {
        Column(
            modifier = Modifier.padding(14.dp),
            verticalArrangement = Arrangement.spacedBy(10.dp)
        ) {
            content()
        }
    }
}

@Composable
internal fun LabeledSlider(
    label: String,
    valueText: String,
    value: Float,
    valueRange: ClosedFloatingPointRange<Float>,
    onValueChange: (Float) -> Unit
) {
    Column {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween
        ) {
            Text(label, style = MaterialTheme.typography.bodyMedium)
            Text(valueText, style = MaterialTheme.typography.labelSmall, color = GoldSrcColors.Amber)
        }
        Slider(
            value = value.coerceIn(valueRange.start, valueRange.endInclusive),
            onValueChange = onValueChange,
            valueRange = valueRange,
            colors = SliderDefaults.colors(
                thumbColor = GoldSrcColors.Amber,
                activeTrackColor = GoldSrcColors.Amber
            )
        )
    }
}

@Composable
internal fun LabeledSwitch(
    label: String,
    checked: Boolean,
    onCheckedChange: (Boolean) -> Unit
) {
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .padding(vertical = 2.dp),
        horizontalArrangement = Arrangement.SpaceBetween,
        verticalAlignment = Alignment.CenterVertically
    ) {
        Text(label, style = MaterialTheme.typography.bodyMedium, modifier = Modifier.weight(1f))
        Switch(checked = checked, onCheckedChange = onCheckedChange)
    }
}
