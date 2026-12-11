package com.goldsrcreborn.app

import android.app.Activity
import android.app.AlertDialog
import android.content.Context
import android.content.Intent
import android.graphics.Color
import android.net.Uri
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.provider.DocumentsContract
import android.provider.OpenableColumns
import android.view.Gravity
import android.view.MotionEvent
import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.View
import android.view.WindowManager
import android.widget.Button
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.SeekBar
import android.widget.Switch
import android.widget.TextView
import android.widget.Toast
import java.io.ByteArrayOutputStream
import java.util.Collections
import java.util.Locale
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicLong

class MainActivity : Activity(), SurfaceHolder.Callback {

    private data class MapEntry(val name: String, val uri: Uri?)

    private lateinit var surfaceView: SurfaceView
    private lateinit var statusLabel: TextView
    private lateinit var noclipBtn: Button
    private lateinit var crouchBtn: Button
    private lateinit var useBtn: Button

    private var activeDialog: AlertDialog? = null

    private var movePointerId = MotionEvent.INVALID_POINTER_ID
    private var lookPointerId = MotionEvent.INVALID_POINTER_ID
    private var moveOriginX = 0f
    private var moveOriginY = 0f
    private var lookLastX = 0f
    private var lookLastY = 0f

    private var surfaceReady = false
    private var noclip = false
    private var crouching = false
    private var activeMapUri: Uri? = null
    private var activeMapName = "gsr_testchamber.bsp"
    private var mapReloadNeededOnSurface = false
    private var pendingMapLoadGen = 0L

    // Persisted GoldSrc Options (classic Half-Life / Xash3D CVars)
    private var optFov = 90
    private var optSensitivity = 1.0f
    private var optInvertY = false
    private var optOverbright = 1.85f
    private var optGravity = 800
    private var optMaxSpeed = 320
    private var optFullbright = false
    private var optPvs = true
    private var optSkybox = true
    private var optShowPos = true
    private var optVolume = 0.80f
    private var optMute = false
    private var optFootsteps = true
    private var optHudDraw = true
    private var optCrosshair = true
    private var optDrawViewmodel = true
    private var optPlayerName = "Freeman"

    private val discoveredMaps = mutableListOf<MapEntry>(
        MapEntry("gsr_testchamber.bsp (Built-in)", null)
    )
    @Volatile
    private var assetUriIndex: Map<String, Uri> = emptyMap()

    private val ioExecutor: ExecutorService = Executors.newSingleThreadExecutor()
    private val scanGen = AtomicLong(0L)
    private val mapLoadGen = AtomicLong(0L)

    private val hudHandler = Handler(Looper.getMainLooper())
    private val hudUpdater = object : Runnable {
        override fun run() {
            if (isFinishing || isDestroyed) return
            if (surfaceReady) {
                statusLabel.visibility = if (optShowPos) View.VISIBLE else View.GONE
                if (optShowPos) {
                    val fps = nativeGetFps()
                    val speed = nativeGetSpeedUps()
                    val mode = if (noclip) "NOCLIP" else "WALK"
                    statusLabel.text = "$activeMapName • $mode • ${fps} FPS • ${speed} ups"
                }
                val nearUsable = nativeHasNearbyUsable()
                useBtn.setBackgroundColor(
                    if (nearUsable) Color.argb(230, 48, 170, 96) else Color.argb(180, 56, 66, 82)
                )
            }
            hudHandler.postDelayed(this, 350L)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        loadSavedOptions()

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
            setPadding(18, 12, 18, 12)
        }

        statusLabel = TextView(this).apply {
            text = "GoldSrc Reborn v0.8.0 [Vulkan]"
            setTextColor(Color.WHITE)
            setBackgroundColor(Color.argb(145, 12, 14, 18))
            setPadding(14, 10, 14, 10)
            textSize = 12f
        }
        topBar.addView(statusLabel)

        val btnMargin = LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.WRAP_CONTENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { leftMargin = 10 }

        topBar.addView(makeHudButton("Game Folder", Color.argb(200, 224, 120, 16)) {
            openGameFolderPicker()
        }, btnMargin)

        topBar.addView(makeHudButton("Maps", Color.argb(180, 44, 62, 86)) {
            showMapPickerDialog()
        }, btnMargin)

        topBar.addView(makeHudButton("Open .bsp", Color.argb(180, 44, 62, 86)) {
            openBspPicker()
        }, btnMargin)

        topBar.addView(makeHudButton("MP", Color.argb(200, 34, 118, 168)) {
            showMultiplayerDialog()
        }, btnMargin)

        topBar.addView(makeHudButton("Console", Color.argb(180, 74, 52, 92)) {
            showConsoleDialog()
        }, btnMargin)

        topBar.addView(makeHudButton("Options", Color.argb(190, 46, 56, 68)) {
            showOptionsDialog()
        }, btnMargin)

        root.addView(
            topBar,
            FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.WRAP_CONTENT,
                FrameLayout.LayoutParams.WRAP_CONTENT,
                Gravity.TOP or Gravity.END
            )
        )

        // Bottom-Right Mobile Action Cluster:
        // Top combat row (WEP, RLD, FIRE) + bottom movement row (Walk, Crouch, USE, JUMP)
        val actionCluster = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.END
            setPadding(20, 10, 24, 22)
        }

        val combatRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.END
            setPadding(0, 0, 0, 12)
        }

        val wepBtn = makeHudButton("WEP", Color.argb(190, 62, 74, 96)) {
            nativeCycleWeapon()
        }
        combatRow.addView(wepBtn, btnMargin)

        val rldBtn = makeHudButton("RLD", Color.argb(190, 74, 86, 62)) {
            nativeTriggerReload()
        }
        combatRow.addView(rldBtn, btnMargin)

        val fireBtn = Button(this).apply {
            text = "FIRE"
            setTextColor(Color.WHITE)
            setBackgroundColor(Color.argb(225, 206, 46, 36))
            setPadding(36, 22, 36, 22)
            setOnTouchListener { _, ev ->
                when (ev.actionMasked) {
                    MotionEvent.ACTION_DOWN -> { nativeSetFire(true); true }
                    MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> { nativeSetFire(false); true }
                    else -> false
                }
            }
        }
        combatRow.addView(fireBtn, btnMargin)
        actionCluster.addView(combatRow)

        val actionBar = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.END
        }

        noclipBtn = makeHudButton("Walk", Color.argb(180, 42, 92, 62)) {
            noclip = !noclip
            noclipBtn.text = if (noclip) "Noclip" else "Walk"
            nativeSetNoclip(noclip)
        }
        actionBar.addView(noclipBtn, btnMargin)

        crouchBtn = makeHudButton("Crouch", Color.argb(180, 56, 60, 72)) {
            crouching = !crouching
            crouchBtn.setBackgroundColor(
                if (crouching) Color.argb(215, 224, 120, 16) else Color.argb(180, 56, 60, 72)
            )
            nativeSetCrouch(crouching)
        }
        actionBar.addView(crouchBtn, btnMargin)

        useBtn = Button(this).apply {
            text = "USE"
            setTextColor(Color.WHITE)
            setBackgroundColor(Color.argb(180, 56, 66, 82))
            setPadding(28, 22, 28, 22)
            setOnTouchListener { _, ev ->
                when (ev.actionMasked) {
                    MotionEvent.ACTION_DOWN -> { nativeSetUse(true); true }
                    MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> { nativeSetUse(false); true }
                    else -> false
                }
            }
        }
        actionBar.addView(useBtn, btnMargin)

        val jumpBtn = Button(this).apply {
            text = "JUMP"
            setTextColor(Color.WHITE)
            setBackgroundColor(Color.argb(210, 224, 120, 16))
            setPadding(34, 22, 34, 22)
            setOnTouchListener { _, ev ->
                when (ev.actionMasked) {
                    MotionEvent.ACTION_DOWN -> { nativeSetJump(true); true }
                    MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> { nativeSetJump(false); true }
                    else -> false
                }
            }
        }
        actionBar.addView(jumpBtn, btnMargin)
        actionCluster.addView(actionBar)

        root.addView(
            actionCluster,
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
        activeDialog?.dismiss()
        activeDialog = null
        hudHandler.removeCallbacksAndMessages(null)
        ioExecutor.shutdownNow()
        super.onDestroy()
    }

    private fun showManagedDialog(builder: AlertDialog.Builder) {
        if (isFinishing || isDestroyed) return
        activeDialog?.dismiss()
        val dialog = builder.create()
        dialog.setOnDismissListener {
            if (activeDialog === dialog) {
                activeDialog = null
            }
        }
        activeDialog = dialog
        dialog.show()
    }

    private fun loadSavedOptions() {
        val prefs = getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
        optFov = prefs.getInt("default_fov", 90).coerceIn(60, 120)
        optSensitivity = prefs.getFloat("sensitivity", 1.0f).coerceIn(0.2f, 4.0f)
        optInvertY = prefs.getBoolean("m_invert_y", false)
        optOverbright = prefs.getFloat("r_overbright", 1.85f).coerceIn(1.0f, 2.5f)
        optGravity = prefs.getInt("sv_gravity", 800).coerceIn(100, 1200)
        optMaxSpeed = prefs.getInt("sv_maxspeed", 320).coerceIn(150, 600)
        optFullbright = prefs.getBoolean("r_fullbright", false)
        optPvs = prefs.getBoolean("r_pvs", true)
        optSkybox = prefs.getBoolean("r_skybox", true)
        optShowPos = prefs.getBoolean("cl_showpos", true)
        optVolume = prefs.getFloat("volume", 0.80f).coerceIn(0.0f, 1.0f)
        optMute = prefs.getBoolean("snd_mute", false)
        optFootsteps = prefs.getBoolean("snd_footsteps", true)
        optHudDraw = prefs.getBoolean("hud_draw", true)
        optCrosshair = prefs.getBoolean("crosshair", true)
        optDrawViewmodel = prefs.getBoolean("r_drawviewmodel", true)
        optPlayerName = prefs.getString("player_name", "Freeman") ?: "Freeman"
    }

    private fun saveAndApplyAllOptions() {
        getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE).edit()
            .putInt("default_fov", optFov)
            .putFloat("sensitivity", optSensitivity)
            .putBoolean("m_invert_y", optInvertY)
            .putFloat("r_overbright", optOverbright)
            .putInt("sv_gravity", optGravity)
            .putInt("sv_maxspeed", optMaxSpeed)
            .putBoolean("r_fullbright", optFullbright)
            .putBoolean("r_pvs", optPvs)
            .putBoolean("r_skybox", optSkybox)
            .putBoolean("cl_showpos", optShowPos)
            .putFloat("volume", optVolume)
            .putBoolean("snd_mute", optMute)
            .putBoolean("snd_footsteps", optFootsteps)
            .putBoolean("hud_draw", optHudDraw)
            .putBoolean("crosshair", optCrosshair)
            .putBoolean("r_drawviewmodel", optDrawViewmodel)
            .putString("player_name", optPlayerName)
            .apply()

        if (surfaceReady) {
            val safeName = optPlayerName.replace("\"", "").trim().ifEmpty { "Freeman" }
            val cmd = String.format(
                Locale.US,
                "default_fov %d; sensitivity %.2f; m_invert_y %d; r_overbright %.2f; sv_gravity %d; sv_maxspeed %d; r_fullbright %d; r_pvs %d; r_skybox %d; cl_showpos %d; volume %.2f; snd_mute %d; snd_footsteps %d; hud_draw %d; crosshair %d; r_drawviewmodel %d; name \"%s\"",
                optFov,
                optSensitivity,
                if (optInvertY) 1 else 0,
                optOverbright,
                optGravity,
                optMaxSpeed,
                if (optFullbright) 1 else 0,
                if (optPvs) 1 else 0,
                if (optSkybox) 1 else 0,
                if (optShowPos) 1 else 0,
                optVolume,
                if (optMute) 1 else 0,
                if (optFootsteps) 1 else 0,
                if (optHudDraw) 1 else 0,
                if (optCrosshair) 1 else 0,
                if (optDrawViewmodel) 1 else 0,
                safeName
            )
            nativeExecuteCommand(cmd)
        }
    }

    private fun showOptionsDialog() {
        val scroll = ScrollView(this)
        val container = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(42, 24, 42, 24)
        }
        scroll.addView(container)

        fun addSection(title: String) {
            container.addView(TextView(this).apply {
                text = title
                setTextColor(Color.rgb(240, 150, 32))
                textSize = 14f
                setPadding(0, 18, 0, 6)
            })
        }

        fun addSlider(
            label: String,
            minVal: Int,
            maxVal: Int,
            initial: Int,
            format: (Int) -> String,
            onChange: (Int) -> Unit
        ) {
            val tv = TextView(this).apply {
                text = "$label: ${format(initial)}"
                textSize = 13f
                setPadding(0, 8, 0, 2)
            }
            val bar = SeekBar(this).apply {
                max = maxVal - minVal
                progress = (initial - minVal).coerceIn(0, maxVal - minVal)
                setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                    override fun onProgressChanged(sb: SeekBar?, progress: Int, fromUser: Boolean) {
                        val v = minVal + progress
                        tv.text = "$label: ${format(v)}"
                        onChange(v)
                    }
                    override fun onStartTrackingTouch(sb: SeekBar?) {}
                    override fun onStopTrackingTouch(sb: SeekBar?) {
                        saveAndApplyAllOptions()
                    }
                })
            }
            container.addView(tv)
            container.addView(bar)
        }

        fun addSwitch(label: String, initial: Boolean, onChange: (Boolean) -> Unit) {
            val sw = Switch(this).apply {
                text = label
                isChecked = initial
                setPadding(0, 10, 0, 10)
                setOnCheckedChangeListener { _, checked ->
                    onChange(checked)
                    saveAndApplyAllOptions()
                }
            }
            container.addView(sw)
        }

        addSection("VIDEO & RENDERING")
        addSlider("Field of View (default_fov)", 60, 120, optFov, { "${it}°" }) { optFov = it }
        addSlider(
            "Brightness / Overbright (r_overbright)",
            100, 250, (optOverbright * 100f).toInt(),
            { String.format(Locale.US, "%.2fx", it / 100f) }
        ) { optOverbright = it / 100f }
        addSwitch("Fullbright Mode (r_fullbright)", optFullbright) { optFullbright = it }
        addSwitch("BSP PVS Room Culling (r_pvs)", optPvs) { optPvs = it }
        addSwitch("6-Sided Skybox (r_skybox)", optSkybox) { optSkybox = it }
        addSwitch("2D GoldSrc HUD (hud_draw)", optHudDraw) { optHudDraw = it }
        addSwitch("Center Crosshair (crosshair)", optCrosshair) { optCrosshair = it }
        addSwitch("3D Weapon Viewmodel (r_drawviewmodel)", optDrawViewmodel) { optDrawViewmodel = it }
        addSwitch("Show FPS & Speed HUD (cl_showpos)", optShowPos) { optShowPos = it }

        addSection("CONTROLS & PHYSICS")
        addSlider(
            "Look Sensitivity (sensitivity)",
            20, 400, (optSensitivity * 100f).toInt(),
            { String.format(Locale.US, "%.2fx", it / 100f) }
        ) { optSensitivity = it / 100f }
        addSwitch("Invert Look Y (m_invert_y)", optInvertY) { optInvertY = it }
        addSlider("Gravity (sv_gravity)", 100, 1200, optGravity, { "$it" }) { optGravity = it }
        addSlider("Max Walk Speed (sv_maxspeed)", 150, 600, optMaxSpeed, { "$it ups" }) { optMaxSpeed = it }

        addSection("AUDIO (3D SPATIAL MIXER)")
        addSlider(
            "Master Volume (volume)",
            0, 100, (optVolume * 100f).toInt(),
            { "$it%" }
        ) { optVolume = it / 100f }
        addSwitch("Mute Audio (snd_mute)", optMute) { optMute = it }
        addSwitch("Footstep & Movement Audio (snd_footsteps)", optFootsteps) { optFootsteps = it }

        showManagedDialog(
            AlertDialog.Builder(this)
                .setTitle("GoldSrc Options")
                .setView(scroll)
                .setNeutralButton("Reset Defaults") { _, _ ->
                    optFov = 90
                    optSensitivity = 1.0f
                    optInvertY = false
                    optOverbright = 1.85f
                    optGravity = 800
                    optMaxSpeed = 320
                    optFullbright = false
                    optPvs = true
                    optSkybox = true
                    optShowPos = true
                    optVolume = 0.80f
                    optMute = false
                    optFootsteps = true
                    optHudDraw = true
                    optCrosshair = true
                    optDrawViewmodel = true
                    saveAndApplyAllOptions()
                    Toast.makeText(this, "Options reset to GoldSrc defaults", Toast.LENGTH_SHORT).show()
                }
                .setPositiveButton("Close") { _, _ -> saveAndApplyAllOptions() }
        )
    }

    private fun makeHudButton(label: String, bgColor: Int, onClick: () -> Unit): Button {
        return Button(this).apply {
            text = label
            setTextColor(Color.WHITE)
            setBackgroundColor(bgColor)
            setPadding(16, 10, 16, 10)
            textSize = 12f
            setOnClickListener { onClick() }
        }
    }

    private fun showMultiplayerDialog() {
        val status = if (surfaceReady) nativeGetMpStatus() else "Offline"
        val items = arrayOf(
            "Host LAN Game (UDP 27015)",
            "Scan LAN Servers",
            "Direct Connect (IP:Port)",
            "Send Chat Message",
            "Toggle Scoreboard",
            "Player Name: $optPlayerName",
            "Disconnect"
        )
        AlertDialog.Builder(this)
            .setTitle("Multiplayer • $status")
            .setItems(items) { _, which ->
                when (which) {
                    0 -> {
                        nativeExecuteCommand("host 27015")
                        Toast.makeText(this, "Hosting LAN server on UDP 27015!", Toast.LENGTH_LONG).show()
                    }
                    1 -> {
                        nativeExecuteCommand("lan_scan")
                        Toast.makeText(this, "Scanning LAN for servers...", Toast.LENGTH_SHORT).show()
                        hudHandler.postDelayed({ showLanBrowserDialog() }, 850L)
                    }
                    2 -> {
                        val ipInput = EditText(this).apply {
                            hint = "e.g. 192.168.1.42:27015"
                            setSingleLine(true)
                        }
                        AlertDialog.Builder(this)
                            .setTitle("Direct Connect (LAN / Non-VAC)")
                            .setView(ipInput)
                            .setPositiveButton("Connect") { _, _ ->
                                val addr = ipInput.text.toString().trim()
                                if (addr.isNotEmpty()) {
                                    nativeExecuteCommand("connect $addr")
                                    Toast.makeText(this, "Connecting to $addr...", Toast.LENGTH_SHORT).show()
                                }
                            }
                            .setNegativeButton("Cancel", null)
                            .show()
                    }
                    3 -> {
                        val chatInput = EditText(this).apply {
                            hint = "Type message..."
                            setSingleLine(true)
                        }
                        AlertDialog.Builder(this)
                            .setTitle("Multiplayer Chat")
                            .setView(chatInput)
                            .setPositiveButton("Send") { _, _ ->
                                val txt = chatInput.text.toString().trim()
                                if (txt.isNotEmpty()) {
                                    nativeExecuteCommand("say $txt")
                                }
                            }
                            .setNegativeButton("Cancel", null)
                            .show()
                    }
                    4 -> nativeExecuteCommand("scores")
                    5 -> {
                        val nameInput = EditText(this).apply {
                            setText(optPlayerName)
                            setSingleLine(true)
                        }
                        AlertDialog.Builder(this)
                            .setTitle("Set Player Name")
                            .setView(nameInput)
                            .setPositiveButton("Save") { _, _ ->
                                val n = nameInput.text.toString().trim()
                                if (n.isNotEmpty()) {
                                    optPlayerName = n
                                    saveAndApplyAllOptions()
                                }
                            }
                            .setNegativeButton("Cancel", null)
                            .show()
                    }
                    6 -> {
                        nativeExecuteCommand("disconnect")
                        Toast.makeText(this, "Disconnected", Toast.LENGTH_SHORT).show()
                    }
                }
            }
            .setNegativeButton("Close", null)
            .show()
    }

    private fun showLanBrowserDialog() {
        val raw = if (surfaceReady) nativeGetLanServers() else ""
        val rows = raw.split('\n').filter { it.isNotBlank() }
        if (rows.isEmpty()) {
            Toast.makeText(this, "No LAN servers found on UDP 27015", Toast.LENGTH_SHORT).show()
            return
        }
        val labels = rows.map { row ->
            val p = row.split('|')
            if (p.size >= 5) "${p[1]} • ${p[2]} (${p[3]}) • ${p[4]} [${p[0]}]" else row
        }.toTypedArray()
        AlertDialog.Builder(this)
            .setTitle("LAN Server Browser")
            .setItems(labels) { _, which ->
                val addr = rows[which].substringBefore('|')
                nativeExecuteCommand("connect $addr")
                Toast.makeText(this, "Joining $addr...", Toast.LENGTH_SHORT).show()
            }
            .setNeutralButton("Rescan") { _, _ ->
                nativeExecuteCommand("lan_scan")
                hudHandler.postDelayed({ showLanBrowserDialog() }, 850L)
            }
            .setNegativeButton("Close", null)
            .show()
    }

    private fun showConsoleDialog() {
        val input = EditText(this).apply {
            hint = "e.g. impulse 101; god; default_fov 105; noclip"
            setSingleLine(true)
        }
        showManagedDialog(
            AlertDialog.Builder(this)
                .setTitle("GoldSrc Console")
                .setView(input)
                .setPositiveButton("Run") { _, _ ->
                    val cmd = input.text.toString().trim()
                    if (cmd.isNotEmpty()) {
                        nativeExecuteCommand(cmd)
                        Toast.makeText(this, "Ran: $cmd", Toast.LENGTH_SHORT).show()
                    }
                }
                .setNegativeButton("Cancel", null)
        )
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
        val entries = discoveredMaps.toList()
        val labels = entries.map { it.name }.toTypedArray()
        showManagedDialog(
            AlertDialog.Builder(this)
                .setTitle("Select GoldSrc Map")
                .setItems(labels) { _, which ->
                    val entry = entries.getOrNull(which) ?: return@setItems
                    if (entry.uri == null) {
                        val gen = mapLoadGen.incrementAndGet()
                        pendingMapLoadGen = 0L
                        activeMapUri = null
                        activeMapName = "gsr_testchamber.bsp"
                        mapReloadNeededOnSurface = false
                        if (!ioExecutor.isShutdown) {
                            ioExecutor.execute {
                                if (gen != mapLoadGen.get() || Thread.currentThread().isInterrupted) return@execute
                                nativeClearMapAssets()
                                nativeLoadTestchamber()
                            }
                        }
                    } else {
                        loadBspFromUri(entry.uri, entry.name)
                    }
                }
                .setNegativeButton("Cancel", null)
        )
    }

    private fun readUriBytesBounded(uri: Uri, maxBytes: Int): ByteArray? {
        if (maxBytes <= 0) return null
        return try {
            contentResolver.openInputStream(uri)?.use { stream ->
                val buffer = ByteArray(16 * 1024)
                val out = ByteArrayOutputStream()
                var total = 0
                while (true) {
                    val read = stream.read(buffer)
                    if (read <= 0) break
                    if (read > maxBytes - total) {
                        return null
                    }
                    out.write(buffer, 0, read)
                    total += read
                }
                out.toByteArray()
            }
        } catch (_: OutOfMemoryError) {
            null
        } catch (_: Exception) {
            null
        }
    }

    private fun scanGameFolderTree(treeUri: Uri) {
        if (ioExecutor.isShutdown) return
        val gen = scanGen.incrementAndGet()
        Toast.makeText(this, "Indexing GoldSrc folder in background...", Toast.LENGTH_SHORT).show()
        ioExecutor.execute {
            if (gen != scanGen.get() || Thread.currentThread().isInterrupted) return@execute
            try {
                val rootDocId = DocumentsContract.getTreeDocumentId(treeUri)
                val rootChildrenUri = DocumentsContract.buildChildDocumentsUriUsingTree(treeUri, rootDocId)

                var wadCount = 0
                var texCount = 0
                val foundMaps = mutableListOf<MapEntry>()
                foundMaps.add(MapEntry("gsr_testchamber.bsp (Built-in)", null))
                val indexedAssets = HashMap<String, Uri>()

                fun scanDir(childrenUri: Uri, relPrefix: String, depth: Int) {
                    if (depth > 5 || gen != scanGen.get() || Thread.currentThread().isInterrupted) return
                    val projection = arrayOf(
                        DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                        DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                        DocumentsContract.Document.COLUMN_MIME_TYPE
                    )
                    contentResolver.query(childrenUri, projection, null, null, null)?.use { cursor ->
                        while (cursor.moveToNext()) {
                            if (gen != scanGen.get() || Thread.currentThread().isInterrupted) return
                            val docId = cursor.getString(0) ?: continue
                            val name = cursor.getString(1) ?: continue
                            val mime = cursor.getString(2) ?: ""
                            val lower = name.lowercase(Locale.US)
                            val docUri = DocumentsContract.buildDocumentUriUsingTree(treeUri, docId)
                            val relPath = if (relPrefix.isEmpty()) lower else "$relPrefix/$lower"

                            if (mime == DocumentsContract.Document.MIME_TYPE_DIR) {
                                val subUri = DocumentsContract.buildChildDocumentsUriUsingTree(treeUri, docId)
                                if (lower == "valve" || lower == "cstrike") {
                                    scanDir(subUri, "", depth + 1)
                                } else if (lower == "maps" || lower == "gfx" || lower == "env" ||
                                    lower == "sprites" || lower == "models" || lower == "sound" ||
                                    relPrefix.startsWith("sound")
                                ) {
                                    scanDir(subUri, relPath, depth + 1)
                                }
                            } else if (lower.endsWith(".wad")) {
                                val bytes = readUriBytesBounded(docUri, MAX_WAD_OR_BSP_BYTES)
                                if (bytes != null && bytes.isNotEmpty()) {
                                    val added = nativeRegisterWadBytes(bytes)
                                    if (added > 0) {
                                        texCount += added
                                        wadCount++
                                    }
                                }
                            } else if (lower.endsWith(".bsp")) {
                                foundMaps.add(MapEntry(name, docUri))
                            } else if (lower.endsWith(".tga") || lower.endsWith(".spr") ||
                                lower.endsWith(".mdl") || lower.endsWith(".wav")
                            ) {
                                // Lazy index: store URI only (zero RAM spike on full 400 MB /valve/ folders!)
                                indexedAssets[relPath] = docUri
                            }
                        }
                    }
                }

                nativeClearRegisteredAssets()
                scanDir(rootChildrenUri, "", 0)
                if (gen != scanGen.get() || Thread.currentThread().isInterrupted) return@execute

                // Atomically publish immutable URI index before core preload / map loads
                val publishedIndex = Collections.unmodifiableMap(HashMap(indexedAssets))
                assetUriIndex = publishedIndex

                // Eagerly preload core Half-Life viewmodels & weapon/item sounds (small ~4 MB total)
                preloadCoreWeaponAssets(publishedIndex, gen)
                if (gen != scanGen.get() || Thread.currentThread().isInterrupted) return@execute

                runOnUiThread {
                    if (isFinishing || isDestroyed) return@runOnUiThread
                    if (gen != scanGen.get()) return@runOnUiThread
                    discoveredMaps.clear()
                    discoveredMaps.addAll(foundMaps)

                    Toast.makeText(
                        this,
                        "Indexed $wadCount WADs ($texCount tex), ${publishedIndex.size} lazy assets, ${foundMaps.size - 1} maps",
                        Toast.LENGTH_LONG
                    ).show()

                    if (foundMaps.size > 1) {
                        showMapPickerDialog()
                    }
                }
            } catch (e: Exception) {
                runOnUiThread {
                    if (isFinishing || isDestroyed) return@runOnUiThread
                    Toast.makeText(this, "Failed indexing folder: ${e.message}", Toast.LENGTH_LONG).show()
                }
            }
        }
    }

    private fun preloadCoreWeaponAssets(index: Map<String, Uri>, gen: Long) {
        val coreAssets = arrayOf(
            "models/v_crowbar.mdl", "models/v_crowbart.mdl",
            "models/v_9mmhandgun.mdl", "models/v_9mmhandgunt.mdl",
            "models/v_357.mdl", "models/v_357t.mdl",
            "models/v_shotgun.mdl", "models/v_shotgunt.mdl",
            "models/v_9mmar.mdl", "models/v_9mmart.mdl",
            "sound/weapons/cbar_miss1.wav", "sound/weapons/cbar_hit1.wav",
            "sound/weapons/pl_gun3.wav", "sound/weapons/357_shot1.wav",
            "sound/weapons/sbarrel1.wav", "sound/weapons/hks1.wav",
            "sound/weapons/reload1.wav", "sound/items/smallmedkit1.wav",
            "sound/items/gunpickup2.wav", "sound/items/suitchargeok1.wav",
            "sound/debris/bustcrate1.wav", "sound/debris/bustglass1.wav",
            "sound/player/pl_pain2.wav"
        )
        for (rel in coreAssets) {
            if (gen != scanGen.get() || Thread.currentThread().isInterrupted) return
            val uri = index[rel] ?: continue
            val data = readUriBytesBounded(uri, MAX_ASSET_BYTES)
            if (data != null && data.isNotEmpty()) {
                nativeRegisterExternalAsset(rel, data, true)
            }
        }
    }

    private fun preloadMapAssetsFromIndex(bspBytes: ByteArray, gen: Long) {
        // Read BSP v30 header and Lump 0 (Entities) offset/length to find skyname + referenced assets
        fun le32(ofs: Int): Int =
            (bspBytes[ofs].toInt() and 0xFF) or
                ((bspBytes[ofs + 1].toInt() and 0xFF) shl 8) or
                ((bspBytes[ofs + 2].toInt() and 0xFF) shl 16) or
                ((bspBytes[ofs + 3].toInt() and 0xFF) shl 24)

        if (bspBytes.size < 124 || le32(0) != 30) return
        if (gen != mapLoadGen.get() || Thread.currentThread().isInterrupted) return

        // Evict prior per-map assets before registering the new map's assets
        nativeClearMapAssets()

        val index = assetUriIndex
        if (index.isEmpty()) return

        val entOfs = le32(4)
        val entLen = le32(8)
        if (entOfs < 0 || entLen <= 0 || entOfs > bspBytes.size - entLen) return

        val entText = String(bspBytes, entOfs, entLen, Charsets.ISO_8859_1).lowercase(Locale.US)
        val toLoad = LinkedHashSet<String>()

        // Skybox faces (gfx/env/<sky>rt/lf/up/dn/ft/bk.tga)
        val skyRegex = Regex("\"skyname\"\\s+\"([^\"]+)\"")
        val skyName = skyRegex.find(entText)?.groupValues?.getOrNull(1) ?: "desert"
        for (suf in arrayOf("rt", "lf", "up", "dn", "ft", "bk")) {
            toLoad.add("gfx/env/${skyName}$suf.tga")
        }

        // Referenced .mdl, .spr, and .wav strings in map entity lump
        val assetRegex = Regex("\"([^\"]+\\.(?:mdl|spr|wav))\"")
        for (m in assetRegex.findAll(entText)) {
            val raw = m.groupValues[1].replace('\\', '/').trimStart('/')
            toLoad.add(raw)
            if (raw.endsWith(".wav") && !raw.startsWith("sound/")) {
                toLoad.add("sound/$raw")
            }
            if (raw.endsWith(".mdl") && raw.length > 4) {
                toLoad.add(raw.substring(0, raw.length - 4) + "t.mdl")
            }
        }

        var loadedBytes = 0
        val maxBudgetBytes = 48 * 1024 * 1024 // Cap per-map lazy preload safely at 48 MB
        for (rel in toLoad) {
            if (loadedBytes >= maxBudgetBytes) break
            if (gen != mapLoadGen.get() || Thread.currentThread().isInterrupted) return
            val uri = index[rel] ?: continue
            val data = readUriBytesBounded(uri, MAX_ASSET_BYTES)
            if (data != null && data.isNotEmpty() && data.size <= maxBudgetBytes - loadedBytes) {
                nativeRegisterExternalAsset(rel, data, false)
                loadedBytes += data.size
            }
        }
    }

    private fun loadBspFromUri(uri: Uri, displayName: String? = null) {
        if (ioExecutor.isShutdown) return
        val gen = mapLoadGen.incrementAndGet()
        pendingMapLoadGen = gen
        mapReloadNeededOnSurface = false
        ioExecutor.execute {
            if (gen != mapLoadGen.get() || Thread.currentThread().isInterrupted) return@execute
            try {
                val resolvedName = displayName ?: queryDisplayName(uri)
                if (gen != mapLoadGen.get() || Thread.currentThread().isInterrupted) return@execute

                val bytes = readUriBytesBounded(uri, MAX_WAD_OR_BSP_BYTES)
                if (gen != mapLoadGen.get() || Thread.currentThread().isInterrupted) return@execute

                if (bytes == null) {
                    val fileSize = queryFileSize(uri)
                    val msg = if (fileSize > MAX_WAD_OR_BSP_BYTES) {
                        "BSP file exceeds ${MAX_WAD_OR_BSP_BYTES / (1024 * 1024)} MB limit"
                    } else {
                        "BSP file is too large (max ${MAX_WAD_OR_BSP_BYTES / (1024 * 1024)} MB) or unreadable"
                    }
                    runOnUiThread {
                        if (isFinishing || isDestroyed) return@runOnUiThread
                        if (gen == pendingMapLoadGen) pendingMapLoadGen = 0L
                        Toast.makeText(this, msg, Toast.LENGTH_LONG).show()
                    }
                    return@execute
                }
                if (bytes.isEmpty()) {
                    runOnUiThread {
                        if (isFinishing || isDestroyed) return@runOnUiThread
                        if (gen == pendingMapLoadGen) pendingMapLoadGen = 0L
                        Toast.makeText(this, "Selected file is empty", Toast.LENGTH_SHORT).show()
                    }
                    return@execute
                }

                preloadMapAssetsFromIndex(bytes, gen)
                if (gen != mapLoadGen.get() || Thread.currentThread().isInterrupted) return@execute

                val ok = nativeLoadBspBytes(bytes, resolvedName)
                runOnUiThread {
                    if (isFinishing || isDestroyed) return@runOnUiThread
                    if (gen == pendingMapLoadGen) pendingMapLoadGen = 0L
                    if (gen != mapLoadGen.get()) return@runOnUiThread
                    if (ok) {
                        activeMapUri = uri
                        activeMapName = resolvedName
                    } else {
                        Toast.makeText(this, "Not a valid GoldSrc BSP v30 file", Toast.LENGTH_LONG).show()
                    }
                }
            } catch (e: Exception) {
                runOnUiThread {
                    if (isFinishing || isDestroyed) return@runOnUiThread
                    if (gen == pendingMapLoadGen) pendingMapLoadGen = 0L
                    Toast.makeText(this, "Failed reading file: ${e.message}", Toast.LENGTH_LONG).show()
                }
            }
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

    @Deprecated("Deprecated in Java")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        @Suppress("DEPRECATION")
        super.onActivityResult(requestCode, resultCode, data)
        if (resultCode != RESULT_OK) return
        val uri: Uri = data?.data ?: return

        if (requestCode == REQ_OPEN_BSP) {
            try {
                contentResolver.takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION)
            } catch (_: Exception) {
            }
            loadBspFromUri(uri, null)
        } else if (requestCode == REQ_OPEN_FOLDER) {
            try {
                contentResolver.takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION)
            } catch (_: Exception) {
            }
            scanGameFolderTree(uri)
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
        if (hasFocus) enableImmersiveMode()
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
        if (surfaceReady) {
            saveAndApplyAllOptions()
            nativeSetNoclip(noclip)
            nativeSetCrouch(crouching)
            val savedUri = activeMapUri
            if (mapReloadNeededOnSurface && pendingMapLoadGen == 0L && savedUri != null) {
                mapReloadNeededOnSurface = false
                loadBspFromUri(savedUri, activeMapName)
            }
            hudHandler.post(hudUpdater)
        }
    }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
        nativeResize(width, height)
    }

    override fun surfaceDestroyed(holder: SurfaceHolder) {
        hudHandler.removeCallbacks(hudUpdater)
        surfaceReady = false
        movePointerId = MotionEvent.INVALID_POINTER_ID
        lookPointerId = MotionEvent.INVALID_POINTER_ID
        nativeSetMoveInput(0f, 0f)
        nativeSetJump(false)
        nativeSetUse(false)
        nativeSetFire(false)
        mapReloadNeededOnSurface = (activeMapUri != null)
        nativeStop()
    }

    private external fun nativeStart(surface: Surface, basePath: String, gameDir: String, width: Int, height: Int): Boolean
    private external fun nativeResize(width: Int, height: Int)
    private external fun nativeOnTouchDrag(dx: Float, dy: Float)
    private external fun nativeSetMoveInput(forward: Float, strafe: Float)
    private external fun nativeSetJump(pressed: Boolean)
    private external fun nativeSetUse(pressed: Boolean)
    private external fun nativeSetFire(pressed: Boolean)
    private external fun nativeTriggerReload()
    private external fun nativeCycleWeapon()
    private external fun nativeSetCrouch(enabled: Boolean)
    private external fun nativeSetNoclip(enabled: Boolean)
    private external fun nativeSetFullbright(enabled: Boolean)
    private external fun nativeExecuteCommand(command: String)
    private external fun nativeRegisterWadBytes(bytes: ByteArray): Int
    private external fun nativeRegisterExternalAsset(relPath: String, bytes: ByteArray, isCore: Boolean)
    private external fun nativeClearRegisteredAssets()
    private external fun nativeClearMapAssets()
    private external fun nativeLoadTestchamber()
    private external fun nativeLoadBspBytes(bytes: ByteArray, name: String): Boolean
    private external fun nativeGetFps(): Int
    private external fun nativeGetSpeedUps(): Int
    private external fun nativeHasNearbyUsable(): Boolean
    private external fun nativeGetMpStatus(): String
    private external fun nativeGetLanServers(): String
    private external fun nativeStop()

    companion object {
        private const val PREFS_NAME = "goldsrc_reborn_options"
        private const val REQ_OPEN_BSP = 1001
        private const val REQ_OPEN_FOLDER = 1002
        private const val MAX_ASSET_BYTES = 4 * 1024 * 1024
        private const val MAX_WAD_OR_BSP_BYTES = 64 * 1024 * 1024

        init {
            System.loadLibrary("goldsrc_reborn_android")
        }
    }
}
