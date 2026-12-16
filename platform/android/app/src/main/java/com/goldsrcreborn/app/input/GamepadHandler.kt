package com.goldsrcreborn.app.input

import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import com.goldsrcreborn.app.data.NativeEngineBridge
import kotlin.math.abs

class GamepadHandler(
    private val engine: NativeEngineBridge,
    private val onToggleMenu: () -> Unit,
    private val onToggleCrouch: () -> Unit,
    private val onToggleSprint: () -> Unit
) {
    private var lastTriggerFire = false
    private var lastTriggerAltFire = false
    private var lastHatX = 0f
    private var lastHatY = 0f

    var rightStickX: Float = 0f
        private set
    var rightStickY: Float = 0f
        private set

    fun handleKeyEvent(event: KeyEvent): Boolean {
        val isGamepad = (event.source and InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD ||
            (event.source and InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
        if (!isGamepad) return false

        val isDown = event.action == KeyEvent.ACTION_DOWN
        val isUp = event.action == KeyEvent.ACTION_UP
        if (!isDown && !isUp) return false
        if (isDown && event.repeatCount > 0) return true

        return when (event.keyCode) {
            KeyEvent.KEYCODE_BUTTON_A -> {
                engine.setJump(isDown)
                true
            }
            KeyEvent.KEYCODE_BUTTON_B -> {
                if (isDown) onToggleCrouch()
                true
            }
            KeyEvent.KEYCODE_BUTTON_X -> {
                if (isDown) engine.triggerReload()
                true
            }
            KeyEvent.KEYCODE_BUTTON_Y -> {
                if (isDown) engine.cycleWeapon()
                true
            }
            KeyEvent.KEYCODE_BUTTON_R1, KeyEvent.KEYCODE_BUTTON_R2 -> {
                engine.setFire(isDown)
                true
            }
            KeyEvent.KEYCODE_BUTTON_L1 -> {
                engine.setAltFire(isDown)
                true
            }
            KeyEvent.KEYCODE_BUTTON_L2 -> {
                engine.setUse(isDown)
                true
            }
            KeyEvent.KEYCODE_BUTTON_THUMBL -> {
                if (isDown) onToggleSprint()
                true
            }
            KeyEvent.KEYCODE_BUTTON_THUMBR -> {
                engine.setUse(isDown)
                true
            }
            KeyEvent.KEYCODE_BUTTON_START, KeyEvent.KEYCODE_MENU -> {
                if (isDown) onToggleMenu()
                true
            }
            KeyEvent.KEYCODE_BUTTON_SELECT -> {
                if (isDown) engine.executeCommand("scores")
                true
            }
            KeyEvent.KEYCODE_DPAD_UP -> {
                if (isDown) engine.cycleWeapon()
                true
            }
            KeyEvent.KEYCODE_DPAD_DOWN -> {
                if (isDown) engine.triggerReload()
                true
            }
            else -> false
        }
    }

    fun handleGenericMotionEvent(event: MotionEvent, deadzone: Float = 0.12f): Boolean {
        val isJoystick = (event.source and InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK ||
            (event.source and InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
        if (!isJoystick || event.action != MotionEvent.ACTION_MOVE) return false

        val lx = applyDeadzone(event.getAxisValue(MotionEvent.AXIS_X), deadzone)
        val ly = applyDeadzone(event.getAxisValue(MotionEvent.AXIS_Y), deadzone)
        engine.setMoveInput(-ly, lx)

        val rxRaw = event.getAxisValue(MotionEvent.AXIS_Z).let {
            if (abs(it) > 0.01f) it else event.getAxisValue(MotionEvent.AXIS_RX)
        }
        val ryRaw = event.getAxisValue(MotionEvent.AXIS_RZ).let {
            if (abs(it) > 0.01f) it else event.getAxisValue(MotionEvent.AXIS_RY)
        }
        rightStickX = applyDeadzone(rxRaw, deadzone)
        rightStickY = applyDeadzone(ryRaw, deadzone)

        val rTrig = maxOf(
            event.getAxisValue(MotionEvent.AXIS_RTRIGGER),
            event.getAxisValue(MotionEvent.AXIS_GAS)
        )
        val fireNow = rTrig > 0.35f
        if (fireNow != lastTriggerFire) {
            lastTriggerFire = fireNow
            engine.setFire(fireNow)
        }

        val lTrig = maxOf(
            event.getAxisValue(MotionEvent.AXIS_LTRIGGER),
            event.getAxisValue(MotionEvent.AXIS_BRAKE)
        )
        val altFireNow = lTrig > 0.35f
        if (altFireNow != lastTriggerAltFire) {
            lastTriggerAltFire = altFireNow
            engine.setAltFire(altFireNow)
        }

        val hatY = event.getAxisValue(MotionEvent.AXIS_HAT_Y)
        if (hatY < -0.5f && lastHatY >= -0.5f) {
            engine.cycleWeapon()
        } else if (hatY > 0.5f && lastHatY <= 0.5f) {
            engine.triggerReload()
        }
        lastHatY = hatY
        lastHatX = event.getAxisValue(MotionEvent.AXIS_HAT_X)

        return true
    }

    fun reset() {
        rightStickX = 0f
        rightStickY = 0f
        lastTriggerFire = false
        lastTriggerAltFire = false
        lastHatX = 0f
        lastHatY = 0f
    }

    private fun applyDeadzone(value: Float, deadzone: Float): Float {
        val dz = deadzone.coerceIn(0f, 0.95f)
        if (abs(value) <= dz) return 0f
        val sign = if (value >= 0f) 1f else -1f
        return ((abs(value) - dz) / (1f - dz)).coerceIn(0f, 1f) * sign
    }
}
