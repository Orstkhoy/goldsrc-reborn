package com.goldsrcreborn.app

import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.graphics.Color
import android.graphics.Typeface
import android.net.Uri
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.provider.DocumentsContract
import android.text.InputType
import android.view.Gravity
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.View
import android.view.WindowManager
import android.view.inputmethod.EditorInfo
import android.widget.Button
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import java.io.ByteArrayOutputStream
import java.util.Locale
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger

class MainActivity : Activity(), SurfaceHolder.Callback {

    private data class MapEntry(
        val name: String,
        val fileName: String,
        val virtualPath: String,
        val uri: Uri?
    )

    private data class DocItem(
        val docId: String,
        val name: String,
        val mime: String,
        val size: Long,
        val uri: Uri
    )

    private lateinit var surfaceView: SurfaceView
    private lateinit var statusLabel: TextView
    private lateinit var fullbrightBtn: Button
    private lateinit var noclipBtn: Button
    private lateinit var crouchBtn: Button

    private var movePointerId = MotionEvent.INVALID_POINTER_ID
    private var lookPointerId = MotionEvent.INVALID_POINTER_ID
    private var moveOriginX = 0f
    private var moveOriginY = 0f
    private var lookLastX = 0f
    private var lookLastY = 0f

    private var pendingBspBytes: ByteArray? = null
    private var pendingBspName: String? = null
    private var surfaceReady = false
    private var fullbright = false
    private var noclip = false
    private var crouching = false
    private var activeConsoleDialog: AlertDialog? = null
    private var activeMapPickerDialog: AlertDialog? = null

    private val discoveredMaps = mutableListOf(
        MapEntry(
            name = "gsr_testchamber.bsp (Built-in)",
            fileName = "gsr_testchamber.bsp",
            virtualPath = "maps/gsr_testchamber.bsp",
            uri = null
        )
    )

    private val uiHandler = Handler(Looper.getMainLooper())
    private val ioExecutor: ExecutorService = Executors.newSingleThreadExecutor()
    private val scanInProgress = AtomicBoolean(false)
    private val scanGeneration = AtomicInteger(0)

    @Volatile
    private var scanStatusText: String? = null

    private val hudUpdater = object : Runnable {
        override fun run() {
            if (surfaceReady) {
                val engineNoclip = nativeIsNoclip()
                val engineFullbright = nativeIsFullbright()
                noclip = engineNoclip
                fullbright = engineFullbright
                noclipBtn.text = if (engineNoclip) "Noclip" else "Walk"
                fullbrightBtn.text = if (engineFullbright) "Bright" else "Lights"

                if (scanInProgress.get()) {
                    val progress = scanStatusText
                    if (!progress.isNullOrEmpty()) {
                        statusLabel.text = progress
                    }
                } else {
                    val status = nativeGetHudStatus()
                    if (status.isNotEmpty()) {
                        statusLabel.text = status
                    }
                }
            } else if (scanInProgress.get()) {
                val progress = scanStatusText
                if (!progress.isNullOrEmpty()) {
                    statusLabel.text = progress
                }
            }
            uiHandler.postDelayed(this, HUD_POLL_INTERVAL_MS)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)

        val root = FrameLayout(this)

        surfaceView = SurfaceView(this)
        surfaceView.holder.addCallback(this)
        surfaceView.setOnTouchListener { view, event -> handleTouch(view, event) }
        root.addView(
            surfaceView,
            FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT
            )
        )

        // Top HUD Bar
        val topBar = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.TOP or Gravity.END
            setPadding(16, 12, 16, 12)
        }

        statusLabel = TextView(this).apply {
            text = "GoldSrc Reborn v0.4.0 | Loading..."
            setTextColor(Color.WHITE)
            setBackgroundColor(Color.argb(150, 12, 14, 18))
            setPadding(14, 8, 14, 8)
            textSize = 11.5f
            maxLines = 2
        }
        val statusContainer = FrameLayout(this).apply {
            addView(
                statusLabel,
                FrameLayout.LayoutParams(
                    FrameLayout.LayoutParams.WRAP_CONTENT,
                    FrameLayout.LayoutParams.WRAP_CONTENT,
                    Gravity.START or Gravity.TOP
                )
            )
        }
        topBar.addView(
            statusContainer,
            LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f)
        )

        val btnMargin = LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.WRAP_CONTENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { leftMargin = 8 }

        val folderBtn = makeHudButton("Game Folder", Color.argb(200, 224, 120, 16)) {
            openGameFolderPicker()
        }
        topBar.addView(folderBtn, btnMargin)

        val mapsBtn = makeHudButton("Maps", Color.argb(180, 44, 62, 86)) {
            showMapPickerDialog()
        }
        topBar.addView(mapsBtn, btnMargin)

        val openBspBtn = makeHudButton("Open .bsp", Color.argb(180, 44, 62, 86)) {
            openBspPicker()
        }
        topBar.addView(openBspBtn, btnMargin)

        fullbrightBtn = makeHudButton("Lights", Color.argb(175, 42, 48, 58)) {
            val current = if (surfaceReady) nativeIsFullbright() else fullbright
            val target = !current
            fullbright = target
            fullbrightBtn.text = if (target) "Bright" else "Lights"
            nativeSetFullbright(target)
        }
        topBar.addView(fullbrightBtn, btnMargin)

        val consoleBtn = makeHudButton("~", Color.argb(195, 32, 38, 50)) {
            showConsoleDialog()
        }
        topBar.addView(consoleBtn, btnMargin)

        root.addView(
            topBar,
            FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.WRAP_CONTENT,
                Gravity.TOP
            )
        )

        // Bottom-Right Mobile Action Buttons (Walk/Noclip, Crouch, Jump)
        val actionBar = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            setPadding(20, 14, 24, 24)
        }

        val actionMargin = LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.WRAP_CONTENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { leftMargin = 12 }

        noclipBtn = makeHudButton("Walk", Color.argb(180, 42, 92, 62)) {
            val current = if (surfaceReady) nativeIsNoclip() else noclip
            val target = !current
            noclip = target
            noclipBtn.text = if (target) "Noclip" else "Walk"
            nativeSetNoclip(target)
        }
        actionBar.addView(noclipBtn, actionMargin)

        crouchBtn = makeHudButton("Crouch", Color.argb(180, 56, 60, 72)) {
            crouching = !crouching
            crouchBtn.setBackgroundColor(
                if (crouching) Color.argb(215, 224, 120, 16) else Color.argb(180, 56, 60, 72)
            )
            nativeSetCrouch(crouching)
        }
        actionBar.addView(crouchBtn, actionMargin)

        val jumpBtn = Button(this).apply {
            text = "JUMP"
            setTextColor(Color.WHITE)
            setBackgroundColor(Color.argb(210, 224, 120, 16))
            setPadding(34, 22, 34, 22)
            minWidth = 0
            minimumWidth = 0
            setOnTouchListener { _, ev ->
                when (ev.actionMasked) {
                    MotionEvent.ACTION_DOWN -> {
                        nativeSetJump(true)
                        true
                    }
                    MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                        nativeSetJump(false)
                        true
                    }
                    else -> false
                }
            }
        }
        actionBar.addView(jumpBtn, actionMargin)

        root.addView(
            actionBar,
            FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.WRAP_CONTENT,
                FrameLayout.LayoutParams.WRAP_CONTENT,
                Gravity.BOTTOM or Gravity.END
            )
        )

        setContentView(root)
        enableImmersiveMode()
    }

    override fun onDestroy() {
        uiHandler.removeCallbacks(hudUpdater)
        activeConsoleDialog?.dismiss()
        activeConsoleDialog = null
        activeMapPickerDialog?.dismiss()
        activeMapPickerDialog = null
        ioExecutor.shutdownNow()
        super.onDestroy()
    }

    private fun dp(value: Int): Int {
        return (value * resources.displayMetrics.density).toInt()
    }

    private fun makeHudButton(label: String, bgColor: Int, onClick: () -> Unit): Button {
        return Button(this).apply {
            text = label
            setTextColor(Color.WHITE)
            setBackgroundColor(bgColor)
            setPadding(18, 10, 18, 10)
            minWidth = 0
            minimumWidth = 0
            minHeight = 0
            minimumHeight = 0
            textSize = 12f
            setOnClickListener { onClick() }
        }
    }

    private fun openGameFolderPicker() {
        val intent = Intent(Intent.ACTION_OPEN_DOCUMENT_TREE).apply {
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        }
        @Suppress("DEPRECATION")
        startActivityForResult(intent, REQ_OPEN_FOLDER)
    }

    private fun openBspPicker() {
        val intent = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = "*/*"
        }
        @Suppress("DEPRECATION")
        startActivityForResult(intent, REQ_OPEN_BSP)
    }

    private fun showMapPickerDialog() {
        if (isFinishing || isDestroyed) return
        activeMapPickerDialog?.dismiss()
        val snapshot = ArrayList(discoveredMaps)
        val labels = snapshot.map { it.name }.toTypedArray()
        activeMapPickerDialog = AlertDialog.Builder(this)
            .setTitle("Select GoldSrc Map")
            .setItems(labels) { _, which ->
                if (which < 0 || which >= snapshot.size) return@setItems
                val entry = snapshot[which]
                if (entry.uri == null) {
                    nativeLoadTestchamber()
                } else {
                    loadBspFromUri(entry.uri, entry.fileName)
                }
            }
            .setNegativeButton("Cancel", null)
            .setOnDismissListener {
                activeMapPickerDialog = null
            }
            .show()
    }

    private fun showConsoleDialog() {
        if (isFinishing || isDestroyed) return
        activeConsoleDialog?.dismiss()

        val container = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(14), dp(10), dp(14), dp(6))
        }

        var lastDisplayedLog = nativeGetConsoleLog()
        val logTextView = TextView(this).apply {
            typeface = Typeface.MONOSPACE
            textSize = 11.5f
            setTextColor(Color.rgb(220, 232, 220))
            setBackgroundColor(Color.rgb(16, 18, 24))
            setPadding(dp(10), dp(8), dp(10), dp(8))
            setTextIsSelectable(true)
            text = lastDisplayedLog.ifEmpty {
                "GoldSrc Reborn v0.4.0 Console\nType 'help', 'cvarlist', 'status', 'noclip', 'cl_showpos 1', or 'map <name>'."
            }
        }

        val scrollView = ScrollView(this).apply {
            setBackgroundColor(Color.rgb(16, 18, 24))
            addView(
                logTextView,
                FrameLayout.LayoutParams(
                    FrameLayout.LayoutParams.MATCH_PARENT,
                    FrameLayout.LayoutParams.WRAP_CONTENT
                )
            )
        }
        container.addView(
            scrollView,
            LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                dp(210)
            )
        )

        val commandInput = EditText(this).apply {
            hint = "Command (e.g. status, noclip, cl_showpos 1, r_novis 1, map c1a0)"
            typeface = Typeface.MONOSPACE
            textSize = 13f
            isSingleLine = true
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
            imeOptions = EditorInfo.IME_ACTION_SEND
        }
        container.addView(
            commandInput,
            LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            ).apply { topMargin = dp(8) }
        )

        fun refreshConsoleLog(forceScroll: Boolean) {
            val latest = nativeGetConsoleLog()
            if (latest != lastDisplayedLog) {
                lastDisplayedLog = latest
                logTextView.text = latest.ifEmpty {
                    "GoldSrc Reborn v0.4.0 Console\nType 'help', 'cvarlist', 'status', 'noclip', 'cl_showpos 1', or 'map <name>'."
                }
                scrollView.post { scrollView.fullScroll(View.FOCUS_DOWN) }
            } else if (forceScroll) {
                scrollView.post { scrollView.fullScroll(View.FOCUS_DOWN) }
            }
        }

        fun submitCommand() {
            val raw = commandInput.text.toString().trim()
            if (raw.isEmpty()) return
            commandInput.setText("")
            if (!tryExecuteSafMapCommand(raw)) {
                nativeExecuteCommand(raw)
            }
            uiHandler.postDelayed({ refreshConsoleLog(forceScroll = true) }, 60L)
            uiHandler.postDelayed({ refreshConsoleLog(forceScroll = true) }, 220L)
        }

        commandInput.setOnEditorActionListener { _, actionId, event ->
            val isEnter = event != null &&
                event.keyCode == KeyEvent.KEYCODE_ENTER &&
                event.action == KeyEvent.ACTION_DOWN
            if (actionId == EditorInfo.IME_ACTION_SEND ||
                actionId == EditorInfo.IME_ACTION_DONE ||
                isEnter
            ) {
                submitCommand()
                true
            } else {
                false
            }
        }

        val dialog = AlertDialog.Builder(this)
            .setTitle("GoldSrc Console")
            .setView(container)
            .setPositiveButton("Run", null)
            .setNegativeButton("Close", null)
            .create()

        val logPoller = object : Runnable {
            override fun run() {
                if (dialog.isShowing && !isFinishing && !isDestroyed) {
                    refreshConsoleLog(forceScroll = false)
                    uiHandler.postDelayed(this, 250L)
                }
            }
        }

        dialog.setOnDismissListener {
            uiHandler.removeCallbacks(logPoller)
            if (activeConsoleDialog === dialog) {
                activeConsoleDialog = null
            }
            enableImmersiveMode()
        }

        activeConsoleDialog = dialog
        dialog.show()

        // Override positive button listener after show() so clicking "Run" keeps the console open.
        dialog.getButton(AlertDialog.BUTTON_POSITIVE)?.setOnClickListener {
            submitCommand()
        }
        scrollView.post { scrollView.fullScroll(View.FOCUS_DOWN) }
        uiHandler.postDelayed(logPoller, 250L)
    }

    private fun tryExecuteSafMapCommand(rawCommand: String): Boolean {
        if (rawCommand.contains(';')) return false
        val lower = rawCommand.lowercase(Locale.ROOT)
        if (!lower.startsWith("map ")) return false

        val arg = rawCommand.substring(4).trim().trim('"')
        if (arg.isEmpty()) return false

        val argLower = arg.lowercase(Locale.ROOT)
        if (argLower == "gsr_testchamber" || argLower == "gsr_testchamber.bsp") {
            return false
        }

        val normalizedArg = argLower.replace('\\', '/')
        val wantedWithExt = if (normalizedArg.endsWith(".bsp")) normalizedArg else "$normalizedArg.bsp"
        val wantedBaseName = wantedWithExt.substringAfterLast('/')

        val match = discoveredMaps.firstOrNull { entry ->
            entry.uri != null && (
                entry.virtualPath.lowercase(Locale.ROOT) == wantedWithExt ||
                    entry.virtualPath.lowercase(Locale.ROOT) == "maps/$wantedBaseName" ||
                    entry.fileName.lowercase(Locale.ROOT) == wantedBaseName ||
                    entry.name.lowercase(Locale.ROOT) == wantedWithExt
                )
        } ?: return false

        val matchUri = match.uri ?: return false
        nativeExecuteCommand("echo Loading SAF map: ${match.name}")
        loadBspFromUri(matchUri, match.fileName)
        return true
    }

    private fun queryChildren(treeUri: Uri, parentDocId: String): List<DocItem> {
        val childrenUri = DocumentsContract.buildChildDocumentsUriUsingTree(treeUri, parentDocId)
        val projection = arrayOf(
            DocumentsContract.Document.COLUMN_DOCUMENT_ID,
            DocumentsContract.Document.COLUMN_DISPLAY_NAME,
            DocumentsContract.Document.COLUMN_MIME_TYPE,
            DocumentsContract.Document.COLUMN_SIZE
        )
        val result = mutableListOf<DocItem>()
        try {
            contentResolver.query(childrenUri, projection, null, null, null)?.use { cursor ->
                while (cursor.moveToNext()) {
                    if (Thread.currentThread().isInterrupted) break
                    val docId = cursor.getString(0) ?: continue
                    val name = cursor.getString(1) ?: continue
                    val mime = cursor.getString(2) ?: ""
                    val size = if (cursor.isNull(3)) -1L else cursor.getLong(3)
                    val docUri = DocumentsContract.buildDocumentUriUsingTree(treeUri, docId)
                    result.add(DocItem(docId, name, mime, size, docUri))
                }
            }
        } catch (_: Exception) {
            // Skip unreadable SAF subdirectories cleanly.
        }
        return result
    }

    private fun readBytesWithCap(uri: Uri, maxBytes: Long): ByteArray? {
        return try {
            contentResolver.openInputStream(uri)?.use { input ->
                val out = ByteArrayOutputStream()
                val chunk = ByteArray(16 * 1024)
                var total = 0L
                while (true) {
                    if (Thread.currentThread().isInterrupted) return null
                    val read = input.read(chunk)
                    if (read <= 0) break
                    total += read
                    if (total > maxBytes) {
                        return null
                    }
                    out.write(chunk, 0, read)
                }
                out.toByteArray()
            }
        } catch (_: OutOfMemoryError) {
            null
        }
    }

    private fun queryDisplayName(uri: Uri): String? {
        val projection = arrayOf(DocumentsContract.Document.COLUMN_DISPLAY_NAME)
        return try {
            contentResolver.query(uri, projection, null, null, null)?.use { cursor ->
                if (cursor.moveToFirst()) cursor.getString(0) else null
            }
        } catch (_: Exception) {
            null
        }
    }

    private fun scanGameFolderTree(treeUri: Uri) {
        val generation = scanGeneration.incrementAndGet()
        scanInProgress.set(true)
        scanStatusText = "Scanning game folder..."
        statusLabel.text = scanStatusText

        ioExecutor.execute {
            try {
                val rootDocId = DocumentsContract.getTreeDocumentId(treeUri)
                var wadCount = 0
                var virtualCount = 0
                var skippedByBudget = 0
                var totalVirtualBytes = 0L
                var lastProgressMs = 0L

                val builtInMap = MapEntry(
                    name = "gsr_testchamber.bsp (Built-in)",
                    fileName = "gsr_testchamber.bsp",
                    virtualPath = "maps/gsr_testchamber.bsp",
                    uri = null
                )
                val discoveredBspList = mutableListOf<MapEntry>()
                val deferredModelsDirs = mutableListOf<Pair<String, String>>()

                fun isCancelled(): Boolean {
                    return Thread.currentThread().isInterrupted || generation != scanGeneration.get()
                }

                fun reportProgress(force: Boolean = false) {
                    val nowMs = SystemClock.uptimeMillis()
                    if (!force && nowMs - lastProgressMs < 250L) return
                    lastProgressMs = nowMs
                    val mb = totalVirtualBytes / (1024L * 1024L)
                    val msg = "Scanning... $wadCount WAD | $virtualCount assets (${mb}MB) | ${discoveredBspList.size} maps"
                    scanStatusText = msg
                    uiHandler.post {
                        if (!isFinishing && !isDestroyed && generation == scanGeneration.get()) {
                            statusLabel.text = msg
                        }
                    }
                }

                fun tryMountAsset(item: DocItem, virtualPath: String, alsoRegisterWad: Boolean) {
                    if (isCancelled()) return
                    if (item.size > MAX_SINGLE_ASSET_BYTES ||
                        (item.size > 0L && totalVirtualBytes + item.size > MAX_TOTAL_VIRTUAL_BYTES)
                    ) {
                        skippedByBudget++
                        return
                    }
                    val remaining = MAX_TOTAL_VIRTUAL_BYTES - totalVirtualBytes
                    if (remaining <= 0L) {
                        skippedByBudget++
                        return
                    }
                    val readCap = minOf(MAX_SINGLE_ASSET_BYTES, remaining)
                    val bytes = try {
                        readBytesWithCap(item.uri, readCap)
                    } catch (_: Exception) {
                        null
                    }
                    if (bytes == null) {
                        skippedByBudget++
                        return
                    }
                    // Mount WADs directly into VFS (Engine::load_bsp_memory reads VFS .wad files on demand),
                    // avoiding duplicate raw+RGBA8 WAD storage and UI-thread decoding overhead.
                    if (nativeMountVirtualFile(virtualPath, bytes)) {
                        virtualCount++
                        totalVirtualBytes += bytes.size.toLong()
                        if (alsoRegisterWad) {
                            wadCount++
                        }
                    }
                    reportProgress()
                }

                fun scanSubtree(
                    parentDocId: String,
                    relPrefix: String,
                    modTag: String,
                    depth: Int,
                    deferModels: Boolean
                ) {
                    if (isCancelled() || depth > MAX_SCAN_DEPTH) return
                    val children = queryChildren(treeUri, parentDocId)
                    val lowerPrefix = relPrefix.lowercase(Locale.ROOT)
                    val subDirs = mutableListOf<DocItem>()

                    for (item in children) {
                        if (isCancelled()) return
                        val lowerName = item.name.lowercase(Locale.ROOT)
                        if (item.mime == DocumentsContract.Document.MIME_TYPE_DIR) {
                            subDirs.add(item)
                            continue
                        }

                        val virtualPath = if (relPrefix.isEmpty()) item.name else "$relPrefix/${item.name}"
                        val lowerVirtual = virtualPath.lowercase(Locale.ROOT)

                        when {
                            lowerName.endsWith(".wad") -> {
                                tryMountAsset(item, virtualPath, alsoRegisterWad = true)
                            }
                            lowerName.endsWith(".cfg") -> {
                                tryMountAsset(item, virtualPath, alsoRegisterWad = false)
                            }
                            lowerName.endsWith(".tga") && lowerVirtual.startsWith("gfx/env/") -> {
                                tryMountAsset(item, virtualPath, alsoRegisterWad = false)
                            }
                            lowerName.endsWith(".spr") && lowerVirtual.startsWith("sprites/") -> {
                                tryMountAsset(item, virtualPath, alsoRegisterWad = false)
                            }
                            lowerName.endsWith(".mdl") && lowerVirtual.startsWith("models/") -> {
                                tryMountAsset(item, virtualPath, alsoRegisterWad = false)
                            }
                            lowerName.endsWith(".bsp") -> {
                                val displayName = if (modTag.isEmpty()) item.name else "$modTag/${item.name}"
                                discoveredBspList.add(
                                    MapEntry(
                                        name = displayName,
                                        fileName = item.name,
                                        virtualPath = virtualPath,
                                        uri = item.uri
                                    )
                                )
                                reportProgress()
                            }
                        }
                    }

                    // Prioritize small/essential directories (cfg, gfx/env, sprites, maps) before models
                    // so large model packs never crowd out skyboxes, sprites, configs, or WADs.
                    val orderedDirs = subDirs.sortedBy { dirPriority(it.name.lowercase(Locale.ROOT)) }
                    for (dir in orderedDirs) {
                        if (isCancelled()) return
                        val lowerDir = dir.name.lowercase(Locale.ROOT)
                        if (lowerDir in IGNORED_ASSET_DIRS) continue

                        val nextPrefix = if (relPrefix.isEmpty()) dir.name else "$relPrefix/${dir.name}"
                        if (deferModels && lowerPrefix.isEmpty() && lowerDir == "models") {
                            deferredModelsDirs.add(dir.docId to nextPrefix)
                            continue
                        }

                        val shouldDescend = when {
                            lowerPrefix.isEmpty() -> lowerDir in ASSET_ROOT_DIRS
                            lowerPrefix == "gfx" -> lowerDir == "env"
                            lowerPrefix.startsWith("gfx/env") -> true
                            lowerPrefix.startsWith("sprites") -> true
                            lowerPrefix.startsWith("models") -> true
                            lowerPrefix.startsWith("maps") -> true
                            lowerPrefix.startsWith("cfg") -> true
                            else -> false
                        }
                        if (shouldDescend) {
                            scanSubtree(dir.docId, nextPrefix, modTag, depth + 1, deferModels = false)
                        }
                    }
                }

                nativeClearRegisteredWads()
                nativeClearVirtualFiles()

                val rootChildren = queryChildren(treeUri, rootDocId)
                val rootDirs = rootChildren.filter { it.mime == DocumentsContract.Document.MIME_TYPE_DIR }
                val rootFiles = rootChildren.filter { it.mime != DocumentsContract.Document.MIME_TYPE_DIR }

                val rootHasModContent = rootFiles.any {
                    val lower = it.name.lowercase(Locale.ROOT)
                    lower.endsWith(".wad") || lower.endsWith(".cfg") || lower.endsWith(".bsp")
                } || rootDirs.any {
                    it.name.lowercase(Locale.ROOT) in ASSET_ROOT_DIRS
                }

                val modSubdirs = rootDirs
                    .filter { dir ->
                        val lower = dir.name.lowercase(Locale.ROOT)
                        if (lower in KNOWN_MOD_DIRS) {
                            true
                        } else {
                            !rootHasModContent && lower !in ASSET_ROOT_DIRS && lower !in IGNORED_ASSET_DIRS
                        }
                    }
                    .sortedWith(
                        compareBy<DocItem> { modPriority(it.name.lowercase(Locale.ROOT)) }
                            .thenBy { it.name.lowercase(Locale.ROOT) }
                    )

                val modDirIds = modSubdirs.map { it.docId }.toSet()

                // 1. Scan root files and asset subdirs if user picked a mod dir directly (e.g. valve/).
                if (rootHasModContent) {
                    for (item in rootFiles) {
                        if (isCancelled()) break
                        val lowerName = item.name.lowercase(Locale.ROOT)
                        when {
                            lowerName.endsWith(".wad") -> tryMountAsset(item, item.name, alsoRegisterWad = true)
                            lowerName.endsWith(".cfg") -> tryMountAsset(item, item.name, alsoRegisterWad = false)
                            lowerName.endsWith(".bsp") -> {
                                discoveredBspList.add(
                                    MapEntry(
                                        name = item.name,
                                        fileName = item.name,
                                        virtualPath = "maps/${item.name}",
                                        uri = item.uri
                                    )
                                )
                            }
                        }
                    }

                    val rootAssetDirs = rootDirs
                        .filter { it.docId !in modDirIds && it.name.lowercase(Locale.ROOT) in ASSET_ROOT_DIRS }
                        .sortedBy { dirPriority(it.name.lowercase(Locale.ROOT)) }
                    for (dir in rootAssetDirs) {
                        if (isCancelled()) break
                        if (dir.name.lowercase(Locale.ROOT) == "models") {
                            deferredModelsDirs.add(dir.docId to dir.name)
                        } else {
                            scanSubtree(dir.docId, dir.name, modTag = "", depth = 1, deferModels = false)
                        }
                    }
                }

                // 2. Scan nested mod folders (valve first, then cstrike / expansions so mods override valve).
                val tagMods = modSubdirs.size > 1
                for (modDir in modSubdirs) {
                    if (isCancelled()) break
                    val modTag = if (tagMods) modDir.name else ""
                    scanSubtree(modDir.docId, relPrefix = "", modTag = modTag, depth = 1, deferModels = true)
                }

                // 3. Scan deferred models/ directories across all mods within remaining 96MB budget.
                for ((modelsDocId, modelsPrefix) in deferredModelsDirs) {
                    if (isCancelled()) break
                    scanSubtree(modelsDocId, modelsPrefix, modTag = "", depth = 2, deferModels = false)
                }

                if (isCancelled()) return@execute

                // Execute startup configs (config.cfg / autoexec.cfg) mounted from SAF.
                nativeExecStartupConfigs()

                discoveredBspList.sortBy { it.name.lowercase(Locale.ROOT) }
                val finalMaps = mutableListOf(builtInMap)
                finalMaps.addAll(discoveredBspList)

                val totalMb = totalVirtualBytes / (1024L * 1024L)
                val budgetNote = if (skippedByBudget > 0) " ($skippedByBudget skipped: 96MB cap)" else ""
                val summary = "Mounted $wadCount WAD, $virtualCount assets (${totalMb}MB), ${discoveredBspList.size} map(s)$budgetNote"

                uiHandler.post {
                    if (isFinishing || isDestroyed || generation != scanGeneration.get()) return@post
                    discoveredMaps.clear()
                    discoveredMaps.addAll(finalMaps)
                    scanStatusText = null
                    scanInProgress.set(false)
                    if (surfaceReady) {
                        val hud = nativeGetHudStatus()
                        if (hud.isNotEmpty()) {
                            statusLabel.text = hud
                        }
                    }
                    Toast.makeText(this, summary, Toast.LENGTH_LONG).show()
                    if (finalMaps.size > 1) {
                        showMapPickerDialog()
                    }
                }
            } catch (e: Exception) {
                uiHandler.post {
                    if (isFinishing || isDestroyed || generation != scanGeneration.get()) return@post
                    scanStatusText = null
                    scanInProgress.set(false)
                    Toast.makeText(this, "Folder scan failed: ${e.message}", Toast.LENGTH_LONG).show()
                }
            } finally {
                if (generation == scanGeneration.get()) {
                    scanInProgress.set(false)
                }
            }
        }
    }

    private fun dirPriority(lowerDirName: String): Int {
        return when (lowerDirName) {
            "cfg" -> 0
            "gfx" -> 1
            "env" -> 1
            "sprites" -> 2
            "maps" -> 3
            "models" -> 4
            else -> 5
        }
    }

    private fun modPriority(lowerModName: String): Int {
        return when (lowerModName) {
            "valve" -> 0
            "valve_hd" -> 1
            else -> 2
        }
    }

    private fun loadBspFromUri(uri: Uri, name: String) {
        ioExecutor.execute {
            try {
                val bytes = readBytesWithCap(uri, MAX_BSP_BYTES)
                uiHandler.post {
                    if (isFinishing || isDestroyed) return@post
                    if (bytes == null || bytes.isEmpty()) {
                        Toast.makeText(
                            this,
                            "Selected file is empty or exceeds ${MAX_BSP_BYTES / (1024 * 1024)} MB limit",
                            Toast.LENGTH_LONG
                        ).show()
                        return@post
                    }
                    if (surfaceReady) {
                        applyBspBytes(bytes, name)
                    } else {
                        pendingBspBytes = bytes
                        pendingBspName = name
                    }
                }
            } catch (e: Exception) {
                uiHandler.post {
                    if (!isFinishing && !isDestroyed) {
                        Toast.makeText(this, "Failed reading file: ${e.message}", Toast.LENGTH_LONG).show()
                    }
                }
            }
        }
    }

    @Deprecated("Deprecated in Java")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        @Suppress("DEPRECATION")
        super.onActivityResult(requestCode, resultCode, data)
        if (resultCode != RESULT_OK) return
        val uri: Uri = data?.data ?: return

        if (requestCode == REQ_OPEN_BSP) {
            val name = queryDisplayName(uri)
                ?: uri.lastPathSegment?.substringAfterLast('/')?.substringAfterLast(':')
                ?: "map.bsp"
            loadBspFromUri(uri, name)
        } else if (requestCode == REQ_OPEN_FOLDER) {
            try {
                contentResolver.takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION)
            } catch (_: Exception) {
            }
            scanGameFolderTree(uri)
        }
    }

    private fun applyBspBytes(bytes: ByteArray, name: String) {
        val ok = nativeLoadBspBytes(bytes, name)
        if (!ok) {
            Toast.makeText(this, "Not a valid GoldSrc BSP v30 file", Toast.LENGTH_LONG).show()
        }
    }

    private fun handleTouch(view: View, event: MotionEvent): Boolean {
        val halfW = view.width * 0.5f
        val actionIdx = event.actionIndex

        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN -> {
                val id = event.getPointerId(actionIdx)
                val x = event.getX(actionIdx)
                val y = event.getY(actionIdx)
                if (x < halfW && movePointerId == MotionEvent.INVALID_POINTER_ID) {
                    movePointerId = id
                    moveOriginX = x
                    moveOriginY = y
                } else if (lookPointerId == MotionEvent.INVALID_POINTER_ID) {
                    lookPointerId = id
                    lookLastX = x
                    lookLastY = y
                }
            }
            MotionEvent.ACTION_MOVE -> {
                for (i in 0 until event.pointerCount) {
                    val id = event.getPointerId(i)
                    val x = event.getX(i)
                    val y = event.getY(i)
                    if (id == movePointerId) {
                        val strafe = ((x - moveOriginX) / 130f).coerceIn(-1f, 1f)
                        val forward = ((moveOriginY - y) / 130f).coerceIn(-1f, 1f)
                        nativeSetMoveInput(forward, strafe)
                    } else if (id == lookPointerId) {
                        val dx = x - lookLastX
                        val dy = y - lookLastY
                        lookLastX = x
                        lookLastY = y
                        nativeOnTouchDrag(dx, dy)
                    }
                }
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_POINTER_UP, MotionEvent.ACTION_CANCEL -> {
                val id = event.getPointerId(actionIdx)
                if (id == movePointerId || event.actionMasked == MotionEvent.ACTION_CANCEL) {
                    movePointerId = MotionEvent.INVALID_POINTER_ID
                    nativeSetMoveInput(0f, 0f)
                }
                if (id == lookPointerId || event.actionMasked == MotionEvent.ACTION_CANCEL) {
                    lookPointerId = MotionEvent.INVALID_POINTER_ID
                }
            }
        }
        return true
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) {
            enableImmersiveMode()
        }
    }

    @Suppress("DEPRECATION")
    private fun enableImmersiveMode() {
        window.decorView.systemUiVisibility = (
            View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                or View.SYSTEM_UI_FLAG_FULLSCREEN
                or View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                or View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                or View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                or View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
            )
    }

    override fun surfaceCreated(holder: SurfaceHolder) {
        val baseDir = getExternalFilesDir(null)?.absolutePath ?: filesDir.absolutePath
        val rect = holder.surfaceFrame
        surfaceReady = nativeStart(
            holder.surface,
            baseDir,
            "valve",
            rect.width().coerceAtLeast(1),
            rect.height().coerceAtLeast(1)
        )
        val bytes = pendingBspBytes
        val name = pendingBspName
        if (surfaceReady && bytes != null && name != null) {
            pendingBspBytes = null
            pendingBspName = null
            applyBspBytes(bytes, name)
        }
        uiHandler.removeCallbacks(hudUpdater)
        uiHandler.post(hudUpdater)
    }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
        nativeResize(width, height)
    }

    override fun surfaceDestroyed(holder: SurfaceHolder) {
        uiHandler.removeCallbacks(hudUpdater)
        surfaceReady = false
        nativeStop()
    }

    private external fun nativeStart(surface: Surface, basePath: String, gameDir: String, width: Int, height: Int): Boolean
    private external fun nativeResize(width: Int, height: Int)
    private external fun nativeOnTouchDrag(dx: Float, dy: Float)
    private external fun nativeSetMoveInput(forward: Float, strafe: Float)
    private external fun nativeSetJump(pressed: Boolean)
    private external fun nativeSetCrouch(enabled: Boolean)
    private external fun nativeSetNoclip(enabled: Boolean)
    private external fun nativeSetFullbright(enabled: Boolean)
    private external fun nativeRegisterWadBytes(bytes: ByteArray): Int
    private external fun nativeClearRegisteredWads()
    private external fun nativeMountVirtualFile(virtualPath: String, bytes: ByteArray): Boolean
    private external fun nativeClearVirtualFiles()
    private external fun nativeExecStartupConfigs()
    private external fun nativeExecuteCommand(command: String)
    private external fun nativeGetConsoleLog(): String
    private external fun nativeGetHudStatus(): String
    private external fun nativeIsNoclip(): Boolean
    private external fun nativeIsFullbright(): Boolean
    private external fun nativeLoadTestchamber()
    private external fun nativeLoadBspBytes(bytes: ByteArray, name: String): Boolean
    private external fun nativeGetFps(): Int
    private external fun nativeGetSpeedUps(): Int
    private external fun nativeStop()

    companion object {
        private const val REQ_OPEN_BSP = 1001
        private const val REQ_OPEN_FOLDER = 1002
        private const val HUD_POLL_INTERVAL_MS = 350L
        private const val MAX_SCAN_DEPTH = 8
        private const val MAX_SINGLE_ASSET_BYTES = 16L * 1024L * 1024L
        private const val MAX_TOTAL_VIRTUAL_BYTES = 96L * 1024L * 1024L
        private const val MAX_BSP_BYTES = 128L * 1024L * 1024L

        private val ASSET_ROOT_DIRS = setOf("gfx", "sprites", "models", "maps", "cfg")
        private val KNOWN_MOD_DIRS = setOf(
            "valve", "valve_hd",
            "cstrike", "cstrike_hd",
            "czero", "gearbox", "bshift",
            "tfc", "dod", "dmc", "ricochet", "svencoop", "hl", "hl1"
        )
        private val IGNORED_ASSET_DIRS = setOf(
            "sound", "media", "save", "logs",
            "dlls", "cl_dlls", "demos", "logos",
            "screenshots", "platform", "bin", "gldrv",
            "resource", "reslists", "cached", "overviews", "events"
        )

        init {
            System.loadLibrary("goldsrc_reborn_android")
        }
    }
}
