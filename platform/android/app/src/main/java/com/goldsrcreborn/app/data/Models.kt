package com.goldsrcreborn.app.data

import android.net.Uri
import android.view.Surface

enum class LauncherTab(val label: String) {
    PLAY("Play"),
    MAPS("Maps"),
    MULTIPLAYER("Multiplayer"),
    CONTROLS("Controls"),
    SETTINGS("Settings")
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
    val sensitivity: Float = 1.0f,
    val invertY: Boolean = false,
    val textureFilter: Int = 1,
    val anisotropy: Int = 1,
    val overbright: Float = 1.85f,
    val gravity: Int = 800,
    val maxSpeed: Int = 320,
    val vsync: Boolean = false,
    val fpsMax: Int = 0,
    val fullbright: Boolean = false,
    val pvs: Boolean = true,
    val skybox: Boolean = true,
    val showPos: Boolean = true,
    val volume: Float = 0.80f,
    val mute: Boolean = false,
    val footsteps: Boolean = true,
    val hudDraw: Boolean = true,
    val crosshair: Boolean = true,
    val drawViewmodel: Boolean = true,
    val rightHand: Boolean = true,
    val playerName: String = "Freeman"
)

data class BotConfig(
    val botQuota: Int = 6,
    val botDifficulty: Int = 1,
    val botDebug: Int = 0,
    val botAggression: Float = 0.5f,
    val botTeamwork: Float = 0.6f,
    val customBotNames: String = ""
)

data class TouchLayoutConfig(
    val controlScale: Float = 1.0f,
    val controlOpacity: Float = 0.78f,
    val stickDeadzone: Float = 0.10f,
    val lookSensitivity: Float = 1.0f,
    val gyroEnabled: Boolean = false,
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
    val mpStatus: String = "Offline"
)

interface NativeEngineBridge {
    val isSurfaceReady: Boolean
    fun startEngine(surface: Surface, basePath: String, gameDir: String, width: Int, height: Int): Boolean
    fun resizeEngine(width: Int, height: Int)
    fun stopEngine()
    fun onTouchDrag(dx: Float, dy: Float)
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
