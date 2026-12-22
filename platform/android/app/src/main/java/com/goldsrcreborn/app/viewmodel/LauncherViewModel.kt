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

        appendLog("GoldSrc Reborn Vulkan Launcher initialized.")

        viewModelScope.launch {
            repo.scanProgress.collect { progress ->
                _uiState.update { it.copy(scanProgress = progress) }
            }
        }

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

    fun openInEngineOptions(initialTab: Int = 1) {
        val eng = engine ?: return
        if (!_uiState.value.surfaceReady) {
            showStatus("Load a map first to open in-engine VGUI2 Options")
            return
        }
        setMenuVisible(false)
        eng.openOptionsDialog(initialTab)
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
            val gpu = eng.getGpuName()
            val rtSup = eng.isRayTracingSupported()
            appendLog("Vulkan surface ready (${width}x${height}, GPU=$gpu, RayQuery=${if (rtSup) "Supported" else "Unavailable"}).")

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
                    val engineUi = eng.isEngineUiOpen()
                    val rtSup = eng.isRayTracingSupported()
                    val gpu = eng.getGpuName().ifBlank { "Mobile GPU" }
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
                                engineUiOpen = engineUi,
                                rtSupported = rtSup,
                                gpuName = gpu,
                                mpStatus = mpStatus
                            )
                        )
                    }

                    val nextMap = eng.consumeChangelevelRequest()
                    if (nextMap.isNotEmpty()) {
                        loadMapByName(nextMap)
                    }
                }
                delay(120L)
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

    fun importHdPackUri(uri: Uri) {
        val repo = safRepo ?: return
        viewModelScope.launch {
            showStatus("Importing HD Texture Pack...")
            val res = repo.importHdPackFromUri(uri)
            res.onSuccess { packName ->
                appendLog("Mounted HD Texture Pack: $packName")
                showStatus("Mounted HD Pack: $packName")
            }.onFailure { err ->
                appendLog("HD Pack error: ${err.message}")
                showStatus(err.message ?: "Failed mounting HD Pack")
            }
        }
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
        val safeXhColor = options.crosshairColor.replace("\"", "").trim().ifEmpty { "green" }
        val safeXhSize = options.crosshairSize.replace("\"", "").trim().ifEmpty { "auto" }
        val safeUpQual = options.rtUpscaleQuality.replace("\"", "").trim().ifEmpty { "balanced" }
        val denoiserStr = if (options.rtSvgfDenoiser) "svgf" else "off"

        val cmdBase = String.format(
            Locale.US,
            "gl_vsync %d; fps_max %d; default_fov %d; vm_fov %d; r_texture_filter %d; r_anisotropy %d; r_hd_textures %d; r_detailtextures %d; sensitivity %.2f; m_invert_y %d; r_overbright %.2f; gamma %.2f; brightness %.2f; r_dynamic %d; sv_gravity %d; sv_maxspeed %d; r_fullbright %d; r_pvs %d; r_skybox %d; cl_showpos %d; cl_showfps %d; net_graph %d; name \"%s\"",
            if (options.vsync) 1 else 0,
            options.fpsMax,
            options.fov,
            options.viewmodelFov,
            options.textureFilter,
            options.anisotropy,
            if (options.hdTextures) 1 else 0,
            if (options.detailTextures) 1 else 0,
            options.sensitivity,
            if (options.invertY) 1 else 0,
            options.overbright,
            options.gamma,
            options.brightness,
            if (options.dynamicLights) 1 else 0,
            options.gravity,
            options.maxSpeed,
            if (options.fullbright) 1 else 0,
            if (options.pvs) 1 else 0,
            if (options.skybox) 1 else 0,
            if (options.showPos) 1 else 0,
            if (options.showEngineFps) 1 else 0,
            options.netGraph,
            safeName
        )
        val cmdAudioHud = String.format(
            Locale.US,
            "volume %.2f; MP3Volume %.2f; room_off %d; snd_mute %d; snd_footsteps %d; hud_draw %d; hud_scale %.2f; hud_fastswitch %d; crosshair %d; cl_crosshair_color %s; cl_crosshair_size %s; cl_crosshair_translucent %d; cl_dynamiccrosshair %d; r_drawviewmodel %d; cl_righthand %d; sv_autobunnyhopping %d",
            options.volume,
            options.mp3Volume,
            if (options.roomDsp) 0 else 1,
            if (options.mute) 1 else 0,
            if (options.footsteps) 1 else 0,
            if (options.hudDraw) 1 else 0,
            options.hudScale,
            if (options.fastSwitch) 1 else 0,
            if (options.crosshair) 1 else 0,
            safeXhColor,
            safeXhSize,
            if (options.crosshairTranslucent) 1 else 0,
            if (options.dynamicCrosshair) 1 else 0,
            if (options.drawViewmodel) 1 else 0,
            if (options.rightHand) 1 else 0,
            if (options.autoBunnyHop) 1 else 0
        )
        val cmdRt = String.format(
            Locale.US,
            "r_rt_mode %d; r_rt_shadows %d; r_rt_reflections %d; r_rt_ao %d; r_rt_gi %d; r_rt_emissive %d; r_rt_denoiser %s; r_upscaler auto; r_upscaler_quality %s",
            options.rtMode.coerceIn(0, 2),
            if (options.rtShadows) 1 else 0,
            if (options.rtReflections) 1 else 0,
            if (options.rtAo) 1 else 0,
            if (options.rtGi) 1 else 0,
            if (options.rtEmissive) 1 else 0,
            denoiserStr,
            safeUpQual
        )
        eng.executeCommand(cmdBase)
        eng.executeCommand(cmdAudioHud)
        eng.executeCommand(cmdRt)
    }

    fun updateBotConfig(transform: (BotConfig) -> BotConfig) {
        val updated = transform(_uiState.value.botConfig).let { cfg ->
            cfg.copy(
                botQuota = cfg.botQuota.coerceIn(0, 32),
                botDifficulty = cfg.botDifficulty.coerceIn(0, 3),
                botDebug = cfg.botDebug.coerceIn(0, 3)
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
        appendLog("Applied bot config: bot_quota ${cfg.botQuota}; bot_difficulty ${cfg.botDifficulty}; bot_debug ${cfg.botDebug}")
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

    fun setSprintDirect(active: Boolean) {
        if (_uiState.value.sprint != active) {
            _uiState.update { it.copy(sprint = active) }
        }
        engine?.setSprint(active)
    }

    fun toggleCrouch() {
        val next = !_uiState.value.crouching
        _uiState.update { it.copy(crouching = next) }
        engine?.setCrouch(next)
    }

    fun setCrouchDirect(active: Boolean) {
        if (_uiState.value.crouching != active) {
            _uiState.update { it.copy(crouching = active) }
        }
        engine?.setCrouch(active)
    }

    fun toggleFullbright() {
        val next = !_uiState.value.gameOptions.fullbright
        updateGameOptions { it.copy(fullbright = next) }
        engine?.setFullbright(next)
    }

    fun saveSlot(slotName: String = "quick") {
        val clean = slotName.replace(Regex("[^A-Za-z0-9_-]"), "").ifEmpty { "quick" }
        runConsoleCommand("save $clean")
        showStatus("Saved game ($clean)")
    }

    fun loadSlot(slotName: String = "quick") {
        val clean = slotName.replace(Regex("[^A-Za-z0-9_-]"), "").ifEmpty { "quick" }
        runConsoleCommand("load $clean")
        setMenuVisible(false)
        showStatus("Loaded save ($clean)")
    }

    fun quickSave() = saveSlot("quick")

    fun quickLoad() = loadSlot("quick")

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
            showStatus("Invalid server address or GSR room code")
            return
        }
        runConsoleCommand("connect $addr")
        setMenuVisible(false)
        showStatus("Connecting to $addr...")
    }

    fun generateRoomCode() {
        runConsoleCommand("room_code")
        showStatus("Room code generated (shown in status above & console)")
    }

    fun disconnectMultiplayer() {
        runConsoleCommand("disconnect")
        showStatus("Disconnected from server")
    }

    fun clearStatusMessage() {
        _uiState.update { it.copy(statusMessage = null) }
    }

    private fun showStatus(msg: String) {
        _uiState.update { it.copy(statusMessage = msg) }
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

    companion object {
        fun isValidServerAddress(addr: String): Boolean {
            if (addr.isEmpty() || addr.length > 128) return false
            val joinPrefix = "goldsrc-reborn://join/"
            if (addr.startsWith(joinPrefix, ignoreCase = true)) {
                val codePart = addr.substring(joinPrefix.length)
                return codePart.isNotEmpty() && codePart.all { it.isLetterOrDigit() || it == '-' }
            }
            val validChars = addr.all {
                it.isLetterOrDigit() || it == '.' || it == ':' || it == '-' || it == '[' || it == ']'
            }
            if (!validChars) return false
            if (addr.contains(':') && !addr.startsWith('[')) {
                val portStr = addr.substringAfterLast(':')
                val port = portStr.toIntOrNull() ?: return false
                if (port !in 1..65535) return false
            }
            return true
        }
    }
}
