package com.goldsrcreborn.app.ui.launcher

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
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
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.Clear
import androidx.compose.material.icons.rounded.Close
import androidx.compose.material.icons.rounded.Dns
import androidx.compose.material.icons.rounded.FolderOpen
import androidx.compose.material.icons.rounded.FolderZip
import androidx.compose.material.icons.rounded.Map
import androidx.compose.material.icons.rounded.Mic
import androidx.compose.material.icons.rounded.MicOff
import androidx.compose.material.icons.rounded.PlayArrow
import androidx.compose.material.icons.rounded.Refresh
import androidx.compose.material.icons.rounded.Search
import androidx.compose.material.icons.rounded.Settings
import androidx.compose.material.icons.rounded.SportsEsports
import androidx.compose.material.icons.rounded.Wifi
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.FilterChip
import androidx.compose.material3.FilterChipDefaults
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.NavigationRail
import androidx.compose.material3.NavigationRailItem
import androidx.compose.material3.NavigationRailItemDefaults
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalClipboardManager
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.viewmodel.compose.viewModel
import com.goldsrcreborn.app.data.BotConfig
import com.goldsrcreborn.app.data.GameOptions
import com.goldsrcreborn.app.data.LauncherTab
import com.goldsrcreborn.app.data.MapEntry
import com.goldsrcreborn.app.data.ScanPhase
import com.goldsrcreborn.app.data.TouchLayoutConfig
import com.goldsrcreborn.app.ui.theme.GoldSrcColors
import com.goldsrcreborn.app.viewmodel.LauncherUiState
import com.goldsrcreborn.app.viewmodel.LauncherViewModel

@Composable
fun LauncherHub(
    state: LauncherUiState,
    gyroHardwareAvailable: Boolean,
    onSelectTab: (LauncherTab) -> Unit,
    onPickGameFolder: () -> Unit,
    onPickBspFile: () -> Unit,
    onPickHdPack: () -> Unit,
    onRescanFolder: () -> Unit,
    onSelectMod: (String) -> Unit,
    onResumeGame: () -> Unit,
    onNewGame: () -> Unit,
    onHazardCourse: () -> Unit,
    onOpenInEngineOptions: () -> Unit,
    onLoadMap: (MapEntry) -> Unit,
    onMapSearchChange: (String) -> Unit,
    onScanLan: () -> Unit,
    onHostMatch: () -> Unit,
    onDirectConnectChange: (String) -> Unit,
    onDirectConnect: (String) -> Unit,
    onDisconnectMp: () -> Unit,
    onPlayerNameChange: (String) -> Unit,
    onToggleVoicePttPermission: (Boolean) -> Unit,
    onUpdateTouchConfig: ((TouchLayoutConfig) -> TouchLayoutConfig) -> Unit,
    onUpdateGameOptions: ((GameOptions) -> GameOptions) -> Unit,
    onToggleNoclip: () -> Unit,
    onToggleFullbright: () -> Unit,
    onSaveSlot: (String) -> Unit,
    onLoadSlot: (String) -> Unit,
    onRunConsoleCommand: (String) -> Unit,
    onUpdateBotConfig: (((BotConfig) -> BotConfig) -> Unit)? = null,
    onApplyBotConfig: (() -> Unit)? = null,
    onGenerateRoomCode: (() -> Unit)? = null,
    modifier: Modifier = Modifier
) {
    val launcherViewModel: LauncherViewModel = viewModel()
    val effectiveUpdateBotConfig = onUpdateBotConfig ?: launcherViewModel::updateBotConfig
    val effectiveApplyBotConfig = onApplyBotConfig ?: launcherViewModel::applyBotConfigToEngine
    val effectiveGenerateRoomCode = onGenerateRoomCode ?: launcherViewModel::generateRoomCode
    val cutoutPadding = WindowInsets.displayCutout.asPaddingValues()

    Surface(
        modifier = modifier.fillMaxSize(),
        color = GoldSrcColors.Background.copy(alpha = if (state.activeMapUri != null) 0.88f else 0.98f)
    ) {
        Row(
            modifier = Modifier
                .fillMaxSize()
                .padding(cutoutPadding)
        ) {
            LauncherNavigationRail(
                selectedTab = state.selectedTab,
                hasActiveMap = state.activeMapUri != null,
                onSelectTab = onSelectTab,
                onResumeGame = onResumeGame
            )

            Box(
                modifier = Modifier
                    .fillMaxHeight()
                    .weight(1f)
                    .padding(horizontal = 18.dp, vertical = 12.dp)
            ) {
                when (state.selectedTab) {
                    LauncherTab.PLAY -> PlayTab(
                        state = state,
                        onPickGameFolder = onPickGameFolder,
                        onPickBspFile = onPickBspFile,
                        onPickHdPack = onPickHdPack,
                        onRescanFolder = onRescanFolder,
                        onSelectMod = onSelectMod,
                        onResumeGame = onResumeGame,
                        onNewGame = onNewGame,
                        onHazardCourse = onHazardCourse,
                        onOpenInEngineOptions = onOpenInEngineOptions
                    )
                    LauncherTab.MAPS -> MapsTab(
                        state = state,
                        onSearchChange = onMapSearchChange,
                        onLoadMap = onLoadMap,
                        onPickBspFile = onPickBspFile
                    )
                    LauncherTab.MULTIPLAYER -> MultiplayerTab(
                        state = state,
                        onScanLan = onScanLan,
                        onHostMatch = onHostMatch,
                        onGenerateRoomCode = effectiveGenerateRoomCode,
                        onDirectConnectChange = onDirectConnectChange,
                        onDirectConnect = onDirectConnect,
                        onDisconnectMp = onDisconnectMp,
                        onPlayerNameChange = onPlayerNameChange,
                        onToggleVoicePttPermission = onToggleVoicePttPermission
                    )
                    LauncherTab.CONTROLS -> ControlsTab(
                        touchConfig = state.touchConfig,
                        gameOptions = state.gameOptions,
                        gyroHardwareAvailable = gyroHardwareAvailable,
                        onUpdateTouchConfig = onUpdateTouchConfig,
                        onUpdateGameOptions = onUpdateGameOptions
                    )
                    LauncherTab.SETTINGS -> SettingsAndLogsTab(
                        state = state,
                        onUpdateGameOptions = onUpdateGameOptions,
                        onPickHdPack = onPickHdPack,
                        onOpenInEngineOptions = onOpenInEngineOptions,
                        onToggleNoclip = onToggleNoclip,
                        onToggleFullbright = onToggleFullbright,
                        onSaveSlot = onSaveSlot,
                        onLoadSlot = onLoadSlot,
                        onRunConsoleCommand = onRunConsoleCommand,
                        onUpdateBotConfig = effectiveUpdateBotConfig,
                        onApplyBotConfig = effectiveApplyBotConfig
                    )
                }
            }
        }
    }
}

@Composable
private fun LauncherNavigationRail(
    selectedTab: LauncherTab,
    hasActiveMap: Boolean,
    onSelectTab: (LauncherTab) -> Unit,
    onResumeGame: () -> Unit
) {
    NavigationRail(
        containerColor = GoldSrcColors.Surface,
        contentColor = GoldSrcColors.TextPrimary,
        modifier = Modifier.border(1.dp, GoldSrcColors.Outline.copy(alpha = 0.65f)),
        header = {
            Column(
                horizontalAlignment = Alignment.CenterHorizontally,
                modifier = Modifier.padding(top = 8.dp, bottom = 4.dp)
            ) {
                Box(
                    modifier = Modifier
                        .size(40.dp)
                        .clip(RoundedCornerShape(10.dp))
                        .background(GoldSrcColors.Amber),
                    contentAlignment = Alignment.Center
                ) {
                    Text(
                        text = "λ",
                        color = Color(0xFF181104),
                        fontSize = 22.sp,
                        fontWeight = FontWeight.ExtraBold
                    )
                }
                if (hasActiveMap) {
                    Spacer(Modifier.height(6.dp))
                    IconButton(onClick = onResumeGame) {
                        Icon(
                            imageVector = Icons.Rounded.Close,
                            contentDescription = "Return to Game",
                            tint = GoldSrcColors.Amber
                        )
                    }
                }
            }
        }
    ) {
        LauncherTab.entries.forEach { tab ->
            val icon = when (tab) {
                LauncherTab.PLAY -> Icons.Rounded.PlayArrow
                LauncherTab.MAPS -> Icons.Rounded.Map
                LauncherTab.MULTIPLAYER -> Icons.Rounded.Wifi
                LauncherTab.CONTROLS -> Icons.Rounded.SportsEsports
                LauncherTab.SETTINGS -> Icons.Rounded.Settings
            }
            NavigationRailItem(
                selected = selectedTab == tab,
                onClick = { onSelectTab(tab) },
                icon = { Icon(icon, contentDescription = tab.label) },
                label = { Text(tab.label, maxLines = 1, overflow = TextOverflow.Ellipsis) },
                colors = NavigationRailItemDefaults.colors(
                    selectedIconColor = GoldSrcColors.Amber,
                    selectedTextColor = GoldSrcColors.Amber,
                    indicatorColor = GoldSrcColors.AmberMuted,
                    unselectedIconColor = GoldSrcColors.TextSecondary,
                    unselectedTextColor = GoldSrcColors.TextSecondary
                )
            )
        }
    }
}

@Composable
private fun PlayTab(
    state: LauncherUiState,
    onPickGameFolder: () -> Unit,
    onPickBspFile: () -> Unit,
    onPickHdPack: () -> Unit,
    onRescanFolder: () -> Unit,
    onSelectMod: (String) -> Unit,
    onResumeGame: () -> Unit,
    onNewGame: () -> Unit,
    onHazardCourse: () -> Unit,
    onOpenInEngineOptions: () -> Unit
) {
    val isScanning = state.scanProgress.phase == ScanPhase.SCANNING ||
        state.scanProgress.phase == ScanPhase.REGISTERING_ASSETS
    val rtBadge = when (state.gameOptions.rtMode) {
        1 -> "Hybrid Ray Tracing"
        2 -> "Full Ray-Traced Relight"
        else -> "Vulkan Renderer"
    }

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
            Column(modifier = Modifier.weight(1f)) {
                Text(
                    text = "GOLDSRC REBORN",
                    style = MaterialTheme.typography.headlineMedium,
                    color = GoldSrcColors.Amber
                )
                Text(
                    text = "${state.currentModTitle} • $rtBadge • ${state.telemetry.gpuName}",
                    style = MaterialTheme.typography.bodyMedium,
                    color = GoldSrcColors.TextSecondary,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis
                )
            }
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalAlignment = Alignment.CenterVertically) {
                OutlinedButton(onClick = onPickHdPack, enabled = !isScanning) {
                    Icon(Icons.Rounded.FolderZip, contentDescription = null, modifier = Modifier.size(16.dp))
                    Spacer(Modifier.width(5.dp))
                    Text("HD Pack")
                }
                OutlinedButton(onClick = onPickBspFile) {
                    Icon(Icons.Rounded.FolderOpen, contentDescription = null, modifier = Modifier.size(16.dp))
                    Spacer(Modifier.width(5.dp))
                    Text(".BSP")
                }
                FilledTonalButton(onClick = onPickGameFolder, enabled = !isScanning) {
                    Icon(Icons.Rounded.FolderOpen, contentDescription = null, modifier = Modifier.size(16.dp))
                    Spacer(Modifier.width(6.dp))
                    Text(if (state.savedValveTreeUri == null) "Select Game Folder" else "Change Folder")
                }
                if (state.savedValveTreeUri != null) {
                    IconButton(onClick = onRescanFolder, enabled = !isScanning) {
                        Icon(Icons.Rounded.Refresh, contentDescription = "Rescan Folder", tint = GoldSrcColors.Amber)
                    }
                }
            }
        }

        if (isScanning || state.scanProgress.phase == ScanPhase.ERROR || state.savedValveTreeUri == null) {
            GlassSectionCard {
                Text(
                    text = state.scanProgress.message,
                    style = MaterialTheme.typography.bodyMedium,
                    color = if (state.scanProgress.phase == ScanPhase.ERROR) GoldSrcColors.RedAlert else GoldSrcColors.TextPrimary
                )
                if (isScanning) {
                    LinearProgressIndicator(
                        progress = { state.scanProgress.progress.coerceIn(0f, 1f) },
                        modifier = Modifier.fillMaxWidth(),
                        color = GoldSrcColors.Amber,
                        trackColor = GoldSrcColors.SurfaceVariant
                    )
                }
            }
        }

        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(10.dp)
        ) {
            if (state.activeMapUri != null) {
                Button(
                    onClick = onResumeGame,
                    modifier = Modifier
                        .weight(1.2f)
                        .height(52.dp),
                    colors = ButtonDefaults.buttonColors(
                        containerColor = GoldSrcColors.Amber,
                        contentColor = Color(0xFF181104)
                    )
                ) {
                    Icon(Icons.Rounded.PlayArrow, contentDescription = null)
                    Spacer(Modifier.width(6.dp))
                    Text("Resume (${state.activeMapName})", fontWeight = FontWeight.Bold, maxLines = 1, overflow = TextOverflow.Ellipsis)
                }
                OutlinedButton(
                    onClick = onOpenInEngineOptions,
                    modifier = Modifier
                        .weight(0.9f)
                        .height(52.dp),
                    border = BorderStroke(1.dp, GoldSrcColors.Amber.copy(alpha = 0.7f))
                ) {
                    Text("VGUI2 Options", color = GoldSrcColors.Amber, fontWeight = FontWeight.SemiBold)
                }
            }
            Button(
                onClick = onNewGame,
                modifier = Modifier
                    .weight(1f)
                    .height(52.dp),
                colors = ButtonDefaults.buttonColors(
                    containerColor = if (state.activeMapUri == null) GoldSrcColors.Amber else GoldSrcColors.SurfaceElevated,
                    contentColor = if (state.activeMapUri == null) Color(0xFF181104) else GoldSrcColors.TextPrimary
                ),
                enabled = !state.isLoadingMap
            ) {
                Icon(Icons.Rounded.PlayArrow, contentDescription = null)
                Spacer(Modifier.width(6.dp))
                Text(if (state.isCounterStrike) "Quick Match" else "New Game", fontWeight = FontWeight.Bold)
            }
            if (!state.isCounterStrike) {
                FilledTonalButton(
                    onClick = onHazardCourse,
                    modifier = Modifier
                        .weight(0.95f)
                        .height(52.dp),
                    enabled = !state.isLoadingMap
                ) {
                    Text("Hazard Course")
                }
            }
        }

        GlassSectionCard {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text(
                    text = "Active Game: ${state.currentModTitle}",
                    style = MaterialTheme.typography.titleMedium,
                    color = GoldSrcColors.TextPrimary
                )
                Text(
                    text = "${state.discoveredMaps.size} maps • ${state.scanProgress.wadCount} WADs (${state.scanProgress.textureCount} tex)",
                    style = MaterialTheme.typography.labelSmall,
                    color = GoldSrcColors.TealAccent
                )
            }
            if (state.discoveredMods.size > 1) {
                LazyRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    items(state.discoveredMods) { mod ->
                        val selected = mod.dirName.equals(state.selectedModSubdir, ignoreCase = true)
                        FilterChip(
                            selected = selected,
                            onClick = { if (!isScanning) onSelectMod(mod.dirName) },
                            label = { Text("${mod.displayName} (${mod.dirName})") },
                            colors = FilterChipDefaults.filterChipColors(
                                selectedContainerColor = GoldSrcColors.AmberMuted,
                                selectedLabelColor = GoldSrcColors.Amber
                            )
                        )
                    }
                }
            } else {
                Text(
                    text = if (state.savedValveTreeUri == null) {
                        "Select your Half-Life, Counter-Strike 1.6, or parent GoldSrc folder (supports loose files, WAD3, pak0.pak, MP3 soundtracks, and ZIP HD texture packs)."
                    } else {
                        "Game directory mounted. Launch instantly above, browse maps, or enable Hardware Ray Tracing in Options."
                    },
                    style = MaterialTheme.typography.bodySmall,
                    color = GoldSrcColors.TextSecondary
                )
            }
        }
    }
}

@Composable
private fun MapsTab(
    state: LauncherUiState,
    onSearchChange: (String) -> Unit,
    onLoadMap: (MapEntry) -> Unit,
    onPickBspFile: () -> Unit
) {
    val filteredMaps = remember(state.discoveredMaps, state.mapSearchQuery) {
        val q = state.mapSearchQuery.trim()
        if (q.isEmpty()) {
            state.discoveredMaps
        } else {
            state.discoveredMaps.filter {
                it.name.contains(q, ignoreCase = true) ||
                    it.friendlyLabel.contains(q, ignoreCase = true)
            }
        }
    }

    Column(modifier = Modifier.fillMaxSize(), verticalArrangement = Arrangement.spacedBy(10.dp)) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(10.dp)
        ) {
            OutlinedTextField(
                value = state.mapSearchQuery,
                onValueChange = onSearchChange,
                placeholder = { Text("Search ${state.discoveredMaps.size} .bsp maps...") },
                leadingIcon = { Icon(Icons.Rounded.Search, contentDescription = null) },
                trailingIcon = {
                    if (state.mapSearchQuery.isNotEmpty()) {
                        IconButton(onClick = { onSearchChange("") }) {
                            Icon(Icons.Rounded.Clear, contentDescription = "Clear search")
                        }
                    }
                },
                singleLine = true,
                modifier = Modifier.weight(1f)
            )
            OutlinedButton(onClick = onPickBspFile) {
                Icon(Icons.Rounded.FolderOpen, contentDescription = null, modifier = Modifier.size(16.dp))
                Spacer(Modifier.width(6.dp))
                Text("Browse .BSP")
            }
        }

        if (filteredMaps.isEmpty()) {
            Box(modifier = Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
                Text(
                    text = if (state.discoveredMaps.isEmpty()) {
                        "No maps indexed yet. Select your GoldSrc game folder in the Play tab."
                    } else {
                        "No maps match \"${state.mapSearchQuery}\""
                    },
                    color = GoldSrcColors.TextSecondary
                )
            }
        } else {
            LazyColumn(
                modifier = Modifier.fillMaxSize(),
                verticalArrangement = Arrangement.spacedBy(6.dp),
                contentPadding = PaddingValues(bottom = 12.dp)
            ) {
                items(filteredMaps, key = { it.uri.toString() + it.name }) { map ->
                    val isActive = state.activeMapName.equals(map.name, ignoreCase = true)
                    Card(
                        colors = CardDefaults.cardColors(
                            containerColor = if (isActive) GoldSrcColors.AmberMuted else GoldSrcColors.Surface
                        ),
                        border = BorderStroke(
                            1.dp,
                            if (isActive) GoldSrcColors.Amber else GoldSrcColors.Outline
                        ),
                        modifier = Modifier
                            .fillMaxWidth()
                            .clickable(enabled = !state.isLoadingMap) { onLoadMap(map) }
                    ) {
                        Row(
                            modifier = Modifier
                                .fillMaxWidth()
                                .padding(horizontal = 14.dp, vertical = 10.dp),
                            horizontalArrangement = Arrangement.SpaceBetween,
                            verticalAlignment = Alignment.CenterVertically
                        ) {
                            Column(modifier = Modifier.weight(1f)) {
                                Text(
                                    text = map.friendlyLabel,
                                    style = MaterialTheme.typography.titleMedium,
                                    color = if (isActive) GoldSrcColors.Amber else GoldSrcColors.TextPrimary,
                                    maxLines = 1,
                                    overflow = TextOverflow.Ellipsis
                                )
                                Text(
                                    text = map.name,
                                    style = MaterialTheme.typography.labelSmall,
                                    color = GoldSrcColors.TextSecondary
                                )
                            }
                            FilledTonalButton(
                                onClick = { onLoadMap(map) },
                                enabled = !state.isLoadingMap
                            ) {
                                Icon(Icons.Rounded.PlayArrow, contentDescription = null, modifier = Modifier.size(16.dp))
                                Spacer(Modifier.width(4.dp))
                                Text("Launch")
                            }
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun MultiplayerTab(
    state: LauncherUiState,
    onScanLan: () -> Unit,
    onHostMatch: () -> Unit,
    onGenerateRoomCode: () -> Unit,
    onDirectConnectChange: (String) -> Unit,
    onDirectConnect: (String) -> Unit,
    onDisconnectMp: () -> Unit,
    onPlayerNameChange: (String) -> Unit,
    onToggleVoicePttPermission: (Boolean) -> Unit
) {
    var nameInput by remember(state.gameOptions.playerName) { mutableStateOf(state.gameOptions.playerName) }
    val clipboard = LocalClipboardManager.current

    Column(
        modifier = Modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState()),
        verticalArrangement = Arrangement.spacedBy(12.dp)
    ) {
        GlassSectionCard {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text("LAN & Direct Server Connection", style = MaterialTheme.typography.titleMedium, color = GoldSrcColors.Amber)
                    Text(
                        text = state.telemetry.mpStatus,
                        style = MaterialTheme.typography.labelSmall,
                        color = GoldSrcColors.TealAccent
                    )
                }
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    Button(
                        onClick = onHostMatch,
                        colors = ButtonDefaults.buttonColors(
                            containerColor = GoldSrcColors.Amber,
                            contentColor = Color(0xFF181104)
                        )
                    ) {
                        Text("Host LAN (27015)", fontWeight = FontWeight.Bold)
                    }
                    FilledTonalButton(onClick = {
                        onGenerateRoomCode()
                        val marker = "Code: "
                        val idx = state.telemetry.mpStatus.indexOf(marker)
                        if (idx >= 0) {
                            val code = state.telemetry.mpStatus.substring(idx + marker.length).trim()
                            if (code.startsWith("GSR-")) {
                                clipboard.setText(AnnotatedString(code))
                            }
                        }
                    }) {
                        Text("Room Code")
                    }
                    OutlinedButton(onClick = onDisconnectMp) {
                        Text("Disconnect")
                    }
                }
            }
        }

        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(12.dp)
        ) {
            Card(
                colors = CardDefaults.cardColors(containerColor = GoldSrcColors.Surface),
                border = BorderStroke(1.dp, GoldSrcColors.Outline),
                modifier = Modifier.weight(1f)
            ) {
                Row(
                    modifier = Modifier.padding(12.dp),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(8.dp)
                ) {
                    OutlinedTextField(
                        value = nameInput,
                        onValueChange = { nameInput = it },
                        label = { Text("Player Name") },
                        singleLine = true,
                        modifier = Modifier.weight(1f)
                    )
                    FilledTonalButton(onClick = { onPlayerNameChange(nameInput) }) {
                        Text("Apply")
                    }
                }
            }

            Card(
                colors = CardDefaults.cardColors(containerColor = GoldSrcColors.Surface),
                border = BorderStroke(1.dp, GoldSrcColors.Outline),
                modifier = Modifier.weight(1f)
            ) {
                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(horizontal = 14.dp, vertical = 12.dp),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(8.dp)
                    ) {
                        Icon(
                            imageVector = if (state.hasMicPermission && state.voicePttEnabled) Icons.Rounded.Mic else Icons.Rounded.MicOff,
                            contentDescription = null,
                            tint = if (state.hasMicPermission && state.voicePttEnabled) GoldSrcColors.GreenReady else GoldSrcColors.TextSecondary
                        )
                        Column {
                            Text("Voice PTT", style = MaterialTheme.typography.titleMedium)
                            Text(
                                text = if (state.hasMicPermission) "Mic permission granted" else "Tap to grant mic",
                                style = MaterialTheme.typography.bodySmall,
                                color = GoldSrcColors.TextSecondary
                            )
                        }
                    }
                    Switch(
                        checked = state.voicePttEnabled && state.hasMicPermission,
                        onCheckedChange = onToggleVoicePttPermission
                    )
                }
            }
        }

        GlassSectionCard {
            Row(
                modifier = Modifier.fillMaxWidth(),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(8.dp)
            ) {
                OutlinedTextField(
                    value = state.directConnectAddress,
                    onValueChange = onDirectConnectChange,
                    label = { Text("Direct Connect or Room Code") },
                    placeholder = { Text("192.168.1.42:27015 or GSR-XXXX-XXXX-XXXXX") },
                    singleLine = true,
                    modifier = Modifier.weight(1f)
                )
                OutlinedButton(onClick = {
                    val clip = clipboard.getText()?.text?.trim().orEmpty()
                    if (clip.isNotEmpty()) {
                        onDirectConnectChange(clip)
                    }
                }) {
                    Text("Paste")
                }
                Button(
                    onClick = { onDirectConnect(state.directConnectAddress) },
                    enabled = LauncherViewModel.isValidServerAddress(state.directConnectAddress.trim()),
                    colors = ButtonDefaults.buttonColors(containerColor = GoldSrcColors.Amber, contentColor = Color(0xFF181104))
                ) {
                    Text("Connect", fontWeight = FontWeight.Bold)
                }
            }
        }

        GlassSectionCard {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    Icon(Icons.Rounded.Dns, contentDescription = null, tint = GoldSrcColors.Amber)
                    Text("LAN Servers (UDP 27015)", style = MaterialTheme.typography.titleMedium)
                }
                FilledTonalButton(onClick = onScanLan, enabled = !state.isLanScanning) {
                    Icon(Icons.Rounded.Refresh, contentDescription = null, modifier = Modifier.size(16.dp))
                    Spacer(Modifier.width(6.dp))
                    Text(if (state.isLanScanning) "Scanning..." else "Scan LAN")
                }
            }

            if (state.lanServers.isEmpty()) {
                Text(
                    text = "No LAN servers discovered yet. Tap Scan LAN to broadcast on UDP 27015.",
                    style = MaterialTheme.typography.bodySmall,
                    color = GoldSrcColors.TextSecondary
                )
            } else {
                state.lanServers.forEach { srv ->
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .clip(RoundedCornerShape(8.dp))
                            .background(GoldSrcColors.SurfaceElevated)
                            .border(1.dp, GoldSrcColors.Outline, RoundedCornerShape(8.dp))
                            .clickable { onDirectConnect(srv.address) }
                            .padding(10.dp),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Column(modifier = Modifier.weight(1f)) {
                            Text(srv.name, style = MaterialTheme.typography.titleMedium)
                            Text(
                                text = "${srv.map} • ${srv.players} • ${srv.mode} [${srv.address}]",
                                style = MaterialTheme.typography.labelSmall,
                                color = GoldSrcColors.TextSecondary
                            )
                        }
                        TextButton(onClick = { onDirectConnect(srv.address) }) {
                            Text("Join", color = GoldSrcColors.Amber, fontWeight = FontWeight.Bold)
                        }
                    }
                }
            }
        }
    }
}
