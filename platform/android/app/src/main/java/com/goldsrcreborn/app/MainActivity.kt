package com.goldsrcreborn.app

import android.app.Activity
import android.os.Bundle
import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.WindowManager

class MainActivity : Activity(), SurfaceHolder.Callback {

    private lateinit var surfaceView: SurfaceView

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)

        surfaceView = SurfaceView(this)
        surfaceView.holder.addCallback(this)
        setContentView(surfaceView)
    }

    override fun surfaceCreated(holder: SurfaceHolder) {
        val baseDir = getExternalFilesDir(null)?.absolutePath ?: filesDir.absolutePath
        nativeInit(holder.surface, baseDir, "valve")
    }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
        nativeTickOnce()
    }

    override fun surfaceDestroyed(holder: SurfaceHolder) {
        nativeShutdown()
    }

    private external fun nativeInit(surface: Surface, basePath: String, gameDir: String): Boolean
    private external fun nativeTickOnce()
    private external fun nativeShutdown()

    companion object {
        init {
            System.loadLibrary("goldsrc_reborn_android")
        }
    }
}
