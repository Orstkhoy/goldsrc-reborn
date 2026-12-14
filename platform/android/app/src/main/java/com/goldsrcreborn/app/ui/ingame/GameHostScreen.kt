package com.goldsrcreborn.app.ui.ingame

import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.Close
import androidx.compose.material.icons.rounded.Menu
import androidx.compose.material.icons.rounded.Mic
import androidx.compose.material.icons.rounded.Save
import androidx.compose.material.icons.rounded.Send
import androidx.compose.material.icons.rounded.ShoppingCart
import androidx.compose.material.icons.rounded.Terminal
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.DrawerValue
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalDrawerSheet
import androidx.compose.material3.ModalNavigationDrawer
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.rememberDrawerState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.PointerId
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import com.goldsrcreborn.app.data.NativeEngineBridge
import com.goldsrcreborn.app.ui.theme.GoldSrcColors
import com.goldsrcreborn.app.viewmodel.LauncherUiState
import kotlinx.coroutines.launch
import kotlin.math.abs

@Composable
fun GameHostScreen(
    state: LauncherUiState,
    engine: NativeEngineBridge,
    onSurfaceCreated: (Surface, Int, Int) -> Unit,
    onSurfaceChanged: (Int, Int) -> Unit,
    onSurfaceDestroyed: () -> Unit,
    onOpenMenu: () -> Unit,
    onToggleNoclip: () -> Unit,
    onToggleSprint: () -> Unit,
    onToggleCrouch: () -> Unit,
    onToggleFullbright: () -> Unit,
    onQuickSave: () -> Unit,
    onQuickLoad: () -> Unit,
    onVoicePttPress: (Boolean) -> Unit,
    onRunConsoleCommand: (String) -> Unit,
    launcherOverlay: @Composable () -> Unit
) {
    val drawerState = rememberDrawerState(DrawerValue.Closed)
    val scope = rememberCoroutineScope()
    var consoleCmd by remember { mutableStateOf("") }

    ModalNavigationDrawer(
        drawerState = drawerState,
        gesturesEnabled = false,
        drawerContent = {
            ModalDrawerSheet(
                drawerContainerColor = GoldSrcColors.Surface,
                modifier = Modifier.width(320.dp)
            ) {
                Column(
                    modifier = Modifier
                        .fillMaxHeight()
                        .padding(14.dp),
                    verticalArrangement = Arrangement.spacedBy(10.dp)
                ) {
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Text(
                            text = "Quick Console & Menu",
                            style = MaterialTheme.typography.titleMedium,
                            color = GoldSrcColors.Amber
                        )
                        IconButton(onClick = { scope.launch { drawerState.close() } }) {
                            Icon(Icons.Rounded.Close, contentDescription = "Close Drawer")
                        }
                    }

                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        FilledTonalButton(onClick = onQuickSave, modifier = Modifier.weight(1f)) {
                            Icon(Icons.Rounded.Save, contentDescription = null, modifier = Modifier.size(16.dp))
                            Spacer(Modifier.width(4.dp))
                            Text("Quick Save")
                        }
                        OutlinedButton(onClick = onQuickLoad, modifier = Modifier.weight(1f)) {
                            Text("Quick Load")
                        }
                    }

                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Text("Noclip (Fly)", style = MaterialTheme.typography.bodyMedium)
                        Switch(checked = state.noclip, onCheckedChange = { onToggleNoclip() })
                    }
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Text("Fullbright", style = MaterialTheme.typography.bodyMedium)
                        Switch(checked = state.gameOptions.fullbright, onCheckedChange = { onToggleFullbright() })
                    }

                    HorizontalDivider(color = GoldSrcColors.Outline)

                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(6.dp)
                    ) {
                        OutlinedTextField(
                            value = consoleCmd,
                            onValueChange = { consoleCmd = it },
                            placeholder = { Text("Command...") },
                            singleLine = true,
                            modifier = Modifier.weight(1f)
                        )
                        IconButton(
                            onClick = {
                                if (consoleCmd.isNotBlank()) {
                                    onRunConsoleCommand(consoleCmd)
                                    consoleCmd = ""
                                }
                            }
                        ) {
                            Icon(Icons.Rounded.Send, contentDescription = "Run", tint = GoldSrcColors.Amber)
                        }
                    }

                    Column(
                        modifier = Modifier
                            .weight(1f)
                            .fillMaxWidth()
                            .clip(RoundedCornerShape(8.dp))
                            .background(GoldSrcColors.Background)
                            .padding(8.dp)
                            .verticalScroll(rememberScrollState()),
                        verticalArrangement = Arrangement.spacedBy(2.dp)
                    ) {
                        state.consoleLogs.asReversed().take(30).forEach { log ->
                            Text(
                                text = "[${log.timestamp}] ${log.text}",
                                fontFamily = FontFamily.Monospace,
                                fontSize = 11.sp,
                                color = if (log.isCommand) GoldSrcColors.Amber else GoldSrcColors.TextSecondary
                            )
                        }
                    }

                    Button(
                        onClick = {
                            scope.launch { drawerState.close() }
                            onOpenMenu()
                        },
                        modifier = Modifier.fillMaxWidth(),
                        colors = ButtonDefaults.buttonColors(containerColor = GoldSrcColors.Amber)
                    ) {
                        Text("Open Full Launcher")
                    }
                }
            }
        }
    ) {
        Box(modifier = Modifier.fillMaxSize()) {
            // 1. Native Vulkan SurfaceView
            AndroidView(
                modifier = Modifier.fillMaxSize(),
                factory = { ctx ->
                    SurfaceView(ctx).apply {
                        holder.addCallback(object : SurfaceHolder.Callback {
                            override fun surfaceCreated(holder: SurfaceHolder) {
                                val frame = holder.surfaceFrame
                                onSurfaceCreated(holder.surface, frame.width(), frame.height())
                            }

                            override fun surfaceChanged(
                                holder: SurfaceHolder,
                                format: Int,
                                width: Int,
                                height: Int
                            ) {
                                onSurfaceChanged(width, height)
                            }

                            override fun surfaceDestroyed(holder: SurfaceHolder) {
                                onSurfaceDestroyed()
                            }
                        })
                    }
                }
            )

            // 2. In-Game Touch & HUD Overlay
            if (!state.menuOpen) {
                InGameHudOverlay(
                    state = state,
                    engine = engine,
                    onOpenMenu = onOpenMenu,
                    onOpenDrawer = { scope.launch { drawerState.open() } },
                    onToggleNoclip = onToggleNoclip,
                    onToggleSprint = onToggleSprint,
                    onToggleCrouch = onToggleCrouch,
                    onQuickSave = onQuickSave,
                    onQuickLoad = onQuickLoad,
                    onVoicePttPress = onVoicePttPress
                )
            }

            // 3. Full Launcher / Pause Overlay
            if (state.menuOpen) {
                launcherOverlay()
            }
        }
    }
}

@Composable
private fun InGameHudOverlay(
    state: LauncherUiState,
    engine: NativeEngineBridge,
    onOpenMenu: () -> Unit,
    onOpenDrawer: () -> Unit,
    onToggleNoclip: () -> Unit,
    onToggleSprint: () -> Unit,
    onToggleCrouch: () -> Unit,
    onQuickSave: () -> Unit,
    onQuickLoad: () -> Unit,
    onVoicePttPress: (Boolean) -> Unit
) {
    val touchCfg = state.touchConfig
    val scale = touchCfg.controlScale
    val opacity = touchCfg.controlOpacity

    var playfieldWidth by remember { mutableFloatStateOf(1f) }
    var stickActive by remember { mutableStateOf(false) }
    var stickOrigin by remember { mutableStateOf(Offset.Zero) }
    var stickKnob by remember { mutableStateOf(Offset.Zero) }

    Box(
        modifier = Modifier
            .fillMaxSize()
            .onSizeChanged { playfieldWidth = it.width.toFloat().coerceAtLeast(1f) }
            .pointerInput(touchCfg.leftHanded, touchCfg.stickDeadzone, touchCfg.lookSensitivity) {
                var movePointerId: PointerId? = null
                var lookPointerId: PointerId? = null
                var origin = Offset.Zero

                awaitEachGesture {
                    while (true) {
                        val event = awaitPointerEvent()
                        val halfW = playfieldWidth * 0.5f
                        var anyPressed = false

                        for (change in event.changes) {
                            if (change.pressed) anyPressed = true
                            val isNewlyPressed = change.pressed && !change.previousPressed
                            val isReleased = !change.pressed && change.previousPressed

                            if (isNewlyPressed) {
                                val inMoveZone = if (touchCfg.leftHanded) {
                                    change.position.x >= halfW
                                } else {
                                    change.position.x < halfW
                                }
                                if (inMoveZone && movePointerId == null) {
                                    movePointerId = change.id
                                    origin = change.position
                                    stickOrigin = origin
                                    stickKnob = origin
                                    stickActive = true
                                    change.consume()
                                } else if (lookPointerId == null) {
                                    lookPointerId = change.id
                                    change.consume()
                                }
                            } else if (isReleased) {
                                if (change.id == movePointerId) {
                                    movePointerId = null
                                    stickActive = false
                                    engine.setMoveInput(0f, 0f)
                                    change.consume()
                                } else if (change.id == lookPointerId) {
                                    lookPointerId = null
                                    change.consume()
                                }
                            } else if (change.pressed) {
                                if (change.id == movePointerId) {
                                    val maxRadius = 130f * scale
                                    val rawStrafe = ((change.position.x - origin.x) / maxRadius).coerceIn(-1f, 1f)
                                    val rawForward = ((origin.y - change.position.y) / maxRadius).coerceIn(-1f, 1f)
                                    val dz = touchCfg.stickDeadzone
                                    val strafe = if (abs(rawStrafe) < dz) 0f else rawStrafe
                                    val forward = if (abs(rawForward) < dz) 0f else rawForward
                                    engine.setMoveInput(forward, strafe)
                                    val visualRadius = 90f * scale
                                    stickKnob = Offset(
                                        origin.x + rawStrafe * visualRadius,
                                        origin.y - rawForward * visualRadius
                                    )
                                    change.consume()
                                } else if (change.id == lookPointerId) {
                                    val delta = change.position - change.previousPosition
                                    if (delta.x != 0f || delta.y != 0f) {
                                        engine.onTouchDrag(
                                            delta.x * touchCfg.lookSensitivity,
                                            delta.y * touchCfg.lookSensitivity
                                        )
                                    }
                                    change.consume()
                                }
                            }
                        }
                        if (!anyPressed) {
                            movePointerId = null
                            lookPointerId = null
                            stickActive = false
                            engine.setMoveInput(0f, 0f)
                            break
                        }
                    }
                }
            }
    ) {
        // Virtual Thumbstick Canvas
        if (stickActive) {
            Canvas(modifier = Modifier.fillMaxSize()) {
                val ringRadius = 62.dp.toPx() * scale
                val knobRadius = 26.dp.toPx() * scale
                drawCircle(
                    color = Color.White.copy(alpha = 0.10f * opacity),
                    radius = ringRadius,
                    center = stickOrigin
                )
                drawCircle(
                    color = GoldSrcColors.Amber.copy(alpha = 0.55f * opacity),
                    radius = ringRadius,
                    center = stickOrigin,
                    style = Stroke(width = 2.dp.toPx())
                )
                drawCircle(
                    color = GoldSrcColors.Amber.copy(alpha = 0.85f * opacity),
                    radius = knobRadius,
                    center = stickKnob
                )
            }
        }

        // Top-Right Telemetry & Menu/Console Bar
        Row(
            modifier = Modifier
                .align(Alignment.TopEnd)
                .padding(12.dp),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            if (state.gameOptions.showPos) {
                val mode = if (state.noclip) "NOCLIP" else "WALK"
                val label = if (state.activeMapName.isNotBlank()) {
                    "${state.activeMapName} • $mode • ${state.telemetry.fps} FPS • ${state.telemetry.speedUps} ups"
                } else {
                    "${state.currentModTitle} • ${state.telemetry.fps} FPS"
                }
                Surface(
                    color = Color(0xAA0C0E12),
                    shape = RoundedCornerShape(8.dp)
                ) {
                    Text(
                        text = label,
                        style = MaterialTheme.typography.labelSmall,
                        color = Color.White,
                        modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp)
                    )
                }
            }

            if (state.isCounterStrike) {
                HudTapChip("BUY", Icons.Rounded.ShoppingCart, Color(0xCC2C3A48)) {
                    engine.toggleBuyMenu()
                }
                HudTapChip("TEAM", null, Color(0xCC2C3A48)) {
                    engine.toggleTeamMenu()
                }
            }

            Surface(
                onClick = onOpenDrawer,
                color = Color(0xCC1E242D),
                shape = RoundedCornerShape(8.dp)
            ) {
                Icon(
                    imageVector = Icons.Rounded.Terminal,
                    contentDescription = "Quick Console",
                    tint = GoldSrcColors.Amber,
                    modifier = Modifier.padding(8.dp).size(18.dp)
                )
            }

            Surface(
                onClick = onOpenMenu,
                color = GoldSrcColors.Amber.copy(alpha = 0.90f),
                shape = RoundedCornerShape(8.dp)
            ) {
                Row(
                    modifier = Modifier.padding(horizontal = 12.dp, vertical = 7.dp),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(4.dp)
                ) {
                    Icon(
                        imageVector = Icons.Rounded.Menu,
                        contentDescription = null,
                        tint = Color(0xFF1A1205),
                        modifier = Modifier.size(16.dp)
                    )
                    Text(
                        text = "MENU",
                        color = Color(0xFF1A1205),
                        fontWeight = FontWeight.Bold,
                        fontSize = 12.sp
                    )
                }
            }
        }

        // Top-Left Quick Save / Load & Voice PTT
        Row(
            modifier = Modifier
                .align(Alignment.TopStart)
                .padding(12.dp)
                .alpha(opacity),
            horizontalArrangement = Arrangement.spacedBy(6.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            HudTapChip("QSAVE", null, Color(0xAA26303D), onClick = onQuickSave)
            HudTapChip("QLOAD", null, Color(0xAA26303D), onClick = onQuickLoad)
            if (state.voicePttEnabled) {
                HudHoldButton(
                    label = if (state.voicePttActive) "PTT ON" else "PTT",
                    bgColor = if (state.voicePttActive) GoldSrcColors.GreenReady else Color(0xAA26303D),
                    size = (44 * scale).dp,
                    showLabel = touchCfg.showActionLabels,
                    onHoldChange = onVoicePttPress
                )
            }
        }

        // Customizable Action Cluster
        val clusterAlign = if (touchCfg.leftHanded) Alignment.BottomStart else Alignment.BottomEnd
        Column(
            modifier = Modifier
                .align(clusterAlign)
                .padding(16.dp)
                .alpha(opacity),
            horizontalAlignment = if (touchCfg.leftHanded) Alignment.Start else Alignment.End,
            verticalArrangement = Arrangement.spacedBy(8.dp)
        ) {
            // Secondary toggles & weapon actions
            Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                HudTapChip(
                    label = if (state.noclip) "NOCLIP" else "FLY",
                    icon = null,
                    bgColor = if (state.noclip) GoldSrcColors.GreenReady.copy(alpha = 0.85f) else Color(0xB82A5C3E),
                    onClick = onToggleNoclip
                )
                HudTapChip(
                    label = "SPRINT",
                    icon = null,
                    bgColor = if (state.sprint) GoldSrcColors.Amber.copy(alpha = 0.85f) else Color(0xB8384456),
                    onClick = onToggleSprint
                )
                HudTapChip(
                    label = "CROUCH",
                    icon = null,
                    bgColor = if (state.crouching) GoldSrcColors.Amber.copy(alpha = 0.85f) else Color(0xB8383C48),
                    onClick = onToggleCrouch
                )
                HudTapChip("RLD", null, Color(0xB8384252)) { engine.triggerReload() }
                HudTapChip("WEAP", null, Color(0xB8384252)) { engine.cycleWeapon() }
            }

            // Primary Combat / Movement Cluster
            Row(
                horizontalArrangement = Arrangement.spacedBy(10.dp),
                verticalAlignment = Alignment.Bottom
            ) {
                HudHoldButton(
                    label = "ALT",
                    bgColor = Color(0xCC3C4654),
                    size = (50 * scale).dp,
                    showLabel = touchCfg.showActionLabels,
                    onHoldChange = { engine.setAltFire(it) }
                )
                HudHoldButton(
                    label = "USE",
                    bgColor = if (state.telemetry.hasNearbyUsable) GoldSrcColors.GreenReady else Color(0xCC384252),
                    size = (54 * scale).dp,
                    showLabel = touchCfg.showActionLabels,
                    onHoldChange = { engine.setUse(it) }
                )
                HudHoldButton(
                    label = "JUMP",
                    bgColor = GoldSrcColors.AmberDark,
                    size = (58 * scale).dp,
                    showLabel = touchCfg.showActionLabels,
                    onHoldChange = { engine.setJump(it) }
                )
                FireDragButton(
                    size = (68 * scale).dp,
                    lookSensitivity = touchCfg.lookSensitivity,
                    showLabel = touchCfg.showActionLabels,
                    onFireChange = { engine.setFire(it) },
                    onDragLook = { dx, dy -> engine.onTouchDrag(dx, dy) }
                )
            }
        }

        // CS Buy Menu & Team Selection Overlays
        val csAlign = if (touchCfg.leftHanded) Alignment.BottomEnd else Alignment.BottomStart
        if (state.isCounterStrike && state.telemetry.buyMenuOpen) {
            CsBuyOverlay(
                modifier = Modifier
                    .align(csAlign)
                    .padding(18.dp),
                onNumber = { engine.buyMenuNumber(it) }
            )
        } else if (state.isCounterStrike && state.telemetry.teamMenuOpen) {
            CsTeamOverlay(
                modifier = Modifier
                    .align(csAlign)
                    .padding(18.dp),
                onSelect = { engine.teamMenuSelect(it) }
            )
        }
    }
}

@Composable
private fun FireDragButton(
    size: Dp,
    lookSensitivity: Float,
    showLabel: Boolean,
    onFireChange: (Boolean) -> Unit,
    onDragLook: (Float, Float) -> Unit
) {
    var pressed by remember { mutableStateOf(false) }

    Box(
        modifier = Modifier
            .size(size)
            .clip(CircleShape)
            .background(if (pressed) GoldSrcColors.RedAlert else Color(0xD9C84232))
            .border(2.dp, Color.White.copy(alpha = 0.45f), CircleShape)
            .pointerInput(lookSensitivity) {
                awaitEachGesture {
                    while (true) {
                        val event = awaitPointerEvent()
                        val change = event.changes.firstOrNull() ?: break
                        if (change.pressed && !change.previousPressed) {
                            pressed = true
                            onFireChange(true)
                            change.consume()
                        } else if (!change.pressed && change.previousPressed) {
                            pressed = false
                            onFireChange(false)
                            change.consume()
                            break
                        } else if (change.pressed) {
                            val d = change.position - change.previousPosition
                            if (d.x != 0f || d.y != 0f) {
                                onDragLook(d.x * lookSensitivity, d.y * lookSensitivity)
                            }
                            change.consume()
                        }
                    }
                }
            },
        contentAlignment = Alignment.Center
    ) {
        if (showLabel) {
            Text(
                text = "FIRE",
                color = Color.White,
                fontWeight = FontWeight.ExtraBold,
                fontSize = 13.sp
            )
        }
    }
}

@Composable
private fun HudHoldButton(
    label: String,
    bgColor: Color,
    size: Dp,
    showLabel: Boolean,
    onHoldChange: (Boolean) -> Unit
) {
    var pressed by remember { mutableStateOf(false) }

    Box(
        modifier = Modifier
            .size(size)
            .clip(CircleShape)
            .background(if (pressed) GoldSrcColors.Amber else bgColor)
            .border(1.5.dp, Color.White.copy(alpha = 0.35f), CircleShape)
            .pointerInput(Unit) {
                awaitEachGesture {
                    while (true) {
                        val event = awaitPointerEvent()
                        val change = event.changes.firstOrNull() ?: break
                        if (change.pressed && !change.previousPressed) {
                            pressed = true
                            onHoldChange(true)
                            change.consume()
                        } else if (!change.pressed && change.previousPressed) {
                            pressed = false
                            onHoldChange(false)
                            change.consume()
                            break
                        } else if (change.pressed) {
                            change.consume()
                        }
                    }
                }
            },
        contentAlignment = Alignment.Center
    ) {
        if (showLabel) {
            Text(
                text = label,
                color = Color.White,
                fontWeight = FontWeight.Bold,
                fontSize = 11.sp
            )
        }
    }
}

@Composable
private fun HudTapChip(
    label: String,
    icon: androidx.compose.ui.graphics.vector.ImageVector?,
    bgColor: Color,
    onClick: () -> Unit
) {
    Surface(
        onClick = onClick,
        color = bgColor,
        shape = RoundedCornerShape(8.dp)
    ) {
        Row(
            modifier = Modifier.padding(horizontal = 10.dp, vertical = 7.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(4.dp)
        ) {
            if (icon != null) {
                Icon(icon, contentDescription = null, tint = Color.White, modifier = Modifier.size(14.dp))
            }
            Text(
                text = label,
                color = Color.White,
                fontWeight = FontWeight.SemiBold,
                fontSize = 11.sp
            )
        }
    }
}

@Composable
private fun CsBuyOverlay(
    modifier: Modifier = Modifier,
    onNumber: (Int) -> Unit
) {
    Surface(
        modifier = modifier,
        color = Color(0xD8101418),
        shape = RoundedCornerShape(10.dp)
    ) {
        Column(modifier = Modifier.padding(12.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
            Text(
                text = "BUY MENU (1–8, 0 BACK/CLOSE)",
                color = GoldSrcColors.Amber,
                fontWeight = FontWeight.Bold,
                fontSize = 11.sp
            )
            Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                (1..5).forEach { n ->
                    Button(
                        onClick = { onNumber(n) },
                        contentPadding = PaddingValues(horizontal = 12.dp, vertical = 6.dp),
                        colors = ButtonDefaults.buttonColors(containerColor = GoldSrcColors.SurfaceVariant)
                    ) {
                        Text("$n", fontWeight = FontWeight.Bold)
                    }
                }
            }
            Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                (6..8).forEach { n ->
                    Button(
                        onClick = { onNumber(n) },
                        contentPadding = PaddingValues(horizontal = 12.dp, vertical = 6.dp),
                        colors = ButtonDefaults.buttonColors(containerColor = GoldSrcColors.SurfaceVariant)
                    ) {
                        Text("$n", fontWeight = FontWeight.Bold)
                    }
                }
                Button(
                    onClick = { onNumber(0) },
                    contentPadding = PaddingValues(horizontal = 12.dp, vertical = 6.dp),
                    colors = ButtonDefaults.buttonColors(containerColor = Color(0xFF783830))
                ) {
                    Text("0 Back", fontWeight = FontWeight.Bold)
                }
            }
        }
    }
}

@Composable
private fun CsTeamOverlay(
    modifier: Modifier = Modifier,
    onSelect: (Int) -> Unit
) {
    Surface(
        modifier = modifier,
        color = Color(0xD8101418),
        shape = RoundedCornerShape(10.dp)
    ) {
        Column(modifier = Modifier.padding(12.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
            Text(
                text = "CHOOSE TEAM",
                color = GoldSrcColors.Amber,
                fontWeight = FontWeight.Bold,
                fontSize = 11.sp
            )
            Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                Button(
                    onClick = { onSelect(1) },
                    colors = ButtonDefaults.buttonColors(containerColor = Color(0xFFA43A2C))
                ) { Text("1: T") }
                Button(
                    onClick = { onSelect(2) },
                    colors = ButtonDefaults.buttonColors(containerColor = Color(0xFF2E62A8))
                ) { Text("2: CT") }
                Button(
                    onClick = { onSelect(5) },
                    colors = ButtonDefaults.buttonColors(containerColor = GoldSrcColors.SurfaceVariant)
                ) { Text("5: Auto") }
                Button(
                    onClick = { onSelect(6) },
                    colors = ButtonDefaults.buttonColors(containerColor = Color(0xFF523838))
                ) { Text("6: Close") }
            }
        }
    }
}
