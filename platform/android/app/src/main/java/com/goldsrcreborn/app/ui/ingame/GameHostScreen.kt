package com.goldsrcreborn.app.ui.ingame

import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.asPaddingValues
import androidx.compose.foundation.layout.displayCutout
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
import androidx.compose.material.icons.rounded.FlashlightOn
import androidx.compose.material.icons.rounded.Menu
import androidx.compose.material.icons.rounded.Save
import androidx.compose.material.icons.rounded.Send
import androidx.compose.material.icons.rounded.ShoppingCart
import androidx.compose.material.icons.rounded.Terminal
import androidx.compose.material.icons.rounded.Tune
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
import androidx.compose.runtime.mutableIntStateOf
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
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.input.pointer.PointerId
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalDensity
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
import kotlin.math.hypot

@Composable
fun GameHostScreen(
    state: LauncherUiState,
    engine: NativeEngineBridge,
    onSurfaceCreated: (Surface, Int, Int) -> Unit,
    onSurfaceChanged: (Int, Int) -> Unit,
    onSurfaceDestroyed: () -> Unit,
    onOpenMenu: () -> Unit,
    onOpenInEngineOptions: () -> Unit,
    onToggleNoclip: () -> Unit,
    onToggleSprint: () -> Unit,
    onSetSprintDirect: (Boolean) -> Unit,
    onToggleCrouch: () -> Unit,
    onSetCrouchDirect: (Boolean) -> Unit,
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
                modifier = Modifier
                    .width(336.dp)
                    .border(1.dp, GoldSrcColors.Outline)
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
                            text = "Tactical Actions & Console",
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

                    // Quick Tactical Actions (keeps in-game HUD completely uncluttered!)
                    Row(horizontalArrangement = Arrangement.spacedBy(6.dp), modifier = Modifier.fillMaxWidth()) {
                        OutlinedButton(
                            onClick = {
                                engine.handleKeyEvent("g", true)
                                engine.handleKeyEvent("g", false)
                                scope.launch { drawerState.close() }
                            },
                            modifier = Modifier.weight(1f)
                        ) { Text("Drop", fontSize = 11.sp) }
                        if (state.isCounterStrike) {
                            OutlinedButton(
                                onClick = {
                                    engine.handleKeyEvent("n", true)
                                    engine.handleKeyEvent("n", false)
                                    scope.launch { drawerState.close() }
                                },
                                modifier = Modifier.weight(1f)
                            ) { Text("NVG", fontSize = 11.sp) }
                            OutlinedButton(
                                onClick = {
                                    engine.handleKeyEvent("z", true)
                                    engine.handleKeyEvent("z", false)
                                    scope.launch { drawerState.close() }
                                },
                                modifier = Modifier.weight(1f)
                            ) { Text("Radio", fontSize = 11.sp) }
                        } else {
                            OutlinedButton(
                                onClick = {
                                    onOpenInEngineOptions()
                                    scope.launch { drawerState.close() }
                                },
                                modifier = Modifier.weight(1f)
                            ) { Text("VGUI Opts", fontSize = 11.sp) }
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
                            .border(1.dp, GoldSrcColors.Outline, RoundedCornerShape(8.dp))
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

                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        OutlinedButton(
                            onClick = {
                                scope.launch { drawerState.close() }
                                onOpenInEngineOptions()
                            },
                            modifier = Modifier.weight(1f)
                        ) {
                            Text("VGUI Options")
                        }
                        Button(
                            onClick = {
                                scope.launch { drawerState.close() }
                                onOpenMenu()
                            },
                            modifier = Modifier.weight(1f),
                            colors = ButtonDefaults.buttonColors(containerColor = GoldSrcColors.Amber)
                        ) {
                            Text("Launcher", color = Color(0xFF181104), fontWeight = FontWeight.Bold)
                        }
                    }
                }
            }
        }
    ) {
        Box(modifier = Modifier.fillMaxSize()) {
            // 1. Native Vulkan SurfaceView (edge-to-edge fullscreen)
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

            // 2. In-Game Touch & HUD Overlay (or Direct Touch-to-Engine VGUI2 Layer)
            if (!state.menuOpen) {
                if (state.telemetry.engineUiOpen) {
                    EngineVguiTouchBridgeLayer(engine = engine)
                } else {
                    InGameHudOverlay(
                        state = state,
                        engine = engine,
                        onOpenMenu = onOpenMenu,
                        onOpenInEngineOptions = onOpenInEngineOptions,
                        onOpenDrawer = { scope.launch { drawerState.open() } },
                        onToggleSprint = onToggleSprint,
                        onSetSprintDirect = onSetSprintDirect,
                        onToggleCrouch = onToggleCrouch,
                        onSetCrouchDirect = onSetCrouchDirect,
                        onVoicePttPress = onVoicePttPress
                    )
                }
            }

            // 3. Full Launcher / Pause Overlay
            if (state.menuOpen) {
                launcherOverlay()
            }
        }
    }
}

// Forwards direct touch taps, slider drags, and two-finger/scroll gestures straight into
// the in-engine v0.11.1/v0.11.2 #11151B VGUI2 dialogs (6-tab Options, CS Buy/Team/Class/Radio menus).
@Composable
private fun EngineVguiTouchBridgeLayer(engine: NativeEngineBridge) {
    var viewW by remember { mutableFloatStateOf(1f) }
    var viewH by remember { mutableFloatStateOf(1f) }
    val cutoutPadding = WindowInsets.displayCutout.asPaddingValues()

    Box(
        modifier = Modifier
            .fillMaxSize()
            .onSizeChanged {
                viewW = it.width.toFloat().coerceAtLeast(1f)
                viewH = it.height.toFloat().coerceAtLeast(1f)
            }
            .pointerInput(Unit) {
                var primaryId: PointerId? = null
                var scrollAccumY = 0f

                awaitEachGesture {
                    while (true) {
                        val event = awaitPointerEvent()
                        var anyPressed = false

                        // Two-finger vertical scroll -> VGUI2 wheel scroll
                        val pressedChanges = event.changes.filter { it.pressed }
                        if (pressedChanges.size >= 2) {
                            anyPressed = true
                            val avgDy = pressedChanges.map { it.position.y - it.previousPosition.y }.average().toFloat()
                            scrollAccumY += avgDy
                            val stepPx = 36f
                            while (abs(scrollAccumY) >= stepPx) {
                                val dir = if (scrollAccumY > 0f) 1 else -1
                                engine.onMouseWheel(dir)
                                scrollAccumY -= dir * stepPx
                            }
                            pressedChanges.forEach { it.consume() }
                            continue
                        }

                        for (change in event.changes) {
                            if (change.pressed) anyPressed = true
                            val normX = (change.position.x / viewW).coerceIn(0f, 1f)
                            val normY = (change.position.y / viewH).coerceIn(0f, 1f)

                            if (change.pressed && !change.previousPressed) {
                                if (primaryId == null) {
                                    primaryId = change.id
                                    scrollAccumY = 0f
                                    engine.onPointerEvent(0, normX, normY)
                                    change.consume()
                                }
                            } else if (!change.pressed && change.previousPressed) {
                                if (change.id == primaryId) {
                                    engine.onPointerEvent(1, normX, normY)
                                    engine.onPointerEvent(2, normX, normY)
                                    primaryId = null
                                    change.consume()
                                }
                            } else if (change.pressed && change.id == primaryId) {
                                val d = change.position - change.previousPosition
                                if (d.x != 0f || d.y != 0f) {
                                    engine.onPointerEvent(1, normX, normY)
                                }
                                change.consume()
                            }
                        }

                        if (!anyPressed) {
                            primaryId = null
                            break
                        }
                    }
                }
            }
    ) {
        // Minimal floating Close/ESC pill at top-right safe area so any VGUI2 menu can always be closed cleanly by touch
        Surface(
            onClick = {
                engine.handleKeyEvent("ESCAPE", true)
                engine.handleKeyEvent("ESCAPE", false)
            },
            color = GoldSrcColors.GlassHUD,
            border = BorderStroke(1.dp, GoldSrcColors.Amber.copy(alpha = 0.7f)),
            shape = RoundedCornerShape(10.dp),
            modifier = Modifier
                .align(Alignment.TopEnd)
                .padding(cutoutPadding)
                .padding(12.dp)
        ) {
            Row(
                modifier = Modifier.padding(horizontal = 12.dp, vertical = 7.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(5.dp)
            ) {
                Icon(
                    imageVector = Icons.Rounded.Close,
                    contentDescription = "Close Menu",
                    tint = GoldSrcColors.Amber,
                    modifier = Modifier.size(15.dp)
                )
                Text(
                    text = "CLOSE (ESC)",
                    color = GoldSrcColors.TextPrimary,
                    fontWeight = FontWeight.Bold,
                    fontSize = 11.sp
                )
            }
        }
    }
}

@Composable
private fun InGameHudOverlay(
    state: LauncherUiState,
    engine: NativeEngineBridge,
    onOpenMenu: () -> Unit,
    onOpenInEngineOptions: () -> Unit,
    onOpenDrawer: () -> Unit,
    onToggleSprint: () -> Unit,
    onSetSprintDirect: (Boolean) -> Unit,
    onToggleCrouch: () -> Unit,
    onSetCrouchDirect: (Boolean) -> Unit,
    onVoicePttPress: (Boolean) -> Unit
) {
    val touchCfg = state.touchConfig
    val scale = touchCfg.controlScale
    val opacity = touchCfg.controlOpacity
    val density = LocalDensity.current
    val cutoutPadding = WindowInsets.displayCutout.asPaddingValues()

    // Density-independent thumbstick radii (comfortable across 320dpi..560dpi screens!)
    val maxStickRadiusPx = with(density) { (78.dp * scale).toPx() }
    val visualStickRadiusPx = with(density) { (56.dp * scale).toPx() }
    val bottomSafeHeightPx = with(density) { 64.dp.toPx() }

    var playfieldWidth by remember { mutableFloatStateOf(1f) }
    var playfieldHeight by remember { mutableFloatStateOf(1f) }
    var stickActive by remember { mutableStateOf(false) }
    var stickAutoSprintActive by remember { mutableStateOf(false) }
    var stickOrigin by remember { mutableStateOf(Offset.Zero) }
    var stickKnob by remember { mutableStateOf(Offset.Zero) }
    var selectedSlot by remember { mutableIntStateOf(0) }

    Box(
        modifier = Modifier
            .fillMaxSize()
            .onSizeChanged {
                playfieldWidth = it.width.toFloat().coerceAtLeast(1f)
                playfieldHeight = it.height.toFloat().coerceAtLeast(1f)
            }
            .pointerInput(
                touchCfg.leftHanded,
                touchCfg.stickDeadzone,
                touchCfg.lookSensitivity,
                touchCfg.autoSprint,
                maxStickRadiusPx,
                visualStickRadiusPx
            ) {
                var movePointerId: PointerId? = null
                var lookPointerId: PointerId? = null
                var origin = Offset.Zero
                var autoSprinting = false

                awaitEachGesture {
                    while (true) {
                        val event = awaitPointerEvent()
                        val splitX = if (touchCfg.leftHanded) playfieldWidth * 0.56f else playfieldWidth * 0.44f
                        var anyPressed = false

                        for (change in event.changes) {
                            if (change.pressed) anyPressed = true
                            val isNewlyPressed = change.pressed && !change.previousPressed
                            val isReleased = !change.pressed && change.previousPressed

                            if (isNewlyPressed) {
                                val inMoveZone = if (touchCfg.leftHanded) {
                                    change.position.x >= splitX
                                } else {
                                    change.position.x < splitX
                                }
                                if (inMoveZone && movePointerId == null) {
                                    movePointerId = change.id
                                    // Keep floating thumbstick origin slightly above bottom edge so thumb never hits gesture bar
                                    val clampedY = change.position.y.coerceAtMost(
                                        (playfieldHeight - bottomSafeHeightPx).coerceAtLeast(80f)
                                    )
                                    origin = Offset(change.position.x, clampedY)
                                    stickOrigin = origin
                                    stickKnob = origin
                                    stickActive = true
                                    stickAutoSprintActive = false
                                    change.consume()
                                } else if (lookPointerId == null) {
                                    lookPointerId = change.id
                                    change.consume()
                                }
                            } else if (isReleased) {
                                if (change.id == movePointerId) {
                                    movePointerId = null
                                    stickActive = false
                                    stickAutoSprintActive = false
                                    engine.setMoveInput(0f, 0f)
                                    if (autoSprinting) {
                                        autoSprinting = false
                                        onSetSprintDirect(false)
                                    }
                                    change.consume()
                                } else if (change.id == lookPointerId) {
                                    lookPointerId = null
                                    change.consume()
                                }
                            } else if (change.pressed) {
                                if (change.id == movePointerId) {
                                    val dx = change.position.x - origin.x
                                    val dy = origin.y - change.position.y
                                    val rawStrafe = (dx / maxStickRadiusPx).coerceIn(-1f, 1f)
                                    val rawForward = (dy / maxStickRadiusPx).coerceIn(-1f, 1f)
                                    val dz = touchCfg.stickDeadzone
                                    val strafe = if (abs(rawStrafe) < dz) 0f else rawStrafe
                                    val forward = if (abs(rawForward) < dz) 0f else rawForward
                                    engine.setMoveInput(forward, strafe)

                                    val distNorm = (hypot(dx, dy) / maxStickRadiusPx).coerceIn(0f, 1.35f)
                                    val wantAutoSprint = touchCfg.autoSprint && forward > 0.72f && distNorm > 0.92f
                                    if (wantAutoSprint != autoSprinting) {
                                        autoSprinting = wantAutoSprint
                                        stickAutoSprintActive = wantAutoSprint
                                        onSetSprintDirect(wantAutoSprint)
                                    }

                                    val clampedDist = distNorm.coerceAtMost(1f)
                                    val rawLen = hypot(dx, dy).coerceAtLeast(1e-4f)
                                    stickKnob = Offset(
                                        origin.x + (dx / rawLen) * clampedDist * visualStickRadiusPx,
                                        origin.y - (dy / rawLen) * clampedDist * visualStickRadiusPx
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
                            stickAutoSprintActive = false
                            engine.setMoveInput(0f, 0f)
                            if (autoSprinting) {
                                autoSprinting = false
                                onSetSprintDirect(false)
                            }
                            break
                        }
                    }
                }
            }
    ) {
        // 1. Virtual Thumbstick Canvas (leaves bottom-left v0.11.1 Health/Armor HUD completely unobstructed!)
        if (stickActive) {
            Canvas(modifier = Modifier.fillMaxSize()) {
                val ringRadius = visualStickRadiusPx
                val knobRadius = (24.dp * scale).toPx()
                val ringColor = if (stickAutoSprintActive) GoldSrcColors.GreenReady else GoldSrcColors.Amber
                drawCircle(
                    color = Color(0xFF11151B).copy(alpha = 0.42f * opacity),
                    radius = ringRadius,
                    center = stickOrigin
                )
                drawCircle(
                    color = ringColor.copy(alpha = 0.65f * opacity),
                    radius = ringRadius,
                    center = stickOrigin,
                    style = Stroke(width = 2.dp.toPx())
                )
                drawCircle(
                    color = ringColor.copy(alpha = 0.90f * opacity),
                    radius = knobRadius,
                    center = stickKnob
                )
            }
        }

        // 2. Top-Center Compact #11151B Dark-Glass Pill Bar
        // Keeps Top-Left (CS Radar & HL1 Weapon Buckets) and Top-Right (CS Kill Feed) 100% clear!
        Surface(
            color = GoldSrcColors.GlassHUD.copy(alpha = 0.84f * opacity),
            border = BorderStroke(1.dp, GoldSrcColors.Outline.copy(alpha = 0.75f)),
            shape = RoundedCornerShape(12.dp),
            modifier = Modifier
                .align(Alignment.TopCenter)
                .padding(top = 8.dp)
        ) {
            Row(
                modifier = Modifier.padding(horizontal = 8.dp, vertical = 5.dp),
                horizontalArrangement = Arrangement.spacedBy(6.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                HudTapChip("MENU", Icons.Rounded.Menu, GoldSrcColors.Amber.copy(alpha = 0.92f), darkText = true) {
                    onOpenMenu()
                }
                HudTapChip("OPTS", Icons.Rounded.Tune, GoldSrcColors.SurfaceElevated) {
                    onOpenInEngineOptions()
                }
                if (state.isCounterStrike) {
                    HudTapChip("BUY", Icons.Rounded.ShoppingCart, GoldSrcColors.SurfaceElevated) {
                        engine.toggleBuyMenu()
                    }
                    HudTapChip("TEAM", null, GoldSrcColors.SurfaceElevated) {
                        engine.toggleTeamMenu()
                    }
                } else {
                    HudTapChip("LIGHT", Icons.Rounded.FlashlightOn, GoldSrcColors.SurfaceElevated) {
                        engine.handleKeyEvent("f", true)
                        engine.handleKeyEvent("f", false)
                    }
                }
                HudHoldChip(
                    label = "TAB",
                    bgColor = GoldSrcColors.SurfaceElevated,
                    onHoldChange = { held -> engine.handleKeyEvent("TAB", held) }
                )
                HudTapChip("CMD", Icons.Rounded.Terminal, GoldSrcColors.SurfaceElevated) {
                    onOpenDrawer()
                }
                if (state.gameOptions.showPos) {
                    Text(
                        text = "${state.telemetry.fps} FPS • ${state.telemetry.speedUps} ups",
                        style = MaterialTheme.typography.labelSmall,
                        color = GoldSrcColors.Amber,
                        modifier = Modifier.padding(horizontal = 4.dp)
                    )
                }
            }
        }

        // 3. Bottom-Center Compact 1–5 Weapon Slot Strip (sits cleanly between Health/Armor on left
        //    and Timer/Ammo on right, with 54dp bottom clearance above CS Round Timer!)
        if (touchCfg.showWeaponStrip) {
            Surface(
                color = GoldSrcColors.GlassHUD.copy(alpha = 0.76f * opacity),
                border = BorderStroke(1.dp, GoldSrcColors.Outline.copy(alpha = 0.65f)),
                shape = RoundedCornerShape(10.dp),
                modifier = Modifier
                    .align(Alignment.BottomCenter)
                    .padding(bottom = 52.dp)
            ) {
                Row(
                    modifier = Modifier.padding(horizontal = 6.dp, vertical = 4.dp),
                    horizontalArrangement = Arrangement.spacedBy(5.dp),
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    val slotLabels = if (state.isCounterStrike) {
                        listOf(1 to "1 PRI", 2 to "2 SEC", 3 to "3 KNF", 4 to "4 GRN", 5 to "5 C4")
                    } else {
                        listOf(1 to "1", 2 to "2", 3 to "3", 4 to "4", 5 to "5")
                    }
                    slotLabels.forEach { (slot, label) ->
                        val isSel = (selectedSlot == slot)
                        Surface(
                            onClick = {
                                selectedSlot = slot
                                engine.selectWeaponSlot(slot)
                            },
                            color = if (isSel) GoldSrcColors.AmberMuted else GoldSrcColors.SurfaceElevated.copy(alpha = 0.85f),
                            border = BorderStroke(
                                1.dp,
                                if (isSel) GoldSrcColors.Amber else GoldSrcColors.Outline.copy(alpha = 0.55f)
                            ),
                            shape = RoundedCornerShape(7.dp)
                        ) {
                            Text(
                                text = label,
                                color = if (isSel) GoldSrcColors.Amber else GoldSrcColors.TextPrimary,
                                fontWeight = FontWeight.Bold,
                                fontSize = 11.sp,
                                modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp)
                            )
                        }
                    }
                }
            }
        }

        // 4. Elevated Ergonomic Thumb-Arc Combat Cluster
        // Bottom padding = 76dp keeps the bottom-right v0.11.1 1:1 HL1/CS Ammo + $Money HUD 100% unobstructed!
        val clusterAlign = if (touchCfg.leftHanded) Alignment.BottomStart else Alignment.BottomEnd
        Column(
            modifier = Modifier
                .align(clusterAlign)
                .padding(cutoutPadding)
                .padding(start = 18.dp, end = 18.dp, bottom = 76.dp)
                .alpha(opacity),
            horizontalAlignment = if (touchCfg.leftHanded) Alignment.Start else Alignment.End,
            verticalArrangement = Arrangement.spacedBy(10.dp)
        ) {
            // Upper utility row (Reload, Alt-Fire/Zoom, Sprint/Walk, Optional Voice PTT)
            Row(
                horizontalArrangement = Arrangement.spacedBy(8.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                if (state.voicePttEnabled) {
                    HudHoldButton(
                        label = if (state.voicePttActive) "MIC" else "PTT",
                        bgColor = if (state.voicePttActive) GoldSrcColors.GreenReady else GoldSrcColors.GlassHUD,
                        size = (44 * scale).dp,
                        showLabel = touchCfg.showActionLabels,
                        onHoldChange = onVoicePttPress
                    )
                }
                if (!touchCfg.autoSprint) {
                    HudTapRoundButton(
                        label = "RUN",
                        active = state.sprint,
                        size = (44 * scale).dp,
                        showLabel = touchCfg.showActionLabels,
                        onClick = onToggleSprint
                    )
                }
                HudTapRoundButton(
                    label = "RLD",
                    active = false,
                    size = (46 * scale).dp,
                    showLabel = touchCfg.showActionLabels,
                    onClick = { engine.triggerReload() }
                )
                HudHoldButton(
                    label = if (state.isCounterStrike) "ZOOM" else "ALT",
                    bgColor = GoldSrcColors.SurfaceElevated,
                    size = (50 * scale).dp,
                    showLabel = touchCfg.showActionLabels,
                    onHoldChange = { engine.setAltFire(it) }
                )
            }

            // Primary Combat Arc: Crouch + Contextual Use + Jump + Large Fire-Drag Button
            Row(
                horizontalArrangement = Arrangement.spacedBy(10.dp),
                verticalAlignment = Alignment.Bottom
            ) {
                if (touchCfg.crouchHoldMode) {
                    HudHoldButton(
                        label = "DUCK",
                        bgColor = if (state.crouching) GoldSrcColors.AmberDark else GoldSrcColors.SurfaceElevated,
                        size = (50 * scale).dp,
                        showLabel = touchCfg.showActionLabels,
                        onHoldChange = onSetCrouchDirect
                    )
                } else {
                    HudTapRoundButton(
                        label = "DUCK",
                        active = state.crouching,
                        size = (50 * scale).dp,
                        showLabel = touchCfg.showActionLabels,
                        onClick = onToggleCrouch
                    )
                }

                HudHoldButton(
                    label = "USE",
                    bgColor = if (state.telemetry.hasNearbyUsable) GoldSrcColors.GreenReady else GoldSrcColors.SurfaceElevated,
                    borderColor = if (state.telemetry.hasNearbyUsable) Color.White else GoldSrcColors.Outline,
                    size = (52 * scale).dp,
                    showLabel = touchCfg.showActionLabels,
                    onHoldChange = { engine.setUse(it) }
                )

                HudHoldButton(
                    label = "JUMP",
                    bgColor = GoldSrcColors.AmberDark.copy(alpha = 0.88f),
                    borderColor = GoldSrcColors.Amber,
                    size = (58 * scale).dp,
                    showLabel = touchCfg.showActionLabels,
                    onHoldChange = { engine.setJump(it) }
                )

                FireDragButton(
                    size = (72 * scale).dp,
                    lookSensitivity = touchCfg.lookSensitivity,
                    showLabel = touchCfg.showActionLabels,
                    onFireChange = { engine.setFire(it) },
                    onDragLook = { dx, dy -> engine.onTouchDrag(dx, dy) }
                )
            }
        }
    }
}

// Multi-touch safe Fire + Aim-Drag button (pins its exact PointerId so left-thumb movement never drops fire!)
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
            .background(if (pressed) GoldSrcColors.RedAlert else Color(0xD9B93B30))
            .border(2.dp, if (pressed) Color.White else GoldSrcColors.Amber.copy(alpha = 0.70f), CircleShape)
            .pointerInput(lookSensitivity) {
                awaitEachGesture {
                    var activePointerId: PointerId? = null
                    while (true) {
                        val event = awaitPointerEvent()
                        if (activePointerId == null) {
                            val down = event.changes.firstOrNull { it.pressed && !it.previousPressed }
                                ?: event.changes.firstOrNull { it.pressed }
                            if (down == null) break
                            activePointerId = down.id
                            pressed = true
                            onFireChange(true)
                            down.consume()
                        } else {
                            val tracked = event.changes.firstOrNull { it.id == activePointerId }
                            if (tracked == null || !tracked.pressed) {
                                pressed = false
                                onFireChange(false)
                                tracked?.consume()
                                break
                            }
                            val d = tracked.position - tracked.previousPosition
                            if (d.x != 0f || d.y != 0f) {
                                onDragLook(d.x * lookSensitivity, d.y * lookSensitivity)
                            }
                            tracked.consume()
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

// Multi-touch safe Hold button (pins its exact PointerId!)
@Composable
private fun HudHoldButton(
    label: String,
    bgColor: Color,
    size: Dp,
    showLabel: Boolean,
    borderColor: Color = GoldSrcColors.Outline,
    onHoldChange: (Boolean) -> Unit
) {
    var pressed by remember { mutableStateOf(false) }

    Box(
        modifier = Modifier
            .size(size)
            .clip(CircleShape)
            .background(if (pressed) GoldSrcColors.Amber else bgColor.copy(alpha = 0.86f))
            .border(1.5.dp, if (pressed) Color.White else borderColor, CircleShape)
            .pointerInput(Unit) {
                awaitEachGesture {
                    var activePointerId: PointerId? = null
                    while (true) {
                        val event = awaitPointerEvent()
                        if (activePointerId == null) {
                            val down = event.changes.firstOrNull { it.pressed && !it.previousPressed }
                                ?: event.changes.firstOrNull { it.pressed }
                            if (down == null) break
                            activePointerId = down.id
                            pressed = true
                            onHoldChange(true)
                            down.consume()
                        } else {
                            val tracked = event.changes.firstOrNull { it.id == activePointerId }
                            if (tracked == null || !tracked.pressed) {
                                pressed = false
                                onHoldChange(false)
                                tracked?.consume()
                                break
                            }
                            tracked.consume()
                        }
                    }
                }
            },
        contentAlignment = Alignment.Center
    ) {
        if (showLabel) {
            Text(
                text = label,
                color = if (pressed) Color(0xFF181104) else GoldSrcColors.TextPrimary,
                fontWeight = FontWeight.Bold,
                fontSize = 11.sp
            )
        }
    }
}

@Composable
private fun HudTapRoundButton(
    label: String,
    active: Boolean,
    size: Dp,
    showLabel: Boolean,
    onClick: () -> Unit
) {
    Surface(
        onClick = onClick,
        color = if (active) GoldSrcColors.Amber.copy(alpha = 0.90f) else GoldSrcColors.SurfaceElevated.copy(alpha = 0.86f),
        border = BorderStroke(1.5.dp, if (active) Color.White else GoldSrcColors.Outline),
        shape = CircleShape,
        modifier = Modifier.size(size)
    ) {
        Box(contentAlignment = Alignment.Center) {
            if (showLabel) {
                Text(
                    text = label,
                    color = if (active) Color(0xFF181104) else GoldSrcColors.TextPrimary,
                    fontWeight = FontWeight.Bold,
                    fontSize = 11.sp
                )
            }
        }
    }
}

@Composable
private fun HudTapChip(
    label: String,
    icon: ImageVector?,
    bgColor: Color,
    darkText: Boolean = false,
    onClick: () -> Unit
) {
    val fg = if (darkText) Color(0xFF181104) else GoldSrcColors.TextPrimary
    Surface(
        onClick = onClick,
        color = bgColor,
        border = if (darkText) null else BorderStroke(1.dp, GoldSrcColors.Outline.copy(alpha = 0.7f)),
        shape = RoundedCornerShape(8.dp)
    ) {
        Row(
            modifier = Modifier.padding(horizontal = 9.dp, vertical = 6.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(4.dp)
        ) {
            if (icon != null) {
                Icon(icon, contentDescription = null, tint = fg, modifier = Modifier.size(14.dp))
            }
            Text(
                text = label,
                color = fg,
                fontWeight = FontWeight.Bold,
                fontSize = 11.sp
            )
        }
    }
}

@Composable
private fun HudHoldChip(
    label: String,
    bgColor: Color,
    onHoldChange: (Boolean) -> Unit
) {
    var pressed by remember { mutableStateOf(false) }
    Box(
        modifier = Modifier
            .clip(RoundedCornerShape(8.dp))
            .background(if (pressed) GoldSrcColors.Amber else bgColor)
            .border(1.dp, GoldSrcColors.Outline.copy(alpha = 0.7f), RoundedCornerShape(8.dp))
            .pointerInput(Unit) {
                awaitEachGesture {
                    var activePointerId: PointerId? = null
                    while (true) {
                        val event = awaitPointerEvent()
                        if (activePointerId == null) {
                            val down = event.changes.firstOrNull { it.pressed && !it.previousPressed }
                                ?: event.changes.firstOrNull { it.pressed }
                            if (down == null) break
                            activePointerId = down.id
                            pressed = true
                            onHoldChange(true)
                            down.consume()
                        } else {
                            val tracked = event.changes.firstOrNull { it.id == activePointerId }
                            if (tracked == null || !tracked.pressed) {
                                pressed = false
                                onHoldChange(false)
                                tracked?.consume()
                                break
                            }
                            tracked.consume()
                        }
                    }
                }
            }
            .padding(horizontal = 9.dp, vertical = 6.dp),
        contentAlignment = Alignment.Center
    ) {
        Text(
            text = label,
            color = if (pressed) Color(0xFF181104) else GoldSrcColors.TextPrimary,
            fontWeight = FontWeight.Bold,
            fontSize = 11.sp
        )
    }
}
