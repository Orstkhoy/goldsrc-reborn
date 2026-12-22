package com.goldsrcreborn.app.input

import android.content.Context
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.SensorManager
import android.os.Build
import android.view.Surface
import android.view.WindowManager
import kotlin.math.abs

class GyroAimManager(
    private val context: Context,
    private val rotationProvider: () -> Int,
    private val onAimDelta: (dx: Float, dy: Float) -> Unit
) : SensorEventListener {

    private val sensorManager =
        context.getSystemService(Context.SENSOR_SERVICE) as? SensorManager
    private val gyroSensor: Sensor? =
        sensorManager?.getDefaultSensor(Sensor.TYPE_GYROSCOPE)

    private var registered = false
    private var lastTimestampNs = 0L

    @Volatile
    var enabled: Boolean = false
        set(value) {
            field = value
            updateRegistration()
        }

    @Volatile
    var sensitivity: Float = 1.0f

    private var activityResumed = false

    val isHardwareAvailable: Boolean
        get() = gyroSensor != null

    fun onResume() {
        activityResumed = true
        updateRegistration()
    }

    fun onPause() {
        activityResumed = false
        updateRegistration()
    }

    private fun updateRegistration() {
        val mgr = sensorManager ?: return
        val sensor = gyroSensor ?: return
        val shouldListen = activityResumed && enabled
        if (shouldListen && !registered) {
            lastTimestampNs = 0L
            registered = mgr.registerListener(this, sensor, SensorManager.SENSOR_DELAY_GAME)
        } else if (!shouldListen && registered) {
            mgr.unregisterListener(this)
            registered = false
            lastTimestampNs = 0L
        }
    }

    override fun onSensorChanged(event: SensorEvent) {
        if (!enabled || event.sensor.type != Sensor.TYPE_GYROSCOPE) return
        val prevNs = lastTimestampNs
        lastTimestampNs = event.timestamp
        if (prevNs == 0L) return

        val dt = ((event.timestamp - prevNs) * 1e-9f).coerceIn(0f, 0.05f)
        if (dt <= 0f) return

        val wx = event.values[0]
        val wy = event.values[1]
        // Filter stationary MEMS drift noise (< ~0.012 rad/s)
        val fx = if (abs(wx) < 0.012f) 0f else wx
        val fy = if (abs(wy) < 0.012f) 0f else wy
        if (fx == 0f && fy == 0f) return

        // Project dF = omega x (0, 0, -1) = (-wy, wx, 0) onto current landscape screen axes.
        // Scale factor converts rad/frame into equivalent touch-drag units (0.005 rad/unit in nativeOnTouchDrag).
        val gain = 220f * sensitivity.coerceIn(0.2f, 3.5f) * dt
        val dx: Float
        val dy: Float
        when (rotationProvider()) {
            Surface.ROTATION_270 -> {
                dx = fx * gain
                dy = -fy * gain
            }
            Surface.ROTATION_0 -> {
                dx = -fy * gain
                dy = -fx * gain
            }
            Surface.ROTATION_180 -> {
                dx = fy * gain
                dy = fx * gain
            }
            else -> { // Surface.ROTATION_90 (standard landscape)
                dx = -fx * gain
                dy = fy * gain
            }
        }
        if (dx != 0f || dy != 0f) {
            onAimDelta(dx, dy)
        }
    }

    override fun onAccuracyChanged(sensor: Sensor?, accuracy: Int) = Unit

    companion object {
        @Suppress("DEPRECATION")
        fun currentDisplayRotation(context: Context): Int {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                try {
                    context.display?.let { return it.rotation }
                } catch (_: Exception) {
                }
            }
            val wm = context.getSystemService(Context.WINDOW_SERVICE) as? WindowManager
            return wm?.defaultDisplay?.rotation ?: Surface.ROTATION_90
        }
    }
}
