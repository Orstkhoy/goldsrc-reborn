package com.goldsrcreborn.app

import android.Manifest
import android.content.Intent
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.Surface
import android.view.WindowManager
import android.widget.Toast
import androidx.activity.ComponentActivity
import androidx.activity.compose.BackHandler
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.activity.viewModels
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import androidx.lifecycle.lifecycleScope
import com.goldsrcreborn.app.audio.VoiceCaptureManager
import com.goldsrcreborn.app.data.NativeEngineBridge
import com.goldsrcreborn.app.input.GamepadHandler
import com.goldsrcreborn.app.input.GyroAimManager
import com.goldsrcreborn.app.ui.ingame.GameHostScreen
import com.goldsrcreborn.app.ui.launcher.LauncherHub
import com.goldsrcreborn.app.ui.theme.GoldSrcTheme
import com.goldsrcreborn.app.viewmodel.LauncherViewModel
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

class MainActivity : ComponentActivity(), NativeEngineBridge {

    private val viewModel: LauncherViewModel by viewModels()
    private lateinit var voiceManager: VoiceCaptureManager
    private lateinit var gamepadHandler: GamepadHandler
    private lateinit var gyroManager: GyroAimManager

    @Volatile
    private var surfaceReadyFlag = false

    override val isSurfaceReady: Boolean
        get() = surfaceReadyFlag

    private val folderPickerLauncher = registerForActivityResult(
        ActivityResultContracts.OpenDocumentTree()
    ) { uri: Uri? ->
        if (uri != null) {
            try {
                contentResolver.takePersistableUriPermission(
                    uri,
                    Intent.FLAG_GRANT_READ_URI_PERMISSION
                )
            } catch (_: Exception) {
            }
            viewModel.onTreeUriPicked(uri)
        }
    }

    private val bspPickerLauncher = registerForActivityResult(
        ActivityResultContracts.OpenDocument()
    ) { uri: Uri? ->
        if (uri != null) {
            try {
                contentResolver.takePersistableUriPermission(
                    uri,
                    Intent.FLAG_GRANT_READ_URI_PERMISSION
                )
            } catch (_: Exception) {
            }
            viewModel.loadBspUri(uri)
        }
    }

    private val hdPackPickerLauncher = registerForActivityResult(
        ActivityResultContracts.OpenDocument()
    ) { uri: Uri? ->
        if (uri != null) {
            viewModel.importHdPackUri(uri)
        }
    }

    private val micPermissionLauncher = registerForActivityResult(
        ActivityResultContracts.RequestPermission()
    ) { granted ->
        viewModel.updateMicPermission(granted)
        if (!granted) {
            Toast.makeText(this, "Microphone permission denied", Toast.LENGTH_SHORT).show()
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        enableImmersiveMode()

        voiceManager = VoiceCaptureManager(this, this)
        gamepadHandler = GamepadHandler(
            engine = this,
            onToggleMenu = {
                val state = viewModel.uiState.value
                if (state.activeMapUri != null) {
                    if (state.telemetry.engineUiOpen) {
                        handleKeyEvent("ESCAPE", true)
                        handleKeyEvent("ESCAPE", false)
                    } else {
                        viewModel.setMenuVisible(!state.menuOpen)
                    }
                }
            },
            onToggleCrouch = { viewModel.toggleCrouch() },
            onToggleSprint = { viewModel.toggleSprint() }
        )
        gyroManager = GyroAimManager(
            context = this,
            rotationProvider = { GyroAimManager.currentDisplayRotation(this) },
            onAimDelta = { dx, dy ->
                val st = viewModel.uiState.value
                if (surfaceReadyFlag && !st.menuOpen && !st.telemetry.engineUiOpen) {
                    onTouchDrag(dx, dy)
                }
            }
        )

        viewModel.attachEngine(this, voiceManager.hasRecordPermission())

        // Continuous right-stick look loop for gamepads
        lifecycleScope.launch {
            while (isActive) {
                val state = viewModel.uiState.value
                if (surfaceReadyFlag && !state.menuOpen && !state.telemetry.engineUiOpen) {
                    val rx = gamepadHandler.rightStickX
                    val ry = gamepadHandler.rightStickY
                    if (rx != 0f || ry != 0f) {
                        val mult = 14f * state.gameOptions.sensitivity
                        onTouchDrag(rx * mult, ry * mult)
                    }
                }
                delay(16L)
            }
        }

        setContent {
            val state by viewModel.uiState.collectAsState()

            LaunchedEffect(state.touchConfig.gyroEnabled, state.touchConfig.gyroSensitivity, state.menuOpen) {
                gyroManager.sensitivity = state.touchConfig.gyroSensitivity
                gyroManager.enabled = state.touchConfig.gyroEnabled && !state.menuOpen
            }

            LaunchedEffect(state.statusMessage) {
                val msg = state.statusMessage
                if (msg != null) {
                    Toast.makeText(this@MainActivity, msg, Toast.LENGTH_SHORT).show()
                    viewModel.clearStatusMessage()
                }
            }

            BackHandler(enabled = state.activeMapUri != null) {
                if (!state.menuOpen && state.telemetry.engineUiOpen) {
                    handleKeyEvent("ESCAPE", true)
                    handleKeyEvent("ESCAPE", false)
                } else {
                    viewModel.setMenuVisible(!state.menuOpen)
                }
            }

            GoldSrcTheme {
                val baseDir = getExternalFilesDir(null)?.absolutePath ?: filesDir.absolutePath
                GameHostScreen(
                    state = state,
                    engine = this@MainActivity,
                    onSurfaceCreated = { surface, width, height ->
                        viewModel.onSurfaceCreated(surface, baseDir, width, height)
                    },
                    onSurfaceChanged = { width, height ->
                        viewModel.onSurfaceChanged(width, height)
                    },
                    onSurfaceDestroyed = {
                        voiceManager.stop()
                        viewModel.onSurfaceDestroyed()
                    },
                    onOpenMenu = {
                        voiceManager.stop()
                        viewModel.setMenuVisible(true)
                    },
                    onOpenInEngineOptions = { viewModel.openInEngineOptions(1) },
                    onToggleNoclip = { viewModel.toggleNoclip() },
                    onToggleSprint = { viewModel.toggleSprint() },
                    onSetSprintDirect = { viewModel.setSprintDirect(it) },
                    onToggleCrouch = { viewModel.toggleCrouch() },
                    onSetCrouchDirect = { viewModel.setCrouchDirect(it) },
                    onToggleFullbright = { viewModel.toggleFullbright() },
                    onQuickSave = { viewModel.quickSave() },
                    onQuickLoad = { viewModel.quickLoad() },
                    onVoicePttPress = { active -> handleVoicePtt(active) },
                    onRunConsoleCommand = { cmd -> viewModel.runConsoleCommand(cmd) },
                    launcherOverlay = {
                        LauncherHub(
                            state = state,
                            gyroHardwareAvailable = gyroManager.isHardwareAvailable,
                            onSelectTab = viewModel::selectTab,
                            onPickGameFolder = { folderPickerLauncher.launch(null) },
                            onPickBspFile = { bspPickerLauncher.launch(arrayOf("*/*")) },
                            onPickHdPack = { hdPackPickerLauncher.launch(arrayOf("application/zip", "*/*")) },
                            onRescanFolder = viewModel::rescanGameFolder,
                            onSelectMod = viewModel::selectMod,
                            onResumeGame = viewModel::resumeGame,
                            onNewGame = {
                                viewModel.startNewGame { folderPickerLauncher.launch(null) }
                            },
                            onHazardCourse = {
                                viewModel.startHazardCourse { folderPickerLauncher.launch(null) }
                            },
                            onOpenInEngineOptions = { viewModel.openInEngineOptions(1) },
                            onLoadMap = { map -> viewModel.loadMap(map) },
                            onMapSearchChange = viewModel::setMapSearchQuery,
                            onScanLan = viewModel::scanLanServers,
                            onHostMatch = {
                                viewModel.hostLanMatch { folderPickerLauncher.launch(null) }
                            },
                            onDirectConnectChange = viewModel::updateDirectConnectAddress,
                            onDirectConnect = viewModel::connectToServer,
                            onDisconnectMp = viewModel::disconnectMultiplayer,
                            onPlayerNameChange = { name ->
                                viewModel.updateGameOptions { it.copy(playerName = name) }
                            },
                            onToggleVoicePttPermission = { enabled ->
                                viewModel.setVoicePttEnabled(enabled)
                                if (enabled && !voiceManager.hasRecordPermission()) {
                                    micPermissionLauncher.launch(Manifest.permission.RECORD_AUDIO)
                                }
                            },
                            onUpdateTouchConfig = viewModel::updateTouchConfig,
                            onUpdateGameOptions = viewModel::updateGameOptions,
                            onToggleNoclip = viewModel::toggleNoclip,
                            onToggleFullbright = viewModel::toggleFullbright,
                            onSaveSlot = viewModel::saveSlot,
                            onLoadSlot = viewModel::loadSlot,
                            onRunConsoleCommand = viewModel::runConsoleCommand
                        )
                    }
                )
            }
        }
    }

    private fun handleVoicePtt(active: Boolean) {
        if (active) {
            if (!voiceManager.hasRecordPermission()) {
                micPermissionLauncher.launch(Manifest.permission.RECORD_AUDIO)
                return
            }
            if (voiceManager.start()) {
                viewModel.setVoicePttActive(true)
            }
        } else {
            voiceManager.stop()
            viewModel.setVoicePttActive(false)
        }
    }

    override fun dispatchKeyEvent(event: KeyEvent): Boolean {
        if (!viewModel.uiState.value.menuOpen && gamepadHandler.handleKeyEvent(event)) {
            return true
        }
        return super.dispatchKeyEvent(event)
    }

    override fun dispatchGenericMotionEvent(event: MotionEvent): Boolean {
        if (!viewModel.uiState.value.menuOpen &&
            gamepadHandler.handleGenericMotionEvent(
                event,
                deadzone = viewModel.uiState.value.touchConfig.stickDeadzone
            )
        ) {
            return true
        }
        return super.dispatchGenericMotionEvent(event)
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) enableImmersiveMode()
    }

    override fun onResume() {
        super.onResume()
        enableImmersiveMode()
        gyroManager.onResume()
    }

    override fun onPause() {
        gyroManager.onPause()
        voiceManager.stop()
        if (surfaceReadyFlag) {
            nativeSetVoicePtt(false)
        }
        viewModel.setVoicePttActive(false)
        super.onPause()
    }

    override fun onDestroy() {
        gyroManager.onPause()
        voiceManager.stop()
        gamepadHandler.reset()
        viewModel.detachEngine(this)
        super.onDestroy()
    }

    private fun enableImmersiveMode() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            val lp = window.attributes
            if (lp.layoutInDisplayCutoutMode != WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES) {
                lp.layoutInDisplayCutoutMode =
                    WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES
                window.attributes = lp
            }
        }
        WindowCompat.setDecorFitsSystemWindows(window, false)
        val controller = WindowInsetsControllerCompat(window, window.decorView)
        controller.hide(WindowInsetsCompat.Type.systemBars())
        controller.systemBarsBehavior =
            WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
    }

    // --- NativeEngineBridge delegation ---
    override fun startEngine(
        surface: Surface,
        basePath: String,
        gameDir: String,
        width: Int,
        height: Int
    ): Boolean {
        val ok = nativeStart(surface, basePath, gameDir, width, height)
        surfaceReadyFlag = ok
        return ok
    }

    override fun resizeEngine(width: Int, height: Int) {
        nativeResize(width, height)
    }

    override fun stopEngine() {
        surfaceReadyFlag = false
        nativeStop()
    }

    override fun onTouchDrag(dx: Float, dy: Float) {
        if (surfaceReadyFlag) nativeOnTouchDrag(dx, dy)
    }

    override fun onPointerEvent(action: Int, normX: Float, normY: Float) {
        if (surfaceReadyFlag) nativeOnPointerEvent(action, normX, normY)
    }

    override fun onMouseWheel(delta: Int) {
        if (surfaceReadyFlag) nativeOnMouseWheel(delta)
    }

    override fun handleKeyEvent(keyName: String, down: Boolean) {
        if (surfaceReadyFlag) nativeHandleKeyEvent(keyName, down)
    }

    override fun openOptionsDialog(tab: Int) {
        if (surfaceReadyFlag) nativeOpenOptionsDialog(tab)
    }

    override fun selectWeaponSlot(slot: Int) {
        if (surfaceReadyFlag) nativeSelectWeaponSlot(slot)
    }

    override fun isEngineUiOpen(): Boolean =
        if (surfaceReadyFlag) nativeIsEngineUiOpen() else false

    override fun isRayTracingSupported(): Boolean =
        if (surfaceReadyFlag) nativeIsRayTracingSupported() else false

    override fun getGpuName(): String =
        if (surfaceReadyFlag) nativeGetGpuName() else "Mobile GPU"

    override fun mountArchivePath(path: String, isZip: Boolean) =
        nativeMountArchivePath(path, isZip)

    override fun setMoveInput(forward: Float, strafe: Float) {
        if (surfaceReadyFlag) nativeSetMoveInput(forward, strafe)
    }

    override fun setJump(pressed: Boolean) {
        if (surfaceReadyFlag) nativeSetJump(pressed)
    }

    override fun setUse(pressed: Boolean) {
        if (surfaceReadyFlag) nativeSetUse(pressed)
    }

    override fun setFire(pressed: Boolean) {
        if (surfaceReadyFlag) nativeSetFire(pressed)
    }

    override fun triggerReload() {
        if (surfaceReadyFlag) nativeTriggerReload()
    }

    override fun cycleWeapon() {
        if (surfaceReadyFlag) nativeCycleWeapon()
    }

    override fun setAltFire(pressed: Boolean) {
        if (surfaceReadyFlag) nativeSetAltFire(pressed)
    }

    override fun setSprint(enabled: Boolean) {
        if (surfaceReadyFlag) nativeSetSprint(enabled)
    }

    override fun setCrouch(enabled: Boolean) {
        if (surfaceReadyFlag) nativeSetCrouch(enabled)
    }

    override fun setNoclip(enabled: Boolean) {
        if (surfaceReadyFlag) nativeSetNoclip(enabled)
    }

    override fun setFullbright(enabled: Boolean) {
        if (surfaceReadyFlag) nativeSetFullbright(enabled)
    }

    override fun executeCommand(command: String) {
        if (surfaceReadyFlag) nativeExecuteCommand(command)
    }

    override fun refreshMod() = nativeRefreshMod()
    override fun getModTitle(): String = nativeGetModTitle()
    override fun isCounterStrike(): Boolean = nativeIsCounterStrike()
    override fun setVoicePtt(active: Boolean) {
        if (surfaceReadyFlag) nativeSetVoicePtt(active)
    }

    override fun pushVoicePcm(samples: ShortArray) {
        if (surfaceReadyFlag) nativePushVoicePcm(samples)
    }

    override fun toggleBuyMenu() {
        if (surfaceReadyFlag) nativeToggleBuyMenu()
    }

    override fun buyMenuNumber(num: Int) {
        if (surfaceReadyFlag) nativeBuyMenuNumber(num)
    }

    override fun toggleTeamMenu() {
        if (surfaceReadyFlag) nativeToggleTeamMenu()
    }

    override fun teamMenuSelect(opt: Int) {
        if (surfaceReadyFlag) nativeTeamMenuSelect(opt)
    }

    override fun isBuyMenuOpen(): Boolean = if (surfaceReadyFlag) nativeIsBuyMenuOpen() else false
    override fun isTeamMenuOpen(): Boolean = if (surfaceReadyFlag) nativeIsTeamMenuOpen() else false
    override fun registerWadBytes(bytes: ByteArray): Int = nativeRegisterWadBytes(bytes)
    override fun registerExternalAsset(relPath: String, bytes: ByteArray, isCore: Boolean) =
        nativeRegisterExternalAsset(relPath, bytes, isCore)

    override fun clearRegisteredAssets() = nativeClearRegisteredAssets()
    override fun clearMapAssets() = nativeClearMapAssets()
    override fun loadBspBytes(bytes: ByteArray, name: String): Boolean = nativeLoadBspBytes(bytes, name)
    override fun consumeChangelevelRequest(): String = nativeConsumeChangelevelRequest()
    override fun getFps(): Int = if (surfaceReadyFlag) nativeGetFps() else 0
    override fun getSpeedUps(): Int = if (surfaceReadyFlag) nativeGetSpeedUps() else 0
    override fun hasNearbyUsable(): Boolean = if (surfaceReadyFlag) nativeHasNearbyUsable() else false
    override fun getMpStatus(): String = if (surfaceReadyFlag) nativeGetMpStatus() else "Offline"
    override fun getLanServers(): String = if (surfaceReadyFlag) nativeGetLanServers() else ""

    // --- Exact 47 JNI External Declarations matching android_main.cpp ---
    private external fun nativeStart(surface: Surface, basePath: String, gameDir: String, width: Int, height: Int): Boolean
    private external fun nativeResize(width: Int, height: Int)
    private external fun nativeOnTouchDrag(dx: Float, dy: Float)
    private external fun nativeOnPointerEvent(action: Int, normX: Float, normY: Float)
    private external fun nativeOnMouseWheel(delta: Int)
    private external fun nativeHandleKeyEvent(keyName: String, down: Boolean)
    private external fun nativeOpenOptionsDialog(tab: Int)
    private external fun nativeSelectWeaponSlot(slot: Int)
    private external fun nativeIsEngineUiOpen(): Boolean
    private external fun nativeIsRayTracingSupported(): Boolean
    private external fun nativeGetGpuName(): String
    private external fun nativeMountArchivePath(path: String, isZip: Boolean)
    private external fun nativeSetMoveInput(forward: Float, strafe: Float)
    private external fun nativeSetJump(pressed: Boolean)
    private external fun nativeSetUse(pressed: Boolean)
    private external fun nativeSetFire(pressed: Boolean)
    private external fun nativeTriggerReload()
    private external fun nativeCycleWeapon()
    private external fun nativeSetAltFire(pressed: Boolean)
    private external fun nativeSetSprint(enabled: Boolean)
    private external fun nativeSetCrouch(enabled: Boolean)
    private external fun nativeSetNoclip(enabled: Boolean)
    private external fun nativeSetFullbright(enabled: Boolean)
    private external fun nativeExecuteCommand(command: String)
    private external fun nativeRefreshMod()
    private external fun nativeGetModTitle(): String
    private external fun nativeIsCounterStrike(): Boolean
    private external fun nativeSetVoicePtt(active: Boolean)
    private external fun nativePushVoicePcm(samples: ShortArray)
    private external fun nativeToggleBuyMenu()
    private external fun nativeBuyMenuNumber(num: Int)
    private external fun nativeToggleTeamMenu()
    private external fun nativeTeamMenuSelect(opt: Int)
    private external fun nativeIsBuyMenuOpen(): Boolean
    private external fun nativeIsTeamMenuOpen(): Boolean
    private external fun nativeRegisterWadBytes(bytes: ByteArray): Int
    private external fun nativeRegisterExternalAsset(relPath: String, bytes: ByteArray, isCore: Boolean)
    private external fun nativeClearRegisteredAssets()
    private external fun nativeClearMapAssets()
    private external fun nativeLoadBspBytes(bytes: ByteArray, name: String): Boolean
    private external fun nativeConsumeChangelevelRequest(): String
    private external fun nativeGetFps(): Int
    private external fun nativeGetSpeedUps(): Int
    private external fun nativeHasNearbyUsable(): Boolean
    private external fun nativeGetMpStatus(): String
    private external fun nativeGetLanServers(): String
    private external fun nativeStop()

    companion object {
        init {
            System.loadLibrary("goldsrc_reborn_android")
        }
    }
}
