package com.goldsrcreborn.app

import android.app.Activity
import android.content.Intent
import android.graphics.Color
import android.net.Uri
import android.os.Bundle
import android.view.Gravity
import android.view.MotionEvent
import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.View
import android.view.WindowManager
import android.widget.Button
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast

class MainActivity : Activity(), SurfaceHolder.Callback {

    private lateinit var surfaceView: SurfaceView
    private lateinit var statusLabel: TextView
    private lateinit var fullbrightBtn: Button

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

        val hudBar = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            setPadding(24, 16, 24, 16)
        }

        statusLabel = TextView(this).apply {
            text = "GoldSrc Reborn v0.2.0 [Vulkan] • Tap Open .bsp"
            setTextColor(Color.WHITE)
            setBackgroundColor(Color.argb(135, 12, 14, 18))
            setPadding(18, 10, 18, 10)
            textSize = 13f
        }
        hudBar.addView(statusLabel)

        val openBtn = Button(this).apply {
            text = "Open .bsp"
            setTextColor(Color.WHITE)
            setBackgroundColor(Color.argb(195, 224, 120, 16))
            setPadding(22, 10, 22, 10)
            setOnClickListener { openBspPicker() }
        }
        val btnParams = LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.WRAP_CONTENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { leftMargin = 16 }
        hudBar.addView(openBtn, btnParams)

        fullbrightBtn = Button(this).apply {
            text = "Lightmaps"
            setTextColor(Color.WHITE)
            setBackgroundColor(Color.argb(165, 40, 48, 60))
            setPadding(20, 10, 20, 10)
            setOnClickListener {
                fullbright = !fullbright
                text = if (fullbright) "Fullbright" else "Lightmaps"
                nativeSetFullbright(fullbright)
            }
        }
        hudBar.addView(fullbrightBtn, btnParams)

        root.addView(
            hudBar,
            FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.WRAP_CONTENT,
                FrameLayout.LayoutParams.WRAP_CONTENT,
                Gravity.TOP or Gravity.END
            )
        )

        setContentView(root)
        enableImmersiveMode()
    }

    private fun openBspPicker() {
        val intent = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE)
            type = "*/*"
        }
        @Suppress("DEPRECATION")
        startActivityForResult(intent, REQ_OPEN_BSP)
    }

    @Deprecated("Deprecated in Java")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        @Suppress("DEPRECATION")
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode == REQ_OPEN_BSP && resultCode == RESULT_OK) {
            val uri: Uri = data?.data ?: return
            try {
                val bytes = contentResolver.openInputStream(uri)?.use { it.readBytes() }
                if (bytes == null || bytes.isEmpty()) {
                    Toast.makeText(this, "Selected file is empty", Toast.LENGTH_SHORT).show()
                    return
                }
                val name = uri.lastPathSegment?.substringAfterLast('/') ?: "map.bsp"
                if (surfaceReady) {
                    applyBspBytes(bytes, name)
                } else {
                    pendingBspBytes = bytes
                    pendingBspName = name
                }
            } catch (e: Exception) {
                Toast.makeText(this, "Failed reading file: ${e.message}", Toast.LENGTH_LONG).show()
            }
        }
    }

    private fun applyBspBytes(bytes: ByteArray, name: String) {
        val ok = nativeLoadBspBytes(bytes)
        if (ok) {
            statusLabel.text = "$name • Left: Move | Right: Look"
        } else {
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
                        val strafe = ((x - moveOriginX) / 140f).coerceIn(-1f, 1f)
                        val forward = ((moveOriginY - y) / 140f).coerceIn(-1f, 1f)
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
    }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
        nativeResize(width, height)
    }

    override fun surfaceDestroyed(holder: SurfaceHolder) {
        surfaceReady = false
        nativeStop()
    }

    private external fun nativeStart(surface: Surface, basePath: String, gameDir: String, width: Int, height: Int): Boolean
    private external fun nativeResize(width: Int, height: Int)
    private external fun nativeOnTouchDrag(dx: Float, dy: Float)
    private external fun nativeSetMoveInput(forward: Float, strafe: Float)
    private external fun nativeSetFullbright(enabled: Boolean)
    private external fun nativeLoadBspBytes(bytes: ByteArray): Boolean
    private external fun nativeStop()

    companion object {
        private const val REQ_OPEN_BSP = 1001

        init {
            System.loadLibrary("goldsrc_reborn_android")
        }
    }
}
