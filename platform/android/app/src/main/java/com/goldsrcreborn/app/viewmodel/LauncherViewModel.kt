package com.goldsrcreborn.app.viewmodel

import android.app.Application
import android.net.Uri
import android.view.Surface
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.goldsrcreborn.app.data.BotConfig
import com.goldsrcreborn.app.data.ConsoleLogEntry
import com.goldsrcreborn.app.data.GameOptions
import com.goldsrcreborn.app.data.HudTelemetry
import com.goldsrcreborn.app.data.LanServerInfo
import com.goldsrcreborn.app.data.LauncherTab
import com.goldsrcreborn.app.data.MapEntry
import com.goldsrcreborn.app.data.ModFolderEntry
import com.goldsrcreborn.app.data.NativeEngineBridge
import com.goldsrcreborn.app.data.PreferencesRepository
import com.goldsrcreborn.app.data.SafRepository
import com.goldsrcreborn.app.data.ScanPhase
import com.goldsrcreborn.app.data.ScanProgress
import com.goldsrcreborn.app.data.TouchLayoutConfig
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

data class LauncherUiState(
    val selectedTab: LauncherTab = LauncherTab.PLAY,
    val menuOpen: Boolean = true,
    val surfaceReady: Boolean = false,
    val activeMapUri: Uri? = null,
    val activeMapName: String = "",
    val savedValveTreeUri: String? = null,
    val selectedModSubdir: String? = null,
    val currentModTitle: String = "Half-Life",
    val isCounterStrike: Boolean = false,
    val discoveredMods: List<ModFolderEntry> = emptyList(),
    val discoveredMaps: List<MapEntry> = emptyList(),
    val mapSearchQuery: String = "",
    val scanProgress: ScanProgress = ScanProgress(),
    val gameOptions: GameOptions = GameOptions(),
    val botConfig: BotConfig = BotConfig(),
    val touchConfig: TouchLayoutConfig = TouchLayoutConfig(),
    val telemetry: HudTelemetry = HudTelemetry(),
    val lanServers: List<LanServerInfo> = emptyList(),
    val isLanScanning: Boolean = false,
    val directConnectAddress: String = "",
    val voicePttEnabled: Boolean = true,
    val voicePttActive: Boolean = false,
    val hasMicPermission: Boolean = false,
    val noclip: Boolean = false,
    val sprint: Boolean = false,
    val crouching: Boolean = false,
    val consoleLogs: List<ConsoleLogEntry> = emptyList(),
    val statusMessage: String? = null,
    val isLoadingMap: Boolean = false
)

class LauncherViewModel(application: Application) : AndroidViewModel(application) {
    private val prefsRepo = PreferencesRepository(application)
    private var engine: NativeEngineBridge? = null
    private var safRepo: SafRepository? = null

    private var scanJob: Job? = null
    private var mapLoadJob: Job? = null
    private var telemetryJob: Job? = null
    private var lanPollJob: Job? = null
    private var mapReloadNeededOnSurface = false

    private val timeFmt = SimpleDateFormat("HH:mm:ss", Locale.US)

    private val _uiState = MutableStateFlow(
        LauncherUiState(
            savedValveTreeUri = prefsRepo.getSavedValveTreeUri(),
            selectedModSubdir = prefsRepo.getSelectedModSubdir(),
            gameOptions = prefsRepo.loadGameOptions(),
            botConfig = prefsRepo.loadBotConfig(),
            touchConfig = prefsRepo.loadTouchLayoutConfig(),
            voicePttEnabled = prefsRepo.isVoicePttEnabled()
        )
    )
    val uiState: StateFlow<LauncherUiState> = _uiState.asStateFlow()

    fun attachEngine(bridge: NativeEngineBridge, hasMicPerm: Boolean) {
        val firstAttach = (engine == null)
        engine = bridge
        val repo = SafRepository(getApplication(), bridge)
        safRepo = repo
        _uiState.update { it.copy(hasMicPermission = hasMicPerm) }
        if (!firstAttach) {
            return
        }

        _uiState.update { it.copy(hasMicPermission = hasMicPerm) }
        appendLog("GoldSrc Reborn Vulkan Launcher initialized.")

        viewModelScope.launch {
            repo.scanProgress.collect { progress ->
                _uiState.update { it.copy(scanProgress = progress) }
            }
        }

        // Auto-restore persisted SAF game folder
        val savedUriStr = _uiState.value.savedValveTreeUri
        if (!savedUriStr.isNullOrBlank()) {
            try {
                val uri = Uri.parse(savedUriStr)
                val hasPerm = getApplication<Application>().contentResolver.persistedUriPermissions
                    .any { it.uri == uri && it.isReadPermission }
                if (hasPerm) {
                    scanFolder(uri)
                }
            } catch (_: Exception) {
            }
        }
    }

    fun detachEngine(bridge: NativeEngineBridge) {
        if (engine === bridge) {
            engine = null
        }
    }

    fun updateMicPermission(granted: Boolean) {
        _uiState.update { it.copy(hasMicPermission = granted) }
    }

    fun selectTab(tab: LauncherTab) {
        _uiState.update { it.copy(selectedTab = tab) }
    }

    fun setMenuVisible(visible: Boolean) {
        if (visible) {
            engine?.apply {
                setMoveInput(0f, 0f)
                setJump(false)
                setUse(false)
                setFire(false)
                setAltFire(false)
                setVoicePtt(false)
            }
        }
        _uiState.update {
            it.copy(
                menuOpen = visible,
                voicePttActive = if (visible) false else it.voicePttActive
            )
        }
    }

    fun onSurfaceCreated(surface: Surface, basePath: String, width: Int, height: Int) {
        val eng = engine ?: return
        val modDir = _uiState.value.selectedModSubdir ?: "valve"
        val ready = eng.startEngine(surface, basePath, modDir, width.coerceAtLeast(1), height.coerceAtLeast(1))
        _uiState.update { it.copy(surfaceReady = ready) }

        if (ready) {
            applyOptionsToEngine(_uiState.value.gameOptions)
            pushBotConfigToEngine(_uiState.value.botConfig)
            eng.setNoclip(_uiState.value.noclip)
            eng.setCrouch(_uiState.value.crouching)
            eng.setSprint(_uiState.value.sprint)
            appendLog("Vulkan surface ready (${width}x${height}, mod=$modDir).")

            val savedUri = _uiState.value.activeMapUri
            if (mapReloadNeededOnSurface && mapLoadJob?.isActive != true && savedUri != null) {
                mapReloadNeededOnSurface = false
                loadBspUri(savedUri, _uiState.value.activeMapName)
            }
            startTelemetryLoop()
        } else {
            appendLog("Failed to initialize Vulkan surface.")
        }
    }

    fun onSurfaceChanged(width: Int, height: Int) {
        engine?.resizeEngine(width, height)
    }

    fun onSurfaceDestroyed() {
        telemetryJob?.cancel()
        telemetryJob = null
        val eng = engine
        if (eng != null) {
            if (_uiState.value.surfaceReady) {
                eng.setVoicePtt(false)
            }
            eng.setMoveInput(0f, 0f)
            eng.setJump(false)
            eng.setUse(false)
            eng.setFire(false)
            eng.setAltFire(false)
            eng.stopEngine()
        }
        mapReloadNeededOnSurface = (_uiState.value.activeMapUri != null)
        _uiState.update { it.copy(surfaceReady = false, voicePttActive = false) }
    }

    private fun startTelemetryLoop() {
        telemetryJob?.cancel()
        telemetryJob = viewModelScope.launch {
            while (isActive) {
                val eng = engine
                if (eng != null && _uiState.value.surfaceReady) {
                    val nativeTitle = eng.getModTitle().ifBlank { "Half-Life" }
                    val nativeCs = eng.isCounterStrike()
                    val fps = eng.getFps()
                    val speed = eng.getSpeedUps()
                    val usable = eng.hasNearbyUsable()
                    val buyOpen = if (nativeCs) eng.isBuyMenuOpen() else false
                    val teamOpen = if (nativeCs) eng.isTeamMenuOpen() else false
                    val mpStatus = eng.getMpStatus()

                    _uiState.update { state ->
                        state.copy(
                            currentModTitle = nativeTitle,
                            isCounterStrike = nativeCs,
                            telemetry = HudTelemetry(
                                fps = fps,
                                speedUps = speed,
                                hasNearbyUsable = usable,
                                buyMenuOpen = buyOpen,
                                teamMenuOpen = teamOpen,
                                mpStatus = mpStatus
                            )
                        )
                    }

                    val nextMap = eng.consumeChangelevelRequest()
                    if (nextMap.isNotEmpty()) {
                        loadMapByName(nextMap)
                    }
                }
                delay(300L)
            }
        }
    }

    fun onTreeUriPicked(uri: Uri) {
        val uriStr = uri.toString()
        prefsRepo.setSavedValveTreeUri(uriStr)
        prefsRepo.setSelectedModSubdir(null)
        _uiState.update {
            it.copy(
                savedValveTreeUri = uriStr,
                selectedModSubdir = null,
                activeMapUri = null,
                activeMapName = ""
            )
        }
        scanFolder(uri)
    }

    fun rescanGameFolder() {
        val uriStr = _uiState.value.savedValveTreeUri
        if (uriStr.isNullOrBlank()) {
            showStatus("Select your GoldSrc game folder first")
            return
        }
        scanFolder(Uri.parse(uriStr))
    }

    private fun scanFolder(treeUri: Uri) {
        val repo = safRepo ?: return
        scanJob?.cancel()
        scanJob = viewModelScope.launch {
            try {
                appendLog("Scanning SAF folder...")
                val result = repo.scanGameFolderTree(treeUri, _uiState.value.selectedModSubdir)
                if (result.activeModDirName != null) {
                    prefsRepo.setSelectedModSubdir(result.activeModDirName)
                }
                _uiState.update {
                    it.copy(
                        discoveredMaps = result.maps,
                        discoveredMods = result.mods,
                        selectedModSubdir = result.activeModDirName ?: it.selectedModSubdir,
                        currentModTitle = result.modTitle,
                        isCounterStrike = result.isCounterStrike,
                        statusMessage = "${result.modTitle} ready: ${result.maps.size} maps, ${result.wadCount} WADs"
                    )
                }
                appendLog("Indexed ${result.maps.size} maps, ${result.wadCount} WADs (${result.textureCount} textures).")
            } catch (e: Exception) {
                if (e !is kotlinx.coroutines.CancellationException) {
                    appendLog("Scan error: ${e.message}")
                    showStatus("Failed indexing folder: ${e.message}")
                }
            }
        }
    }

    fun selectMod(modDirName: String) {
        val uriStr = _uiState.value.savedValveTreeUri ?: return
        prefsRepo.setSelectedModSubdir(modDirName)
        _uiState.update {
            it.copy(
                selectedModSubdir = modDirName,
                activeMapUri = null,
                activeMapName = ""
            )
        }
        scanFolder(Uri.parse(uriStr))
    }

    fun setMapSearchQuery(query: String) {
        _uiState.update { it.copy(mapSearchQuery = query) }
    }

    fun loadMap(map: MapEntry, onLoaded: (() -> Unit)? = null) {
        loadBspUri(map.uri, map.name, onLoaded)
    }

    fun loadBspUri(uri: Uri, displayName: String? = null, onLoaded: (() -> Unit)? = null) {
        val repo = safRepo ?: return
        mapLoadJob?.cancel()
        mapReloadNeededOnSurface = false
        _uiState.update { it.copy(isLoadingMap = true) }
        mapLoadJob = viewModelScope.launch {
            val result = repo.loadBspFromUri(uri, displayName)
            result.onSuccess { resolvedName ->
                appendLog("Loaded map: $resolvedName")
                _uiState.update {
                    it.copy(
                        activeMapUri = uri,
                        activeMapName = resolvedName,
                        menuOpen = false,
                        isLoadingMap = false
                    )
                }
                onLoaded?.invoke()
            }.onFailure { err ->
                if (err !is kotlinx.coroutines.CancellationException) {
                    appendLog("Failed loading map: ${err.message}")
                    _uiState.update {
                        it.copy(
                            isLoadingMap = false,
                            statusMessage = err.message ?: "Failed loading BSP"
                        )
                    }
                }
            }
        }
    }

    fun loadMapByName(mapName: String) {
        val clean = mapName.lowercase(Locale.US).removePrefix("maps/").removeSuffix(".bsp")
        val targetBsp = "$clean.bsp"
        val match = _uiState.value.discoveredMaps.firstOrNull {
            it.name.equals(targetBsp, ignoreCase = true)
        }
        if (match != null) {
            showStatus("Loading ${match.friendlyLabel}...")
            loadBspUri(match.uri, match.name)
        } else {
            showStatus("Map not found in maps/: $targetBsp")
        }
    }

    fun startNewGame(onNeedFolderPicker: () -> Unit) {
        val maps = _uiState.value.discoveredMaps
        if (maps.isEmpty()) {
            showStatus("Select your GoldSrc game folder first")
            onNeedFolderPicker()
            return
        }
        val preferred = if (_uiState.value.isCounterStrike) {
            listOf("de_dust2.bsp", "de_dust.bsp", "cs_office.bsp", "de_inferno.bsp", "de_nuke.bsp", "cs_italy.bsp", "cs_assault.bsp")
        } else {
            listOf("c0a0.bsp", "c1a0.bsp", "t0a0.bsp")
        }
        val chosen = preferred.firstNotNullOfOrNull { name ->
            maps.firstOrNull { it.name.equals(name, ignoreCase = true) }
        } ?: maps.first()
        loadBspUri(chosen.uri, chosen.name)
    }

    fun startHazardCourse(onNeedFolderPicker: () -> Unit) {
        val maps = _uiState.value.discoveredMaps
        val hazard = maps.firstOrNull { it.name.equals("t0a0.bsp", ignoreCase = true) }
        if (hazard != null) {
            loadBspUri(hazard.uri, hazard.name)
        } else {
            startNewGame(onNeedFolderPicker)
        }
    }

    fun resumeGame() {
        if (_uiState.value.activeMapUri != null) {
            setMenuVisible(false)
        }
    }

    fun updateGameOptions(transform: (GameOptions) -> GameOptions) {
        val updated = transform(_uiState.value.gameOptions)
        prefsRepo.saveGameOptions(updated)
        _uiState.update { it.copy(gameOptions = updated) }
        applyOptionsToEngine(updated)
    }

    private fun applyOptionsToEngine(options: GameOptions) {
        val eng = engine ?: return
        if (!_uiState.value.surfaceReady) return
        val safeName = options.playerName.replace("\"", "").trim().ifEmpty { "Freeman" }
        val cmd = String.format(
            Locale.US,
            "gl_vsync %d; fps_max %d; default_fov %d; r_texture_filter %d; r_anisotropy %d; sensitivity %.2f; m_invert_y %d; r_overbright %.2f; sv_gravity %d; sv_maxspeed %d; r_fullbright %d; r_pvs %d; r_skybox %d; cl_showpos %d; volume %.2f; snd_mute %d; snd_footsteps %d; hud_draw %d; crosshair %d; r_drawviewmodel %d; cl_righthand %d; name \"%s\"",
            if (options.vsync) 1 else 0,
            options.fpsMax,
            options.fov,
            options.textureFilter,
            options.anisotropy,
            options.sensitivity,
            if (options.invertY) 1 else 0,
            options.overbright,
            options.gravity,
            options.maxSpeed,
            if (options.fullbright) 1 else 0,
            if (options.pvs) 1 else 0,
            if (options.skybox) 1 else 0,
            if (options.showPos) 1 else 0,
            options.volume,
            if (options.mute) 1 else 0,
            if (options.footsteps) 1 else 0,
            if (options.hudDraw) 1 else 0,
            if (options.crosshair) 1 else 0,
            if (options.drawViewmodel) 1 else 0,
            if (options.rightHand) 1 else 0,
            safeName
        )
        eng.executeCommand(cmd)
    }

    fun updateBotConfig(transform: (BotConfig) -> BotConfig) {
        val updated = transform(_uiState.value.botConfig).let { cfg ->
            cfg.copy(
                botQuota = cfg.botQuota.coerceIn(0, 32),
                botDifficulty = cfg.botDifficulty.coerceIn(0, 3),
                botDebug = cfg.botDebug.coerceIn(0, 3),
                botAggression = cfg.botAggression.coerceIn(0f, 1f),
                botTeamwork = cfg.botTeamwork.coerceIn(0f, 1f)
            )
        }
        prefsRepo.saveBotConfig(updated)
        _uiState.update { it.copy(botConfig = updated) }
    }

    fun applyBotConfigToEngine() {
        val cfg = _uiState.value.botConfig
        if (engine == null || !_uiState.value.surfaceReady) {
            showStatus("Start a map first to apply bot settings")
            return
        }
        pushBotConfigToEngine(cfg)
        appendLog(
            String.format(
                Locale.US,
                "Applied bot config: bot_quota %d; bot_difficulty %d; bot_debug %d (aggression=%.2f, teamwork=%.2f)",
                cfg.botQuota,
                cfg.botDifficulty,
                cfg.botDebug,
                cfg.botAggression,
                cfg.botTeamwork
            )
        )
        showStatus("Bot settings applied (${cfg.botQuota} bots)")
    }

    private fun pushBotConfigToEngine(cfg: BotConfig) {
        val eng = engine ?: return
        if (!_uiState.value.surfaceReady) return
        val cmd = String.format(
            Locale.US,
            "bot_quota %d; bot_difficulty %d; bot_debug %d",
            cfg.botQuota,
            cfg.botDifficulty,
            cfg.botDebug
        )
        eng.executeCommand(cmd)
    }

    fun updateTouchConfig(transform: (TouchLayoutConfig) -> TouchLayoutConfig) {
        val updated = transform(_uiState.value.touchConfig)
        prefsRepo.saveTouchLayoutConfig(updated)
        _uiState.update { it.copy(touchConfig = updated) }
    }

    fun setVoicePttEnabled(enabled: Boolean) {
        prefsRepo.setVoicePttEnabled(enabled)
        _uiState.update { it.copy(voicePttEnabled = enabled) }
    }

    fun setVoicePttActive(active: Boolean) {
        _uiState.update { it.copy(voicePttActive = active) }
        engine?.setVoicePtt(active)
    }

    fun toggleNoclip() {
        val next = !_uiState.value.noclip
        _uiState.update { it.copy(noclip = next) }
        engine?.setNoclip(next)
    }

    fun toggleSprint() {
        val next = !_uiState.value.sprint
        _uiState.update { it.copy(sprint = next) }
        engine?.setSprint(next)
    }

    fun toggleCrouch() {
        val next = !_uiState.value.crouching
        _uiState.update { it.copy(crouching = next) }
        engine?.setCrouch(next)
    }

    fun toggleFullbright() {
        val next = !_uiState.value.gameOptions.fullbright
        updateGameOptions { it.copy(fullbright = next) }
        engine?.setFullbright(next)
    }

    fun quickSave() {
        runConsoleCommand("save quick")
        showStatus("Quick saved")
    }

    fun quickLoad() {
        runConsoleCommand("load quick")
        showStatus("Quick loaded")
    }

    fun runConsoleCommand(command: String) {
        val trimmed = command.trim()
        if (trimmed.isEmpty()) return
        appendLog("> $trimmed", isCommand = true)
        engine?.executeCommand(trimmed)
    }

    fun updateDirectConnectAddress(addr: String) {
        _uiState.update { it.copy(directConnectAddress = addr) }
    }

    fun hostLanMatch(onNeedFolderPicker: () -> Unit) {
        val eng = engine ?: return
        if (_uiState.value.activeMapUri == null && _uiState.value.discoveredMaps.isNotEmpty()) {
            val first = _uiState.value.discoveredMaps.first()
            loadBspUri(first.uri, first.name) {
                eng.executeCommand("host 27015")
                appendLog("Hosted LAN match on UDP 27015 (${first.name}).")
                showStatus("Hosting LAN server on UDP 27015")
            }
        } else if (_uiState.value.activeMapUri != null) {
            eng.executeCommand("host 27015")
            appendLog("Hosted LAN match on UDP 27015.")
            showStatus("Hosting LAN server on UDP 27015")
        } else {
            showStatus("Select your GoldSrc game folder first")
            onNeedFolderPicker()
        }
    }

    fun scanLanServers() {
        val eng = engine ?: return
        if (!_uiState.value.surfaceReady) {
            showStatus("Engine surface not ready")
            return
        }
        eng.executeCommand("lan_scan")
        _uiState.update { it.copy(isLanScanning = true) }
        appendLog("Scanning LAN for servers on UDP 27015...")

        lanPollJob?.cancel()
        lanPollJob = viewModelScope.launch {
            delay(850L)
            val raw = eng.getLanServers()
            val parsed = raw.split('\n')
                .filter { it.isNotBlank() }
                .map { row ->
                    val p = row.split('|')
                    if (p.size >= 5) {
                        LanServerInfo(
                            address = p[0].trim(),
                            name = p[1].trim(),
                            map = p[2].trim(),
                            players = p[3].trim(),
                            mode = p[4].trim(),
                            raw = row
                        )
                    } else {
                        LanServerInfo(
                            address = row.substringBefore('|').trim(),
                            name = row,
                            map = "",
                            players = "",
                            mode = "",
                            raw = row
                        )
                    }
                }
            _uiState.update {
                it.copy(
                    lanServers = parsed,
                    isLanScanning = false
                )
            }
            appendLog("LAN scan complete: ${parsed.size} server(s) found.")
        }
    }

    fun connectToServer(address: String) {
        val addr = address.trim()
        if (!isValidServerAddress(addr)) {
            showStatus("Invalid server address (use host or host:port)")
            return
        }
        runConsoleCommand("connect $addr")
        showStatus("Connecting to $addr...")
        if (_uiState.value.activeMapUri != null) {
            setMenuVisible(false)
        }
    }

    fun disconnectMultiplayer() {
        runConsoleCommand("disconnect")
        showStatus("Disconnected")
    }

    fun sendChatMessage(message: String) {
        val clean = message
            .replace(';', ' ')
            .replace('\r', ' ')
            .replace('\n', ' ')
            .trim()
        if (clean.isNotEmpty()) {
            runConsoleCommand("say $clean")
        }
    }

    fun showStatus(msg: String) {
        _uiState.update { it.copy(statusMessage = msg) }
    }

    fun clearStatusMessage() {
        _uiState.update { it.copy(statusMessage = null) }
    }

    private fun appendLog(text: String, isCommand: Boolean = false) {
        val entry = ConsoleLogEntry(
            timestamp = timeFmt.format(Date()),
            text = text,
            isCommand = isCommand
        )
        _uiState.update { state ->
            val updated = (state.consoleLogs + entry).takeLast(120)
            state.copy(consoleLogs = updated)
        }
    }

    fun isScanBusy(): Boolean {
        val phase = _uiState.value.scanProgress.phase
        return phase == ScanPhase.SCANNING || phase == ScanPhase.REGISTERING_ASSETS
    }

    companion object {
        fun isValidServerAddress(addr: String): Boolean {
            if (addr.isEmpty() || addr.length > 260) return false
            if (addr.any { it.isWhitespace() || it == ';' || it == '"' || it == '\'' || it == '|' }) return false
            val colonIdx = addr.lastIndexOf(':')
            val host: String
            if (colonIdx >= 0) {
                host = addr.substring(0, colonIdx)
                val portStr = addr.substring(colonIdx + 1)
                val port = portStr.toIntOrNull() ?: return false
                if (port < 1 || port > 65535) return false
            } else {
                host = addr
            }
            if (host.isEmpty() || host.length > 253 || host.startsWith('.') || host.endsWith('.')) return false
            return host.all { it.isLetterOrDigit() || it == '.' || it == '-' }
        }
    }
}
