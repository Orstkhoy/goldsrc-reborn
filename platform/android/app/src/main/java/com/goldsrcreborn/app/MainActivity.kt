package com.goldsrcreborn.app

import android.app.Activity
import android.app.AlertDialog
import android.content.Context
import android.content.Intent
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Typeface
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

    private data class MapEntry(val name: String, val uri: Uri)

    private lateinit var surfaceView: SurfaceView
    private lateinit var inGameTopBar: LinearLayout
    private lateinit var actionCluster: LinearLayout
    private lateinit var starterOverlay: FrameLayout
    private var thumbstickView: ThumbstickOverlayView? = null
    private var fireDragX = 0f
    private var fireDragY = 0f

    private class ThumbstickOverlayView(context: Context) : View(context) {
        private val ringPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeWidth = 5f
            color = Color.argb(125, 240, 156, 36)
        }
        private val fillPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.FILL
            color = Color.argb(42, 240, 156, 36)
        }
        private val knobPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.FILL
            color = Color.argb(185, 245, 165, 42)
        }
        var active = false
        var originX = 0f
        var originY = 0f
        var knobX = 0f
        var knobY = 0f

        override fun onDraw(canvas: Canvas) {
            if (!active) return
            canvas.drawCircle(originX, originY, 115f, fillPaint)
            canvas.drawCircle(originX, originY, 115f, ringPaint)
            canvas.drawCircle(knobX, knobY, 44f, knobPaint)
        }
    }
    private lateinit var menuFolderStatus: TextView
    private lateinit var menuResumeBtn: Button
    private lateinit var menuNewGameBtn: Button
    private lateinit var menuHazardBtn: Button
    private lateinit var menuMapsBtn: Button
    private lateinit var menuFolderBtn: Button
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
    private var menuOpen = true
    private var indexingFolder = false
    private var indexedWadCount = 0
    private var indexedTexCount = 0
    private var noclip = false
    private var crouching = false
    private var activeMapUri: Uri? = null
    private var activeMapName = ""
    private var savedValveTreeUri: String? = null
    private var mapReloadNeededOnSurface = false
    private var pendingMapLoadGen = 0L

    // Persisted GoldSrc Options (classic Half-Life / Xash3D CVars)
    private var optFov = 90
    private var optSensitivity = 1.0f
    private var optInvertY = false
    private var optOverbright = 1.85f
    private var optGravity = 800
    private var optMaxSpeed = 320
    private var optVsync = false
    private var optFpsMax = 0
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

    private val discoveredMaps = mutableListOf<MapEntry>()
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
                if (!menuOpen && activeMapUri != null) {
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

                // Seamless Half-Life trigger_changelevel / `map <name>` loading from SAF index
                val nextMap = nativeConsumeChangelevelRequest()
                if (nextMap.isNotEmpty()) {
                    loadMapByName(nextMap)
                }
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

        // Clean In-Game Top-Right Bar (only FPS/speed readout + sleek single MENU button!)
        inGameTopBar = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            setPadding(16, 12, 18, 12)
        }

        statusLabel = TextView(this).apply {
            text = "Half-Life • Vulkan"
            setTextColor(Color.WHITE)
            setBackgroundColor(Color.argb(145, 12, 14, 18))
            setPadding(14, 10, 14, 10)
            textSize = 12f
        }
        inGameTopBar.addView(statusLabel)

        val btnMargin = LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.WRAP_CONTENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { leftMargin = 10 }

        inGameTopBar.addView(makeHudButton("MENU", Color.argb(215, 224, 120, 16)) {
            setMenuVisible(true)
        }, btnMargin)

        root.addView(
            inGameTopBar,
            FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.WRAP_CONTENT,
                FrameLayout.LayoutParams.WRAP_CONTENT,
                Gravity.TOP or Gravity.END
            )
        )

        // Bottom-Right Mobile Action Cluster:
        // Top combat row (WEP, RLD, FIRE) + bottom movement row (Walk, Crouch, USE, JUMP)
        actionCluster = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.END
            setPadding(20, 10, 24, 22)
        }

        val combatRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.END
            setPadding(0, 0, 0, 12)
        }

        val flashBtn = makeHudButton("FLSH", Color.argb(190, 146, 118, 36)) {
            if (surfaceReady) nativeExecuteCommand("impulse 100")
        }
        combatRow.addView(flashBtn, btnMargin)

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
                    MotionEvent.ACTION_DOWN -> {
                        fireDragX = ev.rawX
                        fireDragY = ev.rawY
                        nativeSetFire(true)
                        true
                    }
                    MotionEvent.ACTION_MOVE -> {
                        val dx = ev.rawX - fireDragX
                        val dy = ev.rawY - fireDragY
                        fireDragX = ev.rawX
                        fireDragY = ev.rawY
                        if (dx != 0f || dy != 0f) {
                            nativeOnTouchDrag(dx, dy)
                        }
                        true
                    }
                    MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                        nativeSetFire(false)
                        true
                    }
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

        // Visual Left-Side Virtual Thumbstick Indicator
        thumbstickView = ThumbstickOverlayView(this).apply {
            isClickable = false
            isFocusable = false
        }
        root.addView(
            thumbstickView,
            FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT
            )
        )

        // Full-Screen Authentic Half-Life PC-Style Starter & Pause Menu Overlay
        starterOverlay = buildHalfLifeStarterOverlay()
        root.addView(
            starterOverlay,
            FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT
            )
        )

        setContentView(root)
        enableImmersiveMode()
        setMenuVisible(true)

        // Auto-restore persisted /valve/ folder on startup so Half-Life is ready immediately!
        val savedUriStr = savedValveTreeUri
        if (!savedUriStr.isNullOrBlank()) {
            try {
                val uri = Uri.parse(savedUriStr)
                val hasPerm = contentResolver.persistedUriPermissions.any { it.uri == uri && it.isReadPermission }
                if (hasPerm) {
                    scanGameFolderTree(uri, autoOpenMapPicker = false)
                }
            } catch (_: Exception) {
            }
        }
    }

    private fun buildHalfLifeStarterOverlay(): FrameLayout {
        val overlay = FrameLayout(this).apply {
            setBackgroundColor(Color.argb(242, 13, 15, 19))
            isClickable = true
            isFocusable = true
        }

        // Classic Black Mesa amber left vertical stripe
        val accentStripe = View(this).apply {
            setBackgroundColor(Color.rgb(240, 148, 28))
        }
        overlay.addView(
            accentStripe,
            FrameLayout.LayoutParams(10, FrameLayout.LayoutParams.MATCH_PARENT, Gravity.START)
        )

        val scroll = ScrollView(this)
        val col = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(72, 42, 72, 36)
        }
        scroll.addView(col)

        // Iconic Half-Life PC Title Header
        col.addView(TextView(this).apply {
            text = "HALF-LIFE"
            setTextColor(Color.rgb(245, 156, 30))
            textSize = 36f
            typeface = Typeface.DEFAULT_BOLD
            letterSpacing = 0.08f
        })

        col.addView(TextView(this).apply {
            val appVer = try { packageManager.getPackageInfo(packageName, 0).versionName ?: "0.8.12" } catch (_: Exception) { "0.8.12" }
            text = "GOLDSRC REBORN v$appVer  •  VULKAN ENGINE"
            setTextColor(Color.rgb(176, 186, 200))
            textSize = 12f
            setPadding(2, 0, 0, 14)
        })

        menuFolderStatus = TextView(this).apply {
            text = "Select your Half-Life /valve/ folder to play original Half-Life."
            setTextColor(Color.rgb(220, 228, 236))
            setBackgroundColor(Color.argb(175, 24, 30, 38))
            setPadding(18, 12, 18, 12)
            textSize = 13f
        }
        col.addView(menuFolderStatus)

        val itemParams = LinearLayout.LayoutParams(
            760,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { topMargin = 10 }

        fun makeMenuItem(label: String, bgColor: Int, textColor: Int = Color.WHITE, onClick: () -> Unit): Button {
            return Button(this).apply {
                text = label
                gravity = Gravity.START or Gravity.CENTER_VERTICAL
                setTextColor(textColor)
                setBackgroundColor(bgColor)
                setPadding(28, 18, 28, 18)
                textSize = 15f
                typeface = Typeface.DEFAULT_BOLD
                isAllCaps = false
                setOnClickListener { onClick() }
            }
        }

        menuResumeBtn = makeMenuItem("Resume Game", Color.argb(235, 42, 138, 78)) {
            setMenuVisible(false)
        }
        col.addView(menuResumeBtn, itemParams)

        menuNewGameBtn = makeMenuItem("New Game  (Black Mesa Inbound)", Color.argb(235, 224, 120, 16)) {
            startHalfLifeCampaign()
        }
        col.addView(menuNewGameBtn, itemParams)

        col.addView(makeMenuItem("Save Game  (Quicksave)", Color.argb(210, 42, 92, 66)) {
            nativeExecuteCommand("save quicksave")
            Toast.makeText(this, "Game saved (quicksave)", Toast.LENGTH_SHORT).show()
            setMenuVisible(false)
        }, itemParams)

        col.addView(makeMenuItem("Load Game  (Quickload)", Color.argb(210, 42, 74, 108)) {
            nativeExecuteCommand("load quicksave")
            Toast.makeText(this, "Loading quicksave...", Toast.LENGTH_SHORT).show()
            setMenuVisible(false)
        }, itemParams)

        menuHazardBtn = makeMenuItem("Hazard Course  (Training)", Color.argb(210, 42, 52, 66)) {
            loadMapByName("t0a0")
        }
        col.addView(menuHazardBtn, itemParams)

        menuMapsBtn = makeMenuItem("Chapters & Maps", Color.argb(210, 42, 52, 66)) {
            showMapPickerDialog()
        }
        col.addView(menuMapsBtn, itemParams)

        col.addView(makeMenuItem("Find Servers / Multiplayer", Color.argb(210, 34, 78, 112)) {
            showMultiplayerDialog()
        }, itemParams)

        col.addView(makeMenuItem("Options", Color.argb(210, 42, 52, 66)) {
            showOptionsDialog()
        }, itemParams)

        col.addView(makeMenuItem("Developer Console", Color.argb(210, 62, 46, 80)) {
            showConsoleDialog()
        }, itemParams)

        menuFolderBtn = makeMenuItem("Select /valve/ Game Folder...", Color.argb(235, 224, 120, 16)) {
            openGameFolderPicker()
        }
        col.addView(menuFolderBtn, itemParams)

        col.addView(makeMenuItem("Open Single .bsp File...", Color.argb(175, 36, 42, 52)) {
            openBspPicker()
        }, itemParams)

        overlay.addView(
            scroll,
            FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT
            )
        )
        return overlay
    }

    private fun refreshStarterMenuState() {
        val inGame = (activeMapUri != null)
        val hasMaps = discoveredMaps.isNotEmpty()
        val hasHazard = discoveredMaps.any { it.name.equals("t0a0.bsp", ignoreCase = true) }

        starterOverlay.setBackgroundColor(
            if (inGame) Color.argb(206, 12, 14, 18) else Color.argb(246, 13, 15, 19)
        )
        menuResumeBtn.visibility = if (inGame) View.VISIBLE else View.GONE
        menuNewGameBtn.visibility = if (hasMaps) View.VISIBLE else View.GONE
        menuHazardBtn.visibility = if (hasHazard) View.VISIBLE else View.GONE
        menuMapsBtn.visibility = if (hasMaps) View.VISIBLE else View.GONE

        if (indexingFolder) {
            menuFolderStatus.text = "Indexing your /valve/ folder (WADs, maps, models, sounds)..."
            menuFolderBtn.text = "Indexing /valve/..."
            menuFolderBtn.setBackgroundColor(Color.argb(180, 80, 86, 96))
        } else if (hasMaps) {
            val activeInfo = if (inGame) " • Playing: $activeMapName" else ""
            menuFolderStatus.text = "Half-Life /valve/ ready • ${discoveredMaps.size} maps • $indexedWadCount WADs ($indexedTexCount tex)$activeInfo"
            menuFolderBtn.text = "Change /valve/ Game Folder..."
            menuFolderBtn.setBackgroundColor(Color.argb(190, 44, 52, 64))
        } else {
            menuFolderStatus.text = "Choose your PC Half-Life /valve/ folder (containing halflife.wad & maps/) to launch Half-Life."
            menuFolderBtn.text = "Select /valve/ Game Folder"
            menuFolderBtn.setBackgroundColor(Color.argb(235, 224, 120, 16))
        }
    }

    private fun setMenuVisible(visible: Boolean) {
        // Stay on starter menu if no map is loaded yet
        menuOpen = visible || (activeMapUri == null)
        refreshStarterMenuState()
        starterOverlay.visibility = if (menuOpen) View.VISIBLE else View.GONE
        inGameTopBar.visibility = if (menuOpen) View.GONE else View.VISIBLE
        actionCluster.visibility = if (menuOpen) View.GONE else View.VISIBLE
        if (menuOpen) {
            movePointerId = MotionEvent.INVALID_POINTER_ID
            lookPointerId = MotionEvent.INVALID_POINTER_ID
            thumbstickView?.let { tv ->
                tv.active = false
                tv.invalidate()
            }
            nativeSetMoveInput(0f, 0f)
            nativeSetJump(false)
            nativeSetUse(false)
            nativeSetFire(false)
        }
    }

    @Deprecated("Deprecated in Java")
    override fun onBackPressed() {
        if (activeMapUri != null) {
            setMenuVisible(!menuOpen)
        } else {
            @Suppress("DEPRECATION")
            super.onBackPressed()
        }
    }

    private fun startHalfLifeCampaign(onLoaded: (() -> Unit)? = null) {
        val preferred = listOf("c0a0.bsp", "c1a0.bsp", "t0a0.bsp")
        for (name in preferred) {
            val match = discoveredMaps.firstOrNull { it.name.equals(name, ignoreCase = true) }
            if (match != null) {
                loadBspFromUri(match.uri, match.name, onLoaded)
                return
            }
        }
        val first = discoveredMaps.firstOrNull()
        if (first != null) {
            loadBspFromUri(first.uri, first.name, onLoaded)
        } else {
            Toast.makeText(this, "Select your Half-Life /valve/ folder first", Toast.LENGTH_LONG).show()
            openGameFolderPicker()
        }
    }

    private fun loadMapByName(mapName: String) {
        val clean = mapName.lowercase(Locale.US).removePrefix("maps/").removeSuffix(".bsp")
        val targetBsp = "$clean.bsp"
        val match = discoveredMaps.firstOrNull { it.name.equals(targetBsp, ignoreCase = true) }
        if (match != null) {
            Toast.makeText(this, "Loading ${friendlyChapterLabel(match.name)}...", Toast.LENGTH_SHORT).show()
            loadBspFromUri(match.uri, match.name)
        } else {
            Toast.makeText(this, "Map not found in /valve/maps/: $targetBsp", Toast.LENGTH_SHORT).show()
        }
    }

    private fun friendlyChapterLabel(fileName: String): String {
        val stem = fileName.lowercase(Locale.US).removeSuffix(".bsp")
        val title = when {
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

    override fun onDestroy() {
        activeDialog?.dismiss()
        activeDialog = null
        hudHandler.removeCallbacksAndMessages(null)
        if (surfaceReady) {
            surfaceReady = false
            nativeStop()
        }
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
        optVsync = prefs.getBoolean("gl_vsync", false)
        optFpsMax = prefs.getInt("fps_max", 0).coerceIn(0, 240)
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
        savedValveTreeUri = prefs.getString("saved_valve_tree_uri", null)
    }

    private fun saveAndApplyAllOptions() {
        getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE).edit()
            .putInt("default_fov", optFov)
            .putFloat("sensitivity", optSensitivity)
            .putBoolean("m_invert_y", optInvertY)
            .putFloat("r_overbright", optOverbright)
            .putInt("sv_gravity", optGravity)
            .putInt("sv_maxspeed", optMaxSpeed)
            .putBoolean("gl_vsync", optVsync)
            .putInt("fps_max", optFpsMax)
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
                "gl_vsync %d; fps_max %d; default_fov %d; sensitivity %.2f; m_invert_y %d; r_overbright %.2f; sv_gravity %d; sv_maxspeed %d; r_fullbright %d; r_pvs %d; r_skybox %d; cl_showpos %d; volume %.2f; snd_mute %d; snd_footsteps %d; hud_draw %d; crosshair %d; r_drawviewmodel %d; name \"%s\"",
                if (optVsync) 1 else 0,
                optFpsMax,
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
        addSwitch("VSync (gl_vsync - OFF = Uncapped FPS)", optVsync) { optVsync = it }
        addSlider("FPS Limit (fps_max, 0 = Uncapped)", 0, 240, optFpsMax, { if (it == 0) "Uncapped" else "$it FPS" }) { optFpsMax = it }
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
                    optVsync = false
                    optFpsMax = 0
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
        showManagedDialog(
            AlertDialog.Builder(this)
            .setTitle("Multiplayer • $status")
            .setItems(items) { _, which ->
                when (which) {
                    0 -> {
                        if (activeMapUri == null && discoveredMaps.isNotEmpty()) {
                            startHalfLifeCampaign {
                                nativeExecuteCommand("host 27015")
                                Toast.makeText(this, "Hosting LAN server on UDP 27015!", Toast.LENGTH_LONG).show()
                            }
                        } else {
                            nativeExecuteCommand("host 27015")
                            Toast.makeText(this, "Hosting LAN server on UDP 27015!", Toast.LENGTH_LONG).show()
                        }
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
                        showManagedDialog(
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
                        )
                    }
                    3 -> {
                        val chatInput = EditText(this).apply {
                            hint = "Type message..."
                            setSingleLine(true)
                        }
                        showManagedDialog(
                            AlertDialog.Builder(this)
                                .setTitle("Multiplayer Chat")
                                .setView(chatInput)
                                .setPositiveButton("Send") { _, _ ->
                                    val txt = chatInput.text.toString()
                                        .replace(';', ' ')
                                        .replace('\r', ' ')
                                        .replace('\n', ' ')
                                        .trim()
                                    if (txt.isNotEmpty()) {
                                        nativeExecuteCommand("say $txt")
                                    }
                                }
                                .setNegativeButton("Cancel", null)
                        )
                    }
                    4 -> nativeExecuteCommand("scores")
                    5 -> {
                        val nameInput = EditText(this).apply {
                            setText(optPlayerName)
                            setSingleLine(true)
                        }
                        showManagedDialog(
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
                        )
                    }
                    6 -> {
                        nativeExecuteCommand("disconnect")
                        Toast.makeText(this, "Disconnected", Toast.LENGTH_SHORT).show()
                    }
                }
            }
            .setNegativeButton("Close", null)
        )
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
        showManagedDialog(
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
        )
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
        if (entries.isEmpty()) {
            Toast.makeText(this, "No maps indexed yet — select your /valve/ folder first", Toast.LENGTH_LONG).show()
            openGameFolderPicker()
            return
        }
        val labels = entries.map { friendlyChapterLabel(it.name) }.toTypedArray()
        showManagedDialog(
            AlertDialog.Builder(this)
                .setTitle("Half-Life Chapters & Maps (${entries.size})")
                .setItems(labels) { _, which ->
                    val entry = entries.getOrNull(which) ?: return@setItems
                    loadBspFromUri(entry.uri, entry.name)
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
                    if (read == -1) break
                    if (read == 0) continue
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

    private fun scanGameFolderTree(treeUri: Uri, autoOpenMapPicker: Boolean = false) {
        if (ioExecutor.isShutdown) return
        val gen = scanGen.incrementAndGet()
        indexingFolder = true
        refreshStarterMenuState()
        Toast.makeText(this, "Loading Half-Life /valve/ folder...", Toast.LENGTH_SHORT).show()
        ioExecutor.execute {
            if (gen != scanGen.get() || Thread.currentThread().isInterrupted) return@execute
            try {
                val rootDocId = DocumentsContract.getTreeDocumentId(treeUri)
                val rootChildrenUri = DocumentsContract.buildChildDocumentsUriUsingTree(treeUri, rootDocId)

                var wadCount = 0
                var texCount = 0
                val foundMaps = mutableListOf<MapEntry>()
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
                                if (lower == "valve") {
                                    scanDir(subUri, "", depth + 1)
                                } else if (lower == "cstrike" || lower == "gearbox" || lower == "bshift") {
                                    scanDir(subUri, relPath, depth + 1)
                                } else if (lower == "maps" || lower == "gfx" || lower == "env" ||
                                    lower == "sprites" || lower == "models" || lower == "sound" ||
                                    relPrefix.startsWith("sound") || relPrefix.contains("/sound")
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

                // Sort Half-Life campaign chapters first (c0a0, t0a0, c1a0..c4a3), then multiplayer/custom maps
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

                runOnUiThread {
                    if (isFinishing || isDestroyed) return@runOnUiThread
                    if (gen != scanGen.get()) return@runOnUiThread
                    indexingFolder = false
                    indexedWadCount = wadCount
                    indexedTexCount = texCount
                    discoveredMaps.clear()
                    discoveredMaps.addAll(foundMaps)
                    refreshStarterMenuState()

                    Toast.makeText(
                        this,
                        "Half-Life ready: ${foundMaps.size} maps, $wadCount WADs ($texCount tex)",
                        Toast.LENGTH_LONG
                    ).show()

                    if (autoOpenMapPicker && foundMaps.isNotEmpty()) {
                        setMenuVisible(true)
                    }
                }
            } catch (e: Exception) {
                runOnUiThread {
                    if (isFinishing || isDestroyed) return@runOnUiThread
                    indexingFolder = false
                    refreshStarterMenuState()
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
            "models/player/gordon/gordon.mdl", "models/player/gordon/gordont.mdl",
            "models/player/helmet/helmet.mdl", "models/player/helmet/helmett.mdl",
            "models/player/barney/barney.mdl", "models/player/barney/barneyt.mdl",
            "models/player.mdl", "models/playert.mdl",
            "sound/weapons/cbar_miss1.wav", "sound/weapons/cbar_hit1.wav",
            "sound/weapons/pl_gun3.wav", "sound/weapons/357_shot1.wav",
            "sound/weapons/sbarrel1.wav", "sound/weapons/hks1.wav",
            "sound/weapons/reload1.wav", "sound/items/smallmedkit1.wav",
            "sound/items/gunpickup2.wav", "sound/items/suitchargeok1.wav",
            "sound/debris/bustcrate1.wav", "sound/debris/bustglass1.wav",
            "sound/player/pl_pain2.wav", "sound/plats/platmove1.wav"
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

        // Preload NPC / Monster MDLs referenced by monster_* classnames in this map
        val monsterModelMap = mapOf(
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

    private fun loadBspFromUri(uri: Uri, displayName: String? = null, onLoaded: (() -> Unit)? = null) {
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
                        setMenuVisible(false)
                        onLoaded?.invoke()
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
            savedValveTreeUri = uri.toString()
            getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
                .edit()
                .putString("saved_valve_tree_uri", savedValveTreeUri)
                .apply()
            scanGameFolderTree(uri, autoOpenMapPicker = false)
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
                        thumbstickView?.let { tv ->
                            tv.active = true
                            tv.originX = moveOriginX
                            tv.originY = moveOriginY
                            tv.knobX = moveOriginX + strafe * 95f
                            tv.knobY = moveOriginY - forward * 95f
                            tv.invalidate()
                        }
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
                    thumbstickView?.let { tv ->
                        tv.active = false
                        tv.invalidate()
                    }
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
    private external fun nativeLoadBspBytes(bytes: ByteArray, name: String): Boolean
    private external fun nativeConsumeChangelevelRequest(): String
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
