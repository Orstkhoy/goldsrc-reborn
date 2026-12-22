package com.goldsrcreborn.app.data

import android.net.Uri
import android.view.Surface

enum class LauncherTab(val label: String) {
    PLAY("Play"),
    MAPS("Maps"),
    MULTIPLAYER("Network"),
    CONTROLS("Controls"),
    SETTINGS("Options")
}

data class MapEntry(
    val name: String,
    val uri: Uri,
    val friendlyLabel: String
)

data class ModFolderEntry(
    val dirName: String,
    val displayName: String,
    val childrenUri: Uri
)

enum class ScanPhase {
    IDLE,
    SCANNING,
    REGISTERING_ASSETS,
    READY,
    ERROR
}

data class ScanProgress(
    val phase: ScanPhase = ScanPhase.IDLE,
    val message: String = "No game folder selected",
    val progress: Float = 0f,
    val wadCount: Int = 0,
    val textureCount: Int = 0,
    val mapCount: Int = 0,
    val assetCount: Int = 0
)

data class GameOptions(
    val fov: Int = 90,
    val viewmodelFov: Int = 74,
    val sensitivity: Float = 1.0f,
    val invertY: Boolean = false,
    val textureFilter: Int = 1,
    val anisotropy: Int = 4,
    val hdTextures: Boolean = true,
    val detailTextures: Boolean = true,
    val overbright: Float = 1.85f,
    val gamma: Float = 2.2f,
    val brightness: Float = 0.0f,
    val dynamicLights: Boolean = true,
    val rtMode: Int = 0, // 0 = Classic, 1 = Hybrid RT, 2 = Full RT Relight
    val rtShadows: Boolean = true,
    val rtReflections: Boolean = true,
    val rtAo: Boolean = true,
    val rtGi: Boolean = true,
    val rtEmissive: Boolean = true,
    val rtSvgfDenoiser: Boolean = true,
    val rtUpscaleQuality: String = "balanced", // native | quality | balanced | performance
    val gravity: Int = 800,
    val maxSpeed: Int = 320,
    val vsync: Boolean = false,
    val fpsMax: Int = 0,
    val fullbright: Boolean = false,
    val pvs: Boolean = true,
    val skybox: Boolean = true,
    val showPos: Boolean = false,
    val showEngineFps: Boolean = false,
    val netGraph: Int = 0,
    val volume: Float = 0.80f,
    val mp3Volume: Float = 0.80f,
    val roomDsp: Boolean = true,
    val mute: Boolean = false,
    val footsteps: Boolean = true,
    val hudDraw: Boolean = true,
    val hudScale: Float = 0.0f, // 0 = Auto, 1..3 = explicit scale
    val fastSwitch: Boolean = true,
    val crosshair: Boolean = true,
    val crosshairColor: String = "green",
    val crosshairSize: String = "auto",
    val crosshairTranslucent: Boolean = true,
    val dynamicCrosshair: Boolean = true,
    val drawViewmodel: Boolean = true,
    val rightHand: Boolean = true,
    val autoBunnyHop: Boolean = false,
    val playerName: String = "Freeman"
)

data class BotConfig(
    val botQuota: Int = 6,
    val botDifficulty: Int = 1,
    val botDebug: Int = 0
)

data class TouchLayoutConfig(
    val controlScale: Float = 1.0f,
    val controlOpacity: Float = 0.80f,
    val stickDeadzone: Float = 0.10f,
    val lookSensitivity: Float = 1.0f,
    val gyroEnabled: Boolean = false,
    val gyroSensitivity: Float = 1.0f,
    val autoSprint: Boolean = true,
    val crouchHoldMode: Boolean = false,
    val showWeaponStrip: Boolean = true,
    val leftHanded: Boolean = false,
    val showActionLabels: Boolean = true
)

data class LanServerInfo(
    val address: String,
    val name: String,
    val map: String,
    val players: String,
    val mode: String,
    val raw: String
)

data class ConsoleLogEntry(
    val timestamp: String,
    val text: String,
    val isCommand: Boolean = false
)

data class HudTelemetry(
    val fps: Int = 0,
    val speedUps: Int = 0,
    val hasNearbyUsable: Boolean = false,
    val buyMenuOpen: Boolean = false,
    val teamMenuOpen: Boolean = false,
    val engineUiOpen: Boolean = false,
    val rtSupported: Boolean = false,
    val gpuName: String = "Mobile GPU",
    val mpStatus: String = "Offline"
)

interface NativeEngineBridge {
    val isSurfaceReady: Boolean
    fun startEngine(surface: Surface, basePath: String, gameDir: String, width: Int, height: Int): Boolean
    fun resizeEngine(width: Int, height: Int)
    fun stopEngine()
    fun onTouchDrag(dx: Float, dy: Float)
    fun onPointerEvent(action: Int, normX: Float, normY: Float)
    fun onMouseWheel(delta: Int)
    fun handleKeyEvent(keyName: String, down: Boolean)
    fun openOptionsDialog(tab: Int)
    fun selectWeaponSlot(slot: Int)
    fun isEngineUiOpen(): Boolean
    fun isRayTracingSupported(): Boolean
    fun getGpuName(): String
    fun mountArchivePath(path: String, isZip: Boolean)
    fun setMoveInput(forward: Float, strafe: Float)
    fun setJump(pressed: Boolean)
    fun setUse(pressed: Boolean)
    fun setFire(pressed: Boolean)
    fun triggerReload()
    fun cycleWeapon()
    fun setAltFire(pressed: Boolean)
    fun setSprint(enabled: Boolean)
    fun setCrouch(enabled: Boolean)
    fun setNoclip(enabled: Boolean)
    fun setFullbright(enabled: Boolean)
    fun executeCommand(command: String)
    fun refreshMod()
    fun getModTitle(): String
    fun isCounterStrike(): Boolean
    fun setVoicePtt(active: Boolean)
    fun pushVoicePcm(samples: ShortArray)
    fun toggleBuyMenu()
    fun buyMenuNumber(num: Int)
    fun toggleTeamMenu()
    fun teamMenuSelect(opt: Int)
    fun isBuyMenuOpen(): Boolean
    fun isTeamMenuOpen(): Boolean
    fun registerWadBytes(bytes: ByteArray): Int
    fun registerExternalAsset(relPath: String, bytes: ByteArray, isCore: Boolean)
    fun clearRegisteredAssets()
    fun clearMapAssets()
    fun loadBspBytes(bytes: ByteArray, name: String): Boolean
    fun consumeChangelevelRequest(): String
    fun getFps(): Int
    fun getSpeedUps(): Int
    fun hasNearbyUsable(): Boolean
    fun getMpStatus(): String
    fun getLanServers(): String
}
