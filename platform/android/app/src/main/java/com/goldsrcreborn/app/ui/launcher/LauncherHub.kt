package com.goldsrcreborn.app.ui.launcher

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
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
import androidx.compose.material.icons.rounded.Info
import androidx.compose.material.icons.rounded.Map
import androidx.compose.material.icons.rounded.Mic
import androidx.compose.material.icons.rounded.MicOff
import androidx.compose.material.icons.rounded.PlayArrow
import androidx.compose.material.icons.rounded.Refresh
import androidx.compose.material.icons.rounded.Restore
import androidx.compose.material.icons.rounded.Search
import androidx.compose.material.icons.rounded.Send
import androidx.compose.material.icons.rounded.Settings
import androidx.compose.material.icons.rounded.SmartToy
import androidx.compose.material.icons.rounded.SportsEsports
import androidx.compose.material.icons.rounded.Terminal
import androidx.compose.material.icons.rounded.Tune
import androidx.compose.material.icons.rounded.Wifi
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.ElevatedCard
import androidx.compose.material3.FilterChip
import androidx.compose.material3.FilterChipDefaults
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.NavigationRail
import androidx.compose.material3.NavigationRailItem
import androidx.compose.material3.NavigationRailItemDefaults
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Slider
import androidx.compose.material3.SliderDefaults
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
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.viewmodel.compose.viewModel
import com.goldsrcreborn.app.data.BotConfig
import com.goldsrcreborn.app.data.LauncherTab
import com.goldsrcreborn.app.data.MapEntry
import com.goldsrcreborn.app.data.ScanPhase
import com.goldsrcreborn.app.data.TouchLayoutConfig
import com.goldsrcreborn.app.ui.theme.GoldSrcColors
import com.goldsrcreborn.app.viewmodel.LauncherUiState
import com.goldsrcreborn.app.viewmodel.LauncherViewModel
import java.util.Locale
import kotlin.math.roundToInt

@Composable
fun LauncherHub(
    state: LauncherUiState,
    onSelectTab: (LauncherTab) -> Unit,
    onPickGameFolder: () -> Unit,
    onPickBspFile: () -> Unit,
    onRescanFolder: () -> Unit,
    onSelectMod: (String) -> Unit,
    onResumeGame: () -> Unit,
    onNewGame: () -> Unit,
    onHazardCourse: () -> Unit,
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
    onToggleShowPos: (Boolean) -> Unit,
    onToggleNoclip: () -> Unit,
    onToggleFullbright: () -> Unit,
    onToggleVsync: (Boolean) -> Unit,
    onToggleCrosshair: (Boolean) -> Unit,
    onToggleViewmodel: (Boolean) -> Unit,
    onToggleMute: (Boolean) -> Unit,
    onFovChange: (Int) -> Unit,
    onSensitivityChange: (Float) -> Unit,
    onVolumeChange: (Float) -> Unit,
    onOverbrightChange: (Float) -> Unit,
    onRunConsoleCommand: (String) -> Unit,
    onUpdateBotConfig: (((BotConfig) -> BotConfig) -> Unit)? = null,
    onApplyBotConfig: (() -> Unit)? = null,
    modifier: Modifier = Modifier
) {
    val launcherViewModel: LauncherViewModel = viewModel()
    val effectiveUpdateBotConfig = onUpdateBotConfig ?: launcherViewModel::updateBotConfig
    val effectiveApplyBotConfig = onApplyBotConfig ?: launcherViewModel::applyBotConfigToEngine
    Surface(
        modifier = modifier.fillMaxSize(),
        color = GoldSrcColors.Background.copy(alpha = if (state.activeMapUri != null) 0.92f else 0.98f)
    ) {
        Row(modifier = Modifier.fillMaxSize()) {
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
                    .padding(horizontal = 20.dp, vertical = 14.dp)
            ) {
                when (state.selectedTab) {
                    LauncherTab.PLAY -> PlayTab(
                        state = state,
                        onPickGameFolder = onPickGameFolder,
                        onPickBspFile = onPickBspFile,
                        onRescanFolder = onRescanFolder,
                        onSelectMod = onSelectMod,
                        onResumeGame = onResumeGame,
                        onNewGame = onNewGame,
                        onHazardCourse = onHazardCourse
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
                        onDirectConnectChange = onDirectConnectChange,
                        onDirectConnect = onDirectConnect,
                        onDisconnectMp = onDisconnectMp,
                        onPlayerNameChange = onPlayerNameChange,
                        onToggleVoicePttPermission = onToggleVoicePttPermission
                    )
                    LauncherTab.CONTROLS -> ControlsTab(
                        touchConfig = state.touchConfig,
                        onUpdateTouchConfig = onUpdateTouchConfig
                    )
                    LauncherTab.SETTINGS -> SettingsAndLogsTab(
                        state = state,
                        onToggleShowPos = onToggleShowPos,
                        onToggleNoclip = onToggleNoclip,
                        onToggleFullbright = onToggleFullbright,
                        onToggleVsync = onToggleVsync,
                        onToggleCrosshair = onToggleCrosshair,
                        onToggleViewmodel = onToggleViewmodel,
                        onToggleMute = onToggleMute,
                        onFovChange = onFovChange,
                        onSensitivityChange = onSensitivityChange,
                        onVolumeChange = onVolumeChange,
                        onOverbrightChange = onOverbrightChange,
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
                        color = Color(0xFF1A1205),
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
    onRescanFolder: () -> Unit,
    onSelectMod: (String) -> Unit,
    onResumeGame: () -> Unit,
    onNewGame: () -> Unit,
    onHazardCourse: () -> Unit
) {
    val isScanning = state.scanProgress.phase == ScanPhase.SCANNING ||
        state.scanProgress.phase == ScanPhase.REGISTERING_ASSETS

    Column(
        modifier = Modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState()),
        verticalArrangement = Arrangement.spacedBy(12.dp)
    ) {
        // Header Row
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Column {
                Text(
                    text = "GOLDSRC REBORN",
                    style = MaterialTheme.typography.headlineMedium,
                    color = GoldSrcColors.Amber
                )
                Text(
                    text = "${state.currentModTitle} • Vulkan 1.1 Renderer",
                    style = MaterialTheme.typography.bodyMedium,
                    color = GoldSrcColors.TextSecondary
                )
            }
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                OutlinedButton(onClick = onPickBspFile) {
                    Icon(Icons.Rounded.FolderOpen, contentDescription = null, modifier = Modifier.size(16.dp))
                    Spacer(Modifier.width(6.dp))
                    Text("Open .BSP")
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

        // Scan Progress Card
        if (isScanning || state.scanProgress.phase == ScanPhase.ERROR || state.savedValveTreeUri == null) {
            ElevatedCard(
                colors = CardDefaults.elevatedCardColors(containerColor = GoldSrcColors.SurfaceElevated),
                modifier = Modifier.fillMaxWidth()
            ) {
                Column(modifier = Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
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
        }

        // Primary Launch Actions
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(12.dp)
        ) {
            if (state.activeMapUri != null) {
                Button(
                    onClick = onResumeGame,
                    modifier = Modifier
                        .weight(1f)
                        .height(54.dp),
                    colors = ButtonDefaults.buttonColors(containerColor = GoldSrcColors.Amber)
                ) {
                    Icon(Icons.Rounded.PlayArrow, contentDescription = null)
                    Spacer(Modifier.width(8.dp))
                    Text("Resume (${state.activeMapName})", maxLines = 1, overflow = TextOverflow.Ellipsis)
                }
            }
            Button(
                onClick = onNewGame,
                modifier = Modifier
                    .weight(1f)
                    .height(54.dp),
                colors = ButtonDefaults.buttonColors(
                    containerColor = if (state.activeMapUri == null) GoldSrcColors.Amber else GoldSrcColors.SurfaceVariant,
                    contentColor = if (state.activeMapUri == null) Color(0xFF1A1205) else GoldSrcColors.TextPrimary
                ),
                enabled = !state.isLoadingMap
            ) {
                Icon(Icons.Rounded.PlayArrow, contentDescription = null)
                Spacer(Modifier.width(8.dp))
                Text(if (state.isCounterStrike) "Quick Match" else "New Game")
            }
            if (!state.isCounterStrike) {
                FilledTonalButton(
                    onClick = onHazardCourse,
                    modifier = Modifier
                        .weight(1f)
                        .height(54.dp),
                    enabled = !state.isLoadingMap
                ) {
                    Text("Hazard Course")
                }
            }
        }

        // Mod Card & Switcher
        Card(
            colors = CardDefaults.cardColors(containerColor = GoldSrcColors.Surface),
            modifier = Modifier.fillMaxWidth()
        ) {
            Column(modifier = Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Text(
                        text = "Active Mod: ${state.currentModTitle}",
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
                            "Point the launcher at your Half-Life /valve/ or parent GoldSrc directory via SAF."
                        } else {
                            "Folder indexed and ready. Pick a map in the Maps tab or press New Game."
                        },
                        style = MaterialTheme.typography.bodySmall,
                        color = GoldSrcColors.TextSecondary
                    )
                }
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
    onDirectConnectChange: (String) -> Unit,
    onDirectConnect: (String) -> Unit,
    onDisconnectMp: () -> Unit,
    onPlayerNameChange: (String) -> Unit,
    onToggleVoicePttPermission: (Boolean) -> Unit
) {
    var nameInput by remember(state.gameOptions.playerName) { mutableStateOf(state.gameOptions.playerName) }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState()),
        verticalArrangement = Arrangement.spacedBy(12.dp)
    ) {
        // Status + Host + Disconnect
        Card(colors = CardDefaults.cardColors(containerColor = GoldSrcColors.Surface)) {
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(14.dp),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text("Multiplayer Status", style = MaterialTheme.typography.titleMedium)
                    Text(
                        text = state.telemetry.mpStatus,
                        style = MaterialTheme.typography.labelSmall,
                        color = GoldSrcColors.TealAccent
                    )
                }
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    Button(
                        onClick = onHostMatch,
                        colors = ButtonDefaults.buttonColors(containerColor = GoldSrcColors.Amber)
                    ) {
                        Text("Host LAN (27015)")
                    }
                    OutlinedButton(onClick = onDisconnectMp) {
                        Text("Disconnect")
                    }
                }
            }
        }

        // Player Name & Voice PTT
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(12.dp)
        ) {
            Card(
                colors = CardDefaults.cardColors(containerColor = GoldSrcColors.Surface),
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

        // Direct Connect
        Card(colors = CardDefaults.cardColors(containerColor = GoldSrcColors.Surface)) {
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(12.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(8.dp)
            ) {
                OutlinedTextField(
                    value = state.directConnectAddress,
                    onValueChange = onDirectConnectChange,
                    label = { Text("Direct Connect (IP:Port)") },
                    placeholder = { Text("192.168.1.42:27015") },
                    singleLine = true,
                    modifier = Modifier.weight(1f)
                )
                Button(
                    onClick = { onDirectConnect(state.directConnectAddress) },
                    enabled = LauncherViewModel.isValidServerAddress(state.directConnectAddress.trim())
                ) {
                    Text("Connect")
                }
            }
        }

        // LAN Server Browser
        Card(colors = CardDefaults.cardColors(containerColor = GoldSrcColors.Surface)) {
            Column(modifier = Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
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
                                Text("Join", color = GoldSrcColors.Amber)
                            }
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun ControlsTab(
    touchConfig: TouchLayoutConfig,
    onUpdateTouchConfig: ((TouchLayoutConfig) -> TouchLayoutConfig) -> Unit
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
                Text("Touch Layout Editor", style = MaterialTheme.typography.titleLarge)
            }
            OutlinedButton(onClick = { onUpdateTouchConfig { TouchLayoutConfig() } }) {
                Icon(Icons.Rounded.Restore, contentDescription = null, modifier = Modifier.size(16.dp))
                Spacer(Modifier.width(6.dp))
                Text("Reset Defaults")
            }
        }

        Card(colors = CardDefaults.cardColors(containerColor = GoldSrcColors.Surface)) {
            Column(modifier = Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                LabeledSlider(
                    label = "Control Scale",
                    valueText = String.format(Locale.US, "%.2fx", touchConfig.controlScale),
                    value = touchConfig.controlScale,
                    valueRange = 0.6f..1.5f,
                    onValueChange = { v -> onUpdateTouchConfig { it.copy(controlScale = v) } }
                )
                LabeledSlider(
                    label = "HUD Opacity",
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
                LabeledSlider(
                    label = "Touch Look Sensitivity",
                    valueText = String.format(Locale.US, "%.2fx", touchConfig.lookSensitivity),
                    value = touchConfig.lookSensitivity,
                    valueRange = 0.5f..2.5f,
                    onValueChange = { v -> onUpdateTouchConfig { it.copy(lookSensitivity = v) } }
                )
                HorizontalDivider(color = GoldSrcColors.Outline)
                LabeledSwitch(
                    label = "Gyro Aiming",
                    checked = touchConfig.gyroEnabled,
                    onCheckedChange = { c -> onUpdateTouchConfig { it.copy(gyroEnabled = c) } }
                )
                LabeledSwitch(
                    label = "Left-Handed Layout (Swap Stick & Actions)",
                    checked = touchConfig.leftHanded,
                    onCheckedChange = { c -> onUpdateTouchConfig { it.copy(leftHanded = c) } }
                )
                LabeledSwitch(
                    label = "Show Action Button Labels",
                    checked = touchConfig.showActionLabels,
                    onCheckedChange = { c -> onUpdateTouchConfig { it.copy(showActionLabels = c) } }
                )
            }
        }

        Card(colors = CardDefaults.cardColors(containerColor = GoldSrcColors.Surface)) {
            Column(modifier = Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    Icon(Icons.Rounded.Info, contentDescription = null, tint = GoldSrcColors.TealAccent)
                    Text("Gamepad / Controller Mapping", style = MaterialTheme.typography.titleMedium)
                }
                Text(
                    text = "Left Stick: Move/Strafe • Right Stick: Look • RT / R1: Fire • LT: Use • LB: Alt-Fire • A: Jump • B: Crouch • X: Reload • Y: Cycle Weapon • L3: Sprint • Start: Menu • Select: Scoreboard",
                    style = MaterialTheme.typography.bodySmall,
                    color = GoldSrcColors.TextSecondary
                )
            }
        }
    }
}

@Composable
private fun SettingsAndLogsTab(
    state: LauncherUiState,
    onToggleShowPos: (Boolean) -> Unit,
    onToggleNoclip: () -> Unit,
    onToggleFullbright: () -> Unit,
    onToggleVsync: (Boolean) -> Unit,
    onToggleCrosshair: (Boolean) -> Unit,
    onToggleViewmodel: (Boolean) -> Unit,
    onToggleMute: (Boolean) -> Unit,
    onFovChange: (Int) -> Unit,
    onSensitivityChange: (Float) -> Unit,
    onVolumeChange: (Float) -> Unit,
    onOverbrightChange: (Float) -> Unit,
    onRunConsoleCommand: (String) -> Unit,
    onUpdateBotConfig: ((BotConfig) -> BotConfig) -> Unit,
    onApplyBotConfig: () -> Unit
) {
    var cmdText by remember { mutableStateOf("") }
    val opts = state.gameOptions
    val botCfg = state.botConfig

    Column(
        modifier = Modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState()),
        verticalArrangement = Arrangement.spacedBy(12.dp)
    ) {
        // Quick Toggles & Sliders
        Card(colors = CardDefaults.cardColors(containerColor = GoldSrcColors.Surface)) {
            Column(modifier = Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Text("Engine & HUD Settings", style = MaterialTheme.typography.titleMedium, color = GoldSrcColors.Amber)
                LabeledSlider(
                    label = "Field of View (FOV)",
                    valueText = "${opts.fov}°",
                    value = opts.fov.toFloat(),
                    valueRange = 60f..120f,
                    onValueChange = { onFovChange(it.roundToInt()) }
                )
                LabeledSlider(
                    label = "Look Sensitivity",
                    valueText = String.format(Locale.US, "%.2f", opts.sensitivity),
                    value = opts.sensitivity,
                    valueRange = 0.2f..4.0f,
                    onValueChange = onSensitivityChange
                )
                LabeledSlider(
                    label = "Master Volume",
                    valueText = "${(opts.volume * 100).roundToInt()}%",
                    value = opts.volume,
                    valueRange = 0f..1f,
                    onValueChange = onVolumeChange
                )
                LabeledSlider(
                    label = "Overbright Lighting",
                    valueText = String.format(Locale.US, "%.2f", opts.overbright),
                    value = opts.overbright,
                    valueRange = 1.0f..2.5f,
                    onValueChange = onOverbrightChange
                )

                HorizontalDivider(color = GoldSrcColors.Outline)

                Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                    Column(modifier = Modifier.weight(1f)) {
                        LabeledSwitch("FPS / Speed HUD", opts.showPos, onToggleShowPos)
                        LabeledSwitch("Noclip (Fly)", state.noclip) { onToggleNoclip() }
                        LabeledSwitch("Fullbright", opts.fullbright) { onToggleFullbright() }
                    }
                    Column(modifier = Modifier.weight(1f)) {
                        LabeledSwitch("VSync (gl_vsync)", opts.vsync, onToggleVsync)
                        LabeledSwitch("Crosshair", opts.crosshair, onToggleCrosshair)
                        LabeledSwitch("Draw Viewmodel", opts.drawViewmodel, onToggleViewmodel)
                        LabeledSwitch("Mute Audio", opts.mute, onToggleMute)
                    }
                }
            }
        }

        // Bots & AI
        Card(colors = CardDefaults.cardColors(containerColor = GoldSrcColors.Surface)) {
            Column(modifier = Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        Icon(Icons.Rounded.SmartToy, contentDescription = null, tint = GoldSrcColors.Amber)
                        Text("Bots & AI", style = MaterialTheme.typography.titleMedium, color = GoldSrcColors.Amber)
                    }
                    Text(
                        text = "${botCfg.botQuota} bots",
                        style = MaterialTheme.typography.labelSmall,
                        color = GoldSrcColors.TealAccent
                    )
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
                val debugModes = listOf(
                    0 to "0 Off",
                    1 to "1 Telemetry",
                    2 to "2 Map Callouts",
                    3 to "3 AI Brain"
                )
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

                HorizontalDivider(color = GoldSrcColors.Outline)

                LabeledSlider(
                    label = "Aggression",
                    valueText = "${(botCfg.botAggression * 100).roundToInt()}%",
                    value = botCfg.botAggression,
                    valueRange = 0f..1f,
                    onValueChange = { v -> onUpdateBotConfig { it.copy(botAggression = v) } }
                )
                LabeledSlider(
                    label = "Teamwork",
                    valueText = "${(botCfg.botTeamwork * 100).roundToInt()}%",
                    value = botCfg.botTeamwork,
                    valueRange = 0f..1f,
                    onValueChange = { v -> onUpdateBotConfig { it.copy(botTeamwork = v) } }
                )

                OutlinedTextField(
                    value = botCfg.customBotNames,
                    onValueChange = { names -> onUpdateBotConfig { it.copy(customBotNames = names) } },
                    label = { Text("Custom Bot Names (comma-separated)") },
                    placeholder = { Text("e.g. Barney, Kleiner, Vance, Alyx") },
                    singleLine = true,
                    modifier = Modifier.fillMaxWidth()
                )

                Button(
                    onClick = onApplyBotConfig,
                    modifier = Modifier.fillMaxWidth(),
                    colors = ButtonDefaults.buttonColors(
                        containerColor = GoldSrcColors.Amber,
                        contentColor = Color(0xFF1A1205)
                    )
                ) {
                    Text("Apply to Match")
                }
            }
        }

        // Console Runner
        Card(colors = CardDefaults.cardColors(containerColor = GoldSrcColors.Surface)) {
            Column(modifier = Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    Icon(Icons.Rounded.Terminal, contentDescription = null, tint = GoldSrcColors.Amber)
                    Text("Console Command Runner", style = MaterialTheme.typography.titleMedium)
                }
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    OutlinedTextField(
                        value = cmdText,
                        onValueChange = { cmdText = it },
                        placeholder = { Text("e.g. impulse 101; god; sv_cheats 1") },
                        singleLine = true,
                        modifier = Modifier.weight(1f)
                    )
                    Button(
                        onClick = {
                            if (cmdText.isNotBlank()) {
                                onRunConsoleCommand(cmdText)
                                cmdText = ""
                            }
                        }
                    ) {
                        Icon(Icons.Rounded.Send, contentDescription = "Run", modifier = Modifier.size(16.dp))
                        Spacer(Modifier.width(4.dp))
                        Text("Run")
                    }
                }
                LazyRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    val presets = listOf("impulse 101", "god", "noclip", "sv_cheats 1", "notarget", "kill")
                    items(presets) { preset ->
                        FilterChip(
                            selected = false,
                            onClick = { onRunConsoleCommand(preset) },
                            label = { Text(preset, fontFamily = FontFamily.Monospace, fontSize = 11.sp) }
                        )
                    }
                }
            }
        }

        // Diagnostics & Logs
        Card(colors = CardDefaults.cardColors(containerColor = GoldSrcColors.Surface)) {
            Column(modifier = Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                Text(
                    text = "Diagnostics • Surface=${if (state.surfaceReady) "Ready" else "Idle"} • FPS=${state.telemetry.fps} • Speed=${state.telemetry.speedUps} ups",
                    style = MaterialTheme.typography.labelSmall,
                    color = GoldSrcColors.TealAccent
                )
                Column(
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(140.dp)
                        .clip(RoundedCornerShape(8.dp))
                        .background(GoldSrcColors.Background)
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
    }
}

@Composable
private fun LabeledSlider(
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
private fun LabeledSwitch(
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
