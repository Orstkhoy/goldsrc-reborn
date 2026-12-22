package com.goldsrcreborn.app.data

import android.content.Context
import android.net.Uri
import android.provider.DocumentsContract
import android.provider.OpenableColumns
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.withContext
import java.io.ByteArrayOutputStream
import java.io.File
import java.io.FileOutputStream
import java.io.RandomAccessFile
import java.util.Collections
import java.util.Locale

data class ScanResult(
    val maps: List<MapEntry>,
    val mods: List<ModFolderEntry>,
    val activeModDirName: String?,
    val modTitle: String,
    val isCounterStrike: Boolean,
    val wadCount: Int,
    val textureCount: Int
)

class SafRepository(
    private val context: Context,
    private val engine: NativeEngineBridge
) {
    private val contentResolver = context.contentResolver
    private val stageRootDir: File
        get() = context.getExternalFilesDir(null) ?: context.filesDir

    @Volatile
    private var assetUriIndex: Map<String, Uri> = emptyMap()

    private val _scanProgress = MutableStateFlow(ScanProgress())
    val scanProgress: StateFlow<ScanProgress> = _scanProgress.asStateFlow()

    suspend fun scanGameFolderTree(
        treeUri: Uri,
        selectedModSubdir: String?
    ): ScanResult = withContext(Dispatchers.IO) {
        _scanProgress.value = ScanProgress(
            phase = ScanPhase.SCANNING,
            message = "Scanning game folder...",
            progress = 0.05f
        )

        try {
            val rootDocId = DocumentsContract.getTreeDocumentId(treeUri)
            val rootChildrenUri = DocumentsContract.buildChildDocumentsUriUsingTree(treeUri, rootDocId)

            val foundMaps = mutableListOf<MapEntry>()
            val seenMapNames = HashSet<String>()
            val indexedAssets = HashMap<String, Uri>()
            var wadCount = 0
            var texCount = 0

            val projection = arrayOf(
                DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                DocumentsContract.Document.COLUMN_MIME_TYPE
            )

            fun addUniqueMap(name: String, uri: Uri, mapOut: MutableList<MapEntry>?) {
                if (mapOut == null) return
                val key = name.lowercase(Locale.US)
                if (seenMapNames.add(key)) {
                    mapOut.add(MapEntry(name, uri, friendlyChapterLabel(name)))
                }
            }

            suspend fun scanDir(
                childrenUri: Uri,
                modSubdir: String,
                relPrefix: String,
                depth: Int,
                mapOut: MutableList<MapEntry>?
            ) {
                if (depth > 4) return
                currentCoroutineContext().ensureActive()

                contentResolver.query(childrenUri, projection, null, null, null)?.use { cursor ->
                    while (cursor.moveToNext()) {
                        currentCoroutineContext().ensureActive()
                        val docId = cursor.getString(0) ?: continue
                        val name = cursor.getString(1) ?: continue
                        val mime = cursor.getString(2) ?: ""
                        val lower = name.lowercase(Locale.US)
                        val docUri = DocumentsContract.buildDocumentUriUsingTree(treeUri, docId)
                        val relPath = if (relPrefix.isEmpty()) lower else "$relPrefix/$lower"

                        if (mime == DocumentsContract.Document.MIME_TYPE_DIR) {
                            val subUri = DocumentsContract.buildChildDocumentsUriUsingTree(treeUri, docId)
                            val shouldDescend =
                                lower == "maps" ||
                                    lower == "resource" ||
                                    lower == "gfx" ||
                                    lower == "env" ||
                                    lower == "vgui" ||
                                    lower == "background" ||
                                    lower == "sprites" ||
                                    lower == "models" ||
                                    lower == "sound" ||
                                    lower == "media" ||
                                    lower == "overviews" ||
                                    lower == "events" ||
                                    relPrefix == "resource" ||
                                    relPrefix.startsWith("resource/") ||
                                    relPrefix == "gfx" ||
                                    relPrefix.startsWith("gfx/") ||
                                    relPrefix == "models" ||
                                    relPrefix.startsWith("models/") ||
                                    relPrefix == "sound" ||
                                    relPrefix.startsWith("sound/") ||
                                    relPrefix == "media" ||
                                    relPrefix.startsWith("media/")
                            if (shouldDescend) {
                                scanDir(subUri, modSubdir, relPath, depth + 1, mapOut)
                            }
                        } else if (lower.endsWith(".wad")) {
                            _scanProgress.value = _scanProgress.value.copy(
                                phase = ScanPhase.SCANNING,
                                message = "Registering $name...",
                                progress = 0.25f,
                                wadCount = wadCount,
                                textureCount = texCount,
                                mapCount = foundMaps.size,
                                assetCount = indexedAssets.size
                            )
                            val bytes = readUriBytesBounded(docUri, MAX_WAD_OR_BSP_BYTES)
                            if (bytes != null && bytes.isNotEmpty()) {
                                val added = engine.registerWadBytes(bytes)
                                if (added > 0) {
                                    texCount += added
                                    wadCount++
                                }
                            }
                        } else if (relPrefix.isEmpty() && lower.endsWith(".pak")) {
                            _scanProgress.value = _scanProgress.value.copy(
                                phase = ScanPhase.SCANNING,
                                message = "Mounting archive $name...",
                                progress = 0.30f,
                                wadCount = wadCount,
                                textureCount = texCount,
                                mapCount = foundMaps.size,
                                assetCount = indexedAssets.size
                            )
                            val stagedPak = stageUriToDisk(docUri, File(stageRootDir, modSubdir), lower, MAX_ARCHIVE_BYTES)
                            if (stagedPak != null && stagedPak.exists()) {
                                engine.mountArchivePath(stagedPak.parentFile!!.absolutePath, isZip = false)
                                val pakMaps = extractPakBspEntries(stagedPak)
                                for (pm in pakMaps) {
                                    addUniqueMap(pm.name, pm.uri, mapOut)
                                }
                            }
                        } else if (relPrefix.isEmpty() && (lower.endsWith(".zip") || lower.endsWith(".pk3"))) {
                            val stagedZip = stageUriToDisk(docUri, File(stageRootDir, "hd_packs"), sanitizeFileName(lower), MAX_ARCHIVE_BYTES)
                            if (stagedZip != null && stagedZip.exists()) {
                                engine.mountArchivePath(stagedZip.absolutePath, isZip = true)
                            }
                        } else if (lower.endsWith(".bsp")) {
                            addUniqueMap(name, docUri, mapOut)
                        } else if (
                            (relPrefix.isEmpty() && (
                                lower == "liblist.gam" ||
                                    lower == "server.cfg" ||
                                    lower == "game.cfg" ||
                                    lower == "listenserver.cfg" ||
                                    lower == "lights.rad" ||
                                    lower == "titles.txt"
                                )) ||
                            lower.endsWith(".tga") ||
                            lower.endsWith(".spr") ||
                            lower.endsWith(".mdl") ||
                            lower.endsWith(".wav") ||
                            lower.endsWith(".mp3") ||
                            lower.endsWith(".rad") ||
                            lower.endsWith(".txt") ||
                            lower.endsWith(".res")
                        ) {
                            indexedAssets[relPath] = docUri
                        }
                    }
                }
            }

            var rootLooksLikeDirectGameDir = false
            val detectedParentMods = mutableListOf<ModFolderEntry>()
            val knownModNames = setOf(
                "valve", "cstrike", "czero", "gearbox", "bshift",
                "tfc", "dod", "dmc", "ricochet", "svencoop", "ts", "ns"
            )
            contentResolver.query(rootChildrenUri, projection, null, null, null)?.use { cursor ->
                while (cursor.moveToNext()) {
                    currentCoroutineContext().ensureActive()
                    val docId = cursor.getString(0) ?: continue
                    val name = cursor.getString(1) ?: continue
                    val mime = cursor.getString(2) ?: ""
                    val lower = name.lowercase(Locale.US)
                    if (mime == DocumentsContract.Document.MIME_TYPE_DIR) {
                        if (lower == "maps" || lower == "models" || lower == "sprites" ||
                            lower == "resource" || lower == "gfx" || lower == "sound"
                        ) {
                            rootLooksLikeDirectGameDir = true
                        } else {
                            val subUri = DocumentsContract.buildChildDocumentsUriUsingTree(treeUri, docId)
                            if (lower in knownModNames || dirHasLiblistOrMapsOrPak(subUri)) {
                                detectedParentMods.add(
                                    ModFolderEntry(lower, friendlyModDisplayName(lower), subUri)
                                )
                            }
                        }
                    } else if (lower == "liblist.gam" || lower.endsWith(".wad") || lower.endsWith(".pak")) {
                        rootLooksLikeDirectGameDir = true
                    }
                }
            }

            engine.clearRegisteredAssets()

            // Re-mount any previously imported HD packs stored in hd_packs/
            File(stageRootDir, "hd_packs").listFiles()?.forEach { f ->
                val ln = f.name.lowercase(Locale.US)
                if (f.isFile && (ln.endsWith(".zip") || ln.endsWith(".pk3"))) {
                    engine.mountArchivePath(f.absolutePath, isZip = true)
                }
            }

            var activeModDirName: String? = null
            if (!rootLooksLikeDirectGameDir && detectedParentMods.isNotEmpty()) {
                val valveEntry = detectedParentMods.firstOrNull { it.dirName == "valve" }
                val chosen = detectedParentMods.firstOrNull {
                    selectedModSubdir != null && it.dirName.equals(selectedModSubdir, ignoreCase = true)
                }
                    ?: detectedParentMods.firstOrNull { it.dirName == "cstrike" }
                    ?: detectedParentMods.firstOrNull { it.dirName != "valve" }
                    ?: valveEntry
                    ?: detectedParentMods.first()

                activeModDirName = chosen.dirName
                if (valveEntry != null && chosen.dirName != "valve") {
                    val valveFallbackMaps = mutableListOf<MapEntry>()
                    scanDir(valveEntry.childrenUri, "valve", "", 0, mapOut = valveFallbackMaps)
                    seenMapNames.clear()
                    scanDir(chosen.childrenUri, chosen.dirName, "", 0, mapOut = foundMaps)
                    if (foundMaps.isEmpty()) {
                        foundMaps.addAll(valveFallbackMaps)
                    }
                } else {
                    scanDir(chosen.childrenUri, chosen.dirName, "", 0, mapOut = foundMaps)
                }
            } else {
                detectedParentMods.clear()
                scanDir(rootChildrenUri, "valve", "", 0, mapOut = foundMaps)
            }

            currentCoroutineContext().ensureActive()

            val publishedIndex = Collections.unmodifiableMap(HashMap(indexedAssets))
            assetUriIndex = publishedIndex

            preloadCoreWeaponAssets(publishedIndex, wadCount, texCount, foundMaps.size)
            currentCoroutineContext().ensureActive()

            engine.refreshMod()
            val detectedTitle = engine.getModTitle().ifBlank { "Half-Life" }
            val detectedCs = engine.isCounterStrike()

            if (detectedCs) {
                foundMaps.sortWith(compareBy<MapEntry> {
                    val s = it.name.lowercase(Locale.US)
                    when {
                        s == "de_dust2.bsp" -> 0
                        s == "de_dust.bsp" -> 1
                        s == "de_inferno.bsp" -> 2
                        s == "de_nuke.bsp" -> 3
                        s == "cs_office.bsp" -> 4
                        s == "cs_italy.bsp" -> 5
                        s == "cs_assault.bsp" -> 6
                        s.startsWith("de_") -> 7
                        s.startsWith("cs_") -> 8
                        s.startsWith("as_") -> 9
                        else -> 10
                    }
                }.thenBy { it.name.lowercase(Locale.US) })
            } else {
                foundMaps.sortWith(compareBy<MapEntry> {
                    val s = it.name.lowercase(Locale.US)
                    when {
                        s == "c0a0.bsp" -> 0
                        s == "t0a0.bsp" -> 1
                        s.startsWith("c0a") -> 2
                        s.startsWith("c1a") -> 3
                        s.startsWith("c2a") -> 4
                        s.startsWith("c3a") -> 5
                        s.startsWith("c4a") -> 6
                        else -> 7
                    }
                }.thenBy { it.name.lowercase(Locale.US) })
            }

            _scanProgress.value = ScanProgress(
                phase = ScanPhase.READY,
                message = "$detectedTitle ready: ${foundMaps.size} maps, $wadCount WADs ($texCount textures)",
                progress = 1f,
                wadCount = wadCount,
                textureCount = texCount,
                mapCount = foundMaps.size,
                assetCount = publishedIndex.size
            )

            ScanResult(
                maps = foundMaps.toList(),
                mods = detectedParentMods.toList(),
                activeModDirName = activeModDirName,
                modTitle = detectedTitle,
                isCounterStrike = detectedCs,
                wadCount = wadCount,
                textureCount = texCount
            )
        } catch (ce: CancellationException) {
            throw ce
        } catch (e: Exception) {
            _scanProgress.value = ScanProgress(
                phase = ScanPhase.ERROR,
                message = "Scan failed: ${e.message ?: "Unknown error"}",
                progress = 0f
            )
            throw e
        }
    }

    suspend fun importHdPackFromUri(uri: Uri): Result<String> = withContext(Dispatchers.IO) {
        try {
            val rawName = queryDisplayName(uri).ifBlank { "hd_pack.zip" }
            val lower = rawName.lowercase(Locale.US)
            if (!lower.endsWith(".zip") && !lower.endsWith(".pk3")) {
                return@withContext Result.failure(IllegalArgumentException("Select a .zip or .pk3 HD texture pack"))
            }
            val safeName = sanitizeFileName(rawName)
            val staged = stageUriToDisk(uri, File(stageRootDir, "hd_packs"), safeName, MAX_ARCHIVE_BYTES)
                ?: return@withContext Result.failure(IllegalStateException("Could not copy HD pack (max 512 MB)"))
            engine.mountArchivePath(staged.absolutePath, isZip = true)
            Result.success(safeName)
        } catch (ce: CancellationException) {
            throw ce
        } catch (e: Exception) {
            Result.failure(e)
        }
    }

    private fun dirHasLiblistOrMapsOrPak(childrenUri: Uri): Boolean {
        val proj = arrayOf(
            DocumentsContract.Document.COLUMN_DISPLAY_NAME,
            DocumentsContract.Document.COLUMN_MIME_TYPE
        )
        try {
            contentResolver.query(childrenUri, proj, null, null, null)?.use { c ->
                while (c.moveToNext()) {
                    val name = (c.getString(0) ?: "").lowercase(Locale.US)
                    val mime = c.getString(1) ?: ""
                    if (name == "liblist.gam" || name.endsWith(".pak") ||
                        (mime == DocumentsContract.Document.MIME_TYPE_DIR && name == "maps")
                    ) {
                        return true
                    }
                }
            }
        } catch (_: Exception) {
        }
        return false
    }

    private suspend fun preloadCoreWeaponAssets(
        index: Map<String, Uri>,
        wadCount: Int,
        texCount: Int,
        mapCount: Int
    ) {
        val ordered = LinkedHashSet<String>()

        for (cfg in arrayOf("liblist.gam", "lights.rad", "titles.txt", "server.cfg", "game.cfg", "listenserver.cfg", "sound/sentences.txt", "sound/materials.txt")) {
            if (index.containsKey(cfg)) ordered.add(cfg)
        }

        for (uiFile in arrayOf(
            "resource/backgroundlayout.txt",
            "resource/gamemenu.res",
            "resource/clientscheme.res",
            "resource/trackerscheme.res",
            "sprites/hud.txt"
        )) {
            if (index.containsKey(uiFile)) ordered.add(uiFile)
        }

        val sortedKeys = index.keys.sorted()
        for (rel in sortedKeys) {
            if (rel.startsWith("resource/background/") && rel.endsWith(".tga")) ordered.add(rel)
        }
        for (rel in sortedKeys) {
            if (rel.startsWith("sprites/weapon_") && rel.endsWith(".txt")) ordered.add(rel)
        }
        for (rel in sortedKeys) {
            if (rel.startsWith("sprites/") && !rel.substring(8).contains('/') && rel.endsWith(".spr")) ordered.add(rel)
        }
        for (rel in sortedKeys) {
            if (rel.startsWith("gfx/vgui/") && rel.endsWith(".tga")) ordered.add(rel)
        }
        for (rel in sortedKeys) {
            if (rel.startsWith("sound/ui/") && (rel.endsWith(".wav") || rel.endsWith(".mp3"))) ordered.add(rel)
        }
        for (rel in sortedKeys) {
            if (rel.startsWith("models/v_") && !rel.substring(7).contains('/') && rel.endsWith(".mdl")) ordered.add(rel)
        }
        for (rel in sortedKeys) {
            if (rel.startsWith("sound/weapons/") && rel.endsWith(".wav")) ordered.add(rel)
        }
        for (rel in sortedKeys) {
            if (rel.startsWith("sound/radio/") && rel.endsWith(".wav")) ordered.add(rel)
        }

        val coreAssets = arrayOf(
            "models/v_crowbar.mdl", "models/v_crowbart.mdl",
            "models/v_9mmhandgun.mdl", "models/v_9mmhandgunt.mdl",
            "models/v_357.mdl", "models/v_357t.mdl",
            "models/v_shotgun.mdl", "models/v_shotgunt.mdl",
            "models/v_9mmar.mdl", "models/v_9mmart.mdl",
            "models/w_medkit.mdl", "models/w_medkitt.mdl",
            "models/w_battery.mdl", "models/w_batteryt.mdl",
            "models/w_9mmhandgun.mdl", "models/w_9mmhandgunt.mdl",
            "models/w_357.mdl", "models/w_357t.mdl",
            "models/w_shotgun.mdl", "models/w_shotgunt.mdl",
            "models/w_9mmar.mdl", "models/w_9mmart.mdl",
            "models/w_crowbar.mdl", "models/w_crowbart.mdl",
            "models/w_9mmclip.mdl", "models/w_9mmclipt.mdl",
            "models/w_9mmarclip.mdl", "models/w_9mmarclipt.mdl",
            "models/w_357ammobox.mdl", "models/w_357ammoboxt.mdl",
            "models/w_shotbox.mdl", "models/w_shotboxt.mdl",
            "models/w_chainammo.mdl", "models/w_chainammot.mdl",
            "models/hostage.mdl", "models/hostaget.mdl",
            "models/player/gordon/gordon.mdl", "models/player/gordon/gordont.mdl",
            "models/player/helmet/helmet.mdl", "models/player/helmet/helmett.mdl",
            "models/player/barney/barney.mdl", "models/player/barney/barneyt.mdl",
            "models/player/terror/terror.mdl", "models/player/terror/terrort.mdl",
            "models/player/urban/urban.mdl", "models/player/urban/urbant.mdl",
            "models/player/gign/gign.mdl", "models/player/gign/gignt.mdl",
            "models/player/gsg9/gsg9.mdl", "models/player/gsg9/gsg9t.mdl",
            "models/player/sas/sas.mdl", "models/player/sas/sast.mdl",
            "models/player/arctic/arctic.mdl", "models/player/arctic/arctict.mdl",
            "models/player/guerilla/guerilla.mdl", "models/player/guerilla/guerillat.mdl",
            "models/player/leet/leet.mdl", "models/player/leet/leett.mdl",
            "models/player.mdl", "models/playert.mdl",
            "sound/weapons/cbar_miss1.wav", "sound/weapons/cbar_hit1.wav",
            "sound/weapons/pl_gun3.wav", "sound/weapons/357_shot1.wav",
            "sound/weapons/sbarrel1.wav", "sound/weapons/hks1.wav",
            "sound/weapons/reload1.wav", "sound/items/smallmedkit1.wav",
            "sound/items/gunpickup2.wav", "sound/items/suitchargeok1.wav",
            "sound/items/9mmclip1.wav", "sound/items/ammopickup2.wav",
            "sound/buttons/button9.wav", "sound/buttons/button10.wav",
            "sound/debris/bustcrate1.wav", "sound/debris/bustglass1.wav",
            "sound/player/pl_pain2.wav", "sound/plats/platmove1.wav"
        )
        for (rel in coreAssets) {
            if (index.containsKey(rel)) ordered.add(rel)
        }

        val total = ordered.size.coerceAtLeast(1)
        var done = 0
        for (rel in ordered) {
            currentCoroutineContext().ensureActive()
            val uri = index[rel] ?: continue
            val data = readUriBytesBounded(uri, MAX_ASSET_BYTES)
            if (data != null && data.isNotEmpty()) {
                engine.registerExternalAsset(rel, data, true)
            }
            done++
            if (done % 12 == 0 || done == total) {
                val frac = 0.40f + 0.55f * (done.toFloat() / total.toFloat())
                _scanProgress.value = ScanProgress(
                    phase = ScanPhase.REGISTERING_ASSETS,
                    message = "Registering core assets ($done/$total)...",
                    progress = frac.coerceIn(0f, 0.98f),
                    wadCount = wadCount,
                    textureCount = texCount,
                    mapCount = mapCount,
                    assetCount = index.size
                )
            }
        }
    }

    suspend fun loadBspFromUri(uri: Uri, displayName: String? = null): Result<String> =
        withContext(Dispatchers.IO) {
            try {
                val resolvedName = displayName
                    ?: uri.getQueryParameter("name")
                    ?: queryDisplayName(uri)
                currentCoroutineContext().ensureActive()

                val bytes = if (uri.scheme == PAK_URI_SCHEME) {
                    readPakEntryBytes(uri, MAX_WAD_OR_BSP_BYTES)
                } else {
                    readUriBytesBounded(uri, MAX_WAD_OR_BSP_BYTES)
                }
                currentCoroutineContext().ensureActive()

                if (bytes == null) {
                    val fileSize = if (uri.scheme == PAK_URI_SCHEME) {
                        uri.getQueryParameter("size")?.toLongOrNull() ?: -1L
                    } else {
                        queryFileSize(uri)
                    }
                    val msg = if (fileSize > MAX_WAD_OR_BSP_BYTES) {
                        "BSP file exceeds ${MAX_WAD_OR_BSP_BYTES / (1024 * 1024)} MB limit"
                    } else {
                        "BSP file is too large (max ${MAX_WAD_OR_BSP_BYTES / (1024 * 1024)} MB) or unreadable"
                    }
                    return@withContext Result.failure(IllegalStateException(msg))
                }
                if (bytes.isEmpty()) {
                    return@withContext Result.failure(IllegalStateException("Selected file is empty"))
                }

                preloadMapAssetsFromIndex(bytes, resolvedName)
                currentCoroutineContext().ensureActive()

                val ok = engine.loadBspBytes(bytes, resolvedName)
                if (ok) {
                    Result.success(resolvedName)
                } else {
                    Result.failure(IllegalArgumentException("Not a valid GoldSrc BSP v30 file"))
                }
            } catch (ce: CancellationException) {
                throw ce
            } catch (e: Exception) {
                Result.failure(e)
            }
        }

    private suspend fun preloadMapAssetsFromIndex(bspBytes: ByteArray, bspLabel: String) {
        fun le32(ofs: Int): Int =
            (bspBytes[ofs].toInt() and 0xFF) or
                ((bspBytes[ofs + 1].toInt() and 0xFF) shl 8) or
                ((bspBytes[ofs + 2].toInt() and 0xFF) shl 16) or
                ((bspBytes[ofs + 3].toInt() and 0xFF) shl 24)

        if (bspBytes.size < 124 || le32(0) != 30) return
        currentCoroutineContext().ensureActive()

        engine.clearMapAssets()

        val index = assetUriIndex
        if (index.isEmpty()) return

        val entOfs = le32(4)
        val entLen = le32(8)
        if (entOfs < 0 || entLen <= 0 || entOfs > bspBytes.size - entLen) return

        val entText = String(bspBytes, entOfs, entLen, Charsets.ISO_8859_1).lowercase(Locale.US)
        val toLoad = LinkedHashSet<String>()

        val stemName = bspLabel.lowercase(Locale.US).substringAfterLast('/').removeSuffix(".bsp")
        if (stemName.isNotEmpty()) {
            toLoad.add("maps/$stemName.rad")
            toLoad.add("maps/$stemName.txt")
        }

        val skyRegex = Regex("\"skyname\"\\s+\"([^\"]+)\"")
        val skyName = skyRegex.find(entText)?.groupValues?.getOrNull(1) ?: "desert"
        for (suf in arrayOf("rt", "lf", "up", "dn", "ft", "bk")) {
            toLoad.add("gfx/env/${skyName}$suf.tga")
        }

        val assetRegex = Regex("\"([^\"]+\\.(?:mdl|spr|wav|mp3))\"")
        for (m in assetRegex.findAll(entText)) {
            val raw = m.groupValues[1].replace('\\', '/').trimStart('/')
            toLoad.add(raw)
            if ((raw.endsWith(".wav") || raw.endsWith(".mp3")) && !raw.startsWith("sound/") && !raw.startsWith("media/")) {
                toLoad.add("sound/$raw")
                if (raw.endsWith(".mp3")) {
                    toLoad.add("media/$raw")
                }
            }
            if (raw.endsWith(".mdl") && raw.length > 4) {
                toLoad.add(raw.substring(0, raw.length - 4) + "t.mdl")
            }
        }

        val monsterModelMap = mapOf(
            "hostage_entity" to "models/hostage.mdl",
            "monster_hostage" to "models/hostage.mdl",
            "monster_scientist" to "models/scientist.mdl",
            "monster_sitting_scientist" to "models/scientist.mdl",
            "monster_scientist_dead" to "models/scientist.mdl",
            "monster_barney" to "models/barney.mdl",
            "monster_barney_dead" to "models/barney.mdl",
            "monster_gman" to "models/gman.mdl",
            "monster_headcrab" to "models/headcrab.mdl",
            "monster_babycrab" to "models/headcrab.mdl",
            "monster_zombie" to "models/zombie.mdl",
            "monster_human_grunt" to "models/hgrunt.mdl",
            "monster_grunt_repel" to "models/hgrunt.mdl",
            "monster_hgrunt_dead" to "models/hgrunt.mdl",
            "monster_houndeye" to "models/houndeye.mdl",
            "monster_bullchicken" to "models/bullsquid.mdl",
            "monster_alien_slave" to "models/islave.mdl",
            "monster_alien_grunt" to "models/agrunt.mdl",
            "monster_human_assassin" to "models/hassassin.mdl",
            "monster_turret" to "models/turret.mdl",
            "monster_miniturret" to "models/turret.mdl",
            "monster_sentry" to "models/sentry.mdl",
            "monster_gargantua" to "models/garg.mdl"
        )
        val monsterSoundMap = mapOf(
            "models/hostage.mdl" to listOf("sound/hostage/hos1.wav", "sound/hostage/hos2.wav", "models/scientist.mdl", "models/scientistt.mdl"),
            "models/scientist.mdl" to listOf("sound/scientist/hello.wav", "sound/scientist/letsgo.wav", "sound/scientist/sci_pain1.wav", "sound/scientist/sci_die1.wav"),
            "models/barney.mdl" to listOf("sound/barney/ba_bring.wav", "sound/barney/ba_followme.wav", "sound/barney/ba_pain1.wav", "sound/barney/ba_die1.wav"),
            "models/gman.mdl" to listOf("sound/gman/gman_choose1.wav", "sound/gman/gman_choose2.wav"),
            "models/headcrab.mdl" to listOf("sound/headcrab/hc_attack1.wav", "sound/headcrab/hc_pain1.wav", "sound/headcrab/hc_die1.wav"),
            "models/zombie.mdl" to listOf("sound/zombie/zo_attack1.wav", "sound/zombie/zo_pain1.wav", "sound/zombie/zo_pain2.wav"),
            "models/hgrunt.mdl" to listOf("sound/hgrunt/gr_mgun1.wav", "sound/hgrunt/gr_pain1.wav", "sound/hgrunt/gr_die1.wav"),
            "models/houndeye.mdl" to listOf("sound/houndeye/he_blast1.wav", "sound/houndeye/he_pain1.wav", "sound/houndeye/he_die1.wav"),
            "models/bullsquid.mdl" to listOf("sound/bullchicken/bc_attack1.wav", "sound/bullchicken/bc_pain1.wav", "sound/bullchicken/bc_die1.wav"),
            "models/islave.mdl" to listOf("sound/aslave/slv_zap1.wav", "sound/aslave/slv_pain1.wav", "sound/aslave/slv_die1.wav"),
            "models/agrunt.mdl" to listOf("sound/agrunt/ag_attack1.wav", "sound/agrunt/ag_pain1.wav", "sound/agrunt/ag_die1.wav"),
            "models/turret.mdl" to listOf("sound/turret/tu_fire1.wav", "sound/turret/tu_ping.wav", "sound/turret/tu_die.wav"),
            "models/sentry.mdl" to listOf("sound/turret/tu_fire1.wav", "sound/turret/tu_ping.wav", "sound/turret/tu_die.wav"),
            "models/garg.mdl" to listOf("sound/garg/gar_attack1.wav", "sound/garg/gar_pain1.wav", "sound/garg/gar_die1.wav")
        )

        for ((cls, mdlPath) in monsterModelMap) {
            if (entText.contains("\"$cls\"")) {
                val stem = mdlPath.substring(0, mdlPath.length - 4)
                toLoad.add(mdlPath)
                toLoad.add(stem + "t.mdl")
                for (sg in 1..4) {
                    toLoad.add(stem + "0$sg.mdl")
                }
                monsterSoundMap[mdlPath]?.forEach { toLoad.add(it) }
            }
        }

        var loadedBytes = 0
        val maxBudgetBytes = 64 * 1024 * 1024
        for (rel in toLoad) {
            if (loadedBytes >= maxBudgetBytes) break
            currentCoroutineContext().ensureActive()
            val uri = index[rel] ?: continue
            val data = readUriBytesBounded(uri, MAX_ASSET_BYTES)
            if (data != null && data.isNotEmpty() && data.size <= maxBudgetBytes - loadedBytes) {
                engine.registerExternalAsset(rel, data, false)
                loadedBytes += data.size
            }
        }
    }

    private suspend fun stageUriToDisk(
        uri: Uri,
        destDir: File,
        destName: String,
        maxBytes: Long
    ): File? {
        val knownSize = queryFileSize(uri)
        if (knownSize > maxBytes) return null
        if (!destDir.exists() && !destDir.mkdirs()) return null
        val target = File(destDir, destName)
        if (knownSize > 64L && target.exists() && target.length() == knownSize) {
            return target
        }
        val tmp = File(destDir, "$destName.part")
        return try {
            var copied = 0L
            contentResolver.openInputStream(uri)?.use { input ->
                FileOutputStream(tmp).use { output ->
                    val buf = ByteArray(65536)
                    while (true) {
                        currentCoroutineContext().ensureActive()
                        val read = input.read(buf)
                        if (read <= 0) break
                        copied += read
                        if (copied > maxBytes) {
                            output.close()
                            tmp.delete()
                            return null
                        }
                        output.write(buf, 0, read)
                    }
                }
            } ?: return null
            if (copied <= 0L) {
                tmp.delete()
                return null
            }
            if (target.exists()) target.delete()
            if (tmp.renameTo(target)) target else null
        } catch (ce: CancellationException) {
            tmp.delete()
            throw ce
        } catch (_: Exception) {
            tmp.delete()
            null
        }
    }

    private fun extractPakBspEntries(pakFile: File): List<MapEntry> {
        val out = mutableListOf<MapEntry>()
        try {
            RandomAccessFile(pakFile, "r").use { raf ->
                if (raf.length() < 12L) return emptyList()
                val hdr = ByteArray(12)
                raf.readFully(hdr)
                if (hdr[0] != 'P'.code.toByte() || hdr[1] != 'A'.code.toByte() ||
                    hdr[2] != 'C'.code.toByte() || hdr[3] != 'K'.code.toByte()
                ) {
                    return emptyList()
                }
                fun le32(b: ByteArray, o: Int): Int =
                    (b[o].toInt() and 0xFF) or
                        ((b[o + 1].toInt() and 0xFF) shl 8) or
                        ((b[o + 2].toInt() and 0xFF) shl 16) or
                        ((b[o + 3].toInt() and 0xFF) shl 24)
                val dirOfs = le32(hdr, 4).toLong() and 0xFFFFFFFFL
                val dirLen = le32(hdr, 8).toLong() and 0xFFFFFFFFL
                if (dirOfs < 12L || dirLen < 64L || dirOfs + dirLen > raf.length()) return emptyList()
                val count = (dirLen / 64L).coerceAtMost(16384L).toInt()
                raf.seek(dirOfs)
                val entryBuf = ByteArray(64)
                for (i in 0 until count) {
                    raf.readFully(entryBuf)
                    var nul = 0
                    while (nul < 56 && entryBuf[nul] != 0.toByte()) nul++
                    val rawPath = String(entryBuf, 0, nul, Charsets.ISO_8859_1)
                        .replace('\\', '/')
                        .trimStart('/')
                    val lower = rawPath.lowercase(Locale.US)
                    if (!lower.startsWith("maps/") || !lower.endsWith(".bsp")) continue
                    val mapFileName = rawPath.substringAfterLast('/')
                    if (mapFileName.isEmpty()) continue
                    val fOfs = le32(entryBuf, 56).toLong() and 0xFFFFFFFFL
                    val fLen = le32(entryBuf, 60).toLong() and 0xFFFFFFFFL
                    if (fLen < 124L || fOfs + fLen > raf.length()) continue
                    val pakUri = Uri.Builder()
                        .scheme(PAK_URI_SCHEME)
                        .path(pakFile.absolutePath)
                        .appendQueryParameter("offset", fOfs.toString())
                        .appendQueryParameter("size", fLen.toString())
                        .appendQueryParameter("name", mapFileName)
                        .build()
                    out.add(MapEntry(mapFileName, pakUri, friendlyChapterLabel(mapFileName)))
                }
            }
        } catch (_: Exception) {
        }
        return out
    }

    private fun readPakEntryBytes(uri: Uri, maxBytes: Int): ByteArray? {
        val pakPath = uri.path ?: return null
        val offset = uri.getQueryParameter("offset")?.toLongOrNull() ?: return null
        val size = uri.getQueryParameter("size")?.toLongOrNull() ?: return null
        if (offset < 12L || size <= 0L || size > maxBytes.toLong()) return null
        val file = File(pakPath)
        if (!file.exists()) return null
        return try {
            RandomAccessFile(file, "r").use { raf ->
                if (offset + size > raf.length()) return null
                raf.seek(offset)
                val out = ByteArray(size.toInt())
                raf.readFully(out)
                out
            }
        } catch (_: Exception) {
            null
        }
    }

    private fun sanitizeFileName(raw: String): String {
        val cleaned = raw.replace(Regex("[^A-Za-z0-9._-]"), "_").trim('_')
        return cleaned.ifEmpty { "hd_pack.zip" }
    }

    private fun readUriBytesBounded(uri: Uri, maxBytes: Int): ByteArray? {
        val knownSize = queryFileSize(uri)
        if (knownSize > maxBytes) return null
        return try {
            contentResolver.openInputStream(uri)?.use { input ->
                val out = ByteArrayOutputStream(
                    if (knownSize > 0) knownSize.toInt().coerceAtMost(maxBytes) else 16384
                )
                val buf = ByteArray(16384)
                var total = 0
                while (true) {
                    val read = input.read(buf)
                    if (read <= 0) break
                    total += read
                    if (total > maxBytes) return null
                    out.write(buf, 0, read)
                }
                out.toByteArray()
            }
        } catch (_: Exception) {
            null
        }
    }

    private fun queryDisplayName(uri: Uri): String {
        try {
            contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { cursor ->
                if (cursor.moveToFirst()) {
                    val col = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME)
                    if (col >= 0) {
                        val name = cursor.getString(col)
                        if (!name.isNullOrBlank()) return name
                    }
                }
            }
        } catch (_: Exception) {
        }
        return uri.lastPathSegment?.substringAfterLast('/') ?: "map.bsp"
    }

    private fun queryFileSize(uri: Uri): Long {
        try {
            contentResolver.query(uri, arrayOf(OpenableColumns.SIZE), null, null, null)?.use { cursor ->
                if (cursor.moveToFirst()) {
                    val col = cursor.getColumnIndex(OpenableColumns.SIZE)
                    if (col >= 0 && !cursor.isNull(col)) {
                        return cursor.getLong(col)
                    }
                }
            }
        } catch (_: Exception) {
        }
        return -1L
    }

    companion object {
        private const val PAK_URI_SCHEME = "gsrpak"
        private const val MAX_ASSET_BYTES = 16 * 1024 * 1024
        private const val MAX_WAD_OR_BSP_BYTES = 64 * 1024 * 1024
        private const val MAX_ARCHIVE_BYTES = 512L * 1024L * 1024L

        fun friendlyModDisplayName(dirName: String): String = when (dirName.lowercase(Locale.US)) {
            "valve" -> "Half-Life"
            "cstrike" -> "Counter-Strike 1.6"
            "czero" -> "Condition Zero"
            "gearbox" -> "Opposing Force"
            "bshift" -> "Blue Shift"
            "tfc" -> "Team Fortress Classic"
            "dod" -> "Day of Defeat"
            "dmc" -> "Deathmatch Classic"
            "ricochet" -> "Ricochet"
            "svencoop" -> "Sven Co-op"
            else -> dirName.replaceFirstChar { it.uppercase(Locale.US) }
        }

        fun friendlyChapterLabel(fileName: String): String {
            val stem = fileName.lowercase(Locale.US).removeSuffix(".bsp")
            val title = when {
                stem == "de_dust2" -> "CS: Dust II"
                stem == "de_dust" -> "CS: Dust"
                stem == "de_inferno" -> "CS: Inferno"
                stem == "de_nuke" -> "CS: Nuke"
                stem == "de_train" -> "CS: Train"
                stem == "de_aztec" -> "CS: Aztec"
                stem == "de_cbble" -> "CS: Cobblestone"
                stem == "cs_office" -> "CS: Office"
                stem == "cs_italy" -> "CS: Italy"
                stem == "cs_assault" -> "CS: Assault"
                stem == "cs_militia" -> "CS: Militia"
                stem == "fy_iceworld" -> "CS: Iceworld"
                stem == "c0a0" -> "Ch.1 Black Mesa Inbound"
                stem.startsWith("c0a0") -> "Black Mesa Inbound ($stem)"
                stem == "t0a0" -> "Hazard Course (Training)"
                stem == "c1a0" -> "Ch.2 Anomalous Materials"
                stem == "c1a1" -> "Ch.3 Unforeseen Consequences"
                stem == "c1a2" -> "Ch.4 Office Complex"
                stem == "c1a3" -> "Ch.5 We've Got Hostiles"
                stem == "c1a4" -> "Ch.6 Blast Pit"
                stem == "c2a1" -> "Ch.7 Power Up"
                stem == "c2a2" -> "Ch.8 On A Rail"
                stem == "c2a3" -> "Ch.9 Apprehension"
                stem == "c2a4" -> "Ch.10 Residue Processing"
                stem == "c2a4d" -> "Ch.11 Questionable Ethics"
                stem == "c2a5" -> "Ch.12 Surface Tension"
                stem == "c3a1" -> "Ch.13 Forget About Freeman!"
                stem == "c3a2" -> "Ch.14 Lambda Core"
                stem == "c4a1" -> "Ch.15 Xen"
                stem == "c4a2" -> "Ch.16 Gonarch's Lair"
                stem == "c4a1a" -> "Ch.17 Interloper"
                stem == "c4a3" -> "Ch.18 Nihilanth"
                stem == "boot_camp" -> "MP: Boot Camp"
                stem == "crossfire" -> "MP: Crossfire"
                stem == "bounce" -> "MP: Bounce"
                stem == "datacore" -> "MP: Datacore"
                stem == "frenzy" -> "MP: Frenzy"
                stem == "rapidcore" -> "MP: Rapidcore"
                stem == "snark_pit" -> "MP: Snark Pit"
                stem == "stalkyard" -> "MP: Stalkyard"
                stem == "subtransit" -> "MP: Subtransit"
                stem == "undertow" -> "MP: Undertow"
                else -> null
            }
            return if (title != null) "$title  [$fileName]" else fileName
        }
    }
}
