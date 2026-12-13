/* SPDX-License-Identifier: Apache-2.0 */
package io.github.miner7222.pen

import android.app.ActivityManager
import android.app.KeyguardManager
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.hardware.input.InputManager
import android.os.Handler
import android.os.PowerManager
import android.os.SystemClock
import android.os.UserHandle
import android.provider.Settings
import android.util.Log
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent

internal class PenTailButton(
    private val context: Context,
    private val handler: Handler,
    private val blocked: () -> Boolean,
) {
    private val input = context.getSystemService(InputManager::class.java)
    private val power = context.getSystemService(PowerManager::class.java)
    private val keyguard = context.getSystemService(KeyguardManager::class.java)
    private val presses = mutableSetOf<Int>()
    private val canceledPresses = mutableSetOf<Int>()
    private val pending = mutableMapOf<Int, Click>()
    private var erasing = false

    private inner class Click(
        val device: Int,
        val time: Long,
        val user: Int,
        val target: String,
        val pressed: Boolean,
    ) : Runnable {
        override fun run() {
            if (pending[device] !== this) return
            pending.remove(device)
            if (!pressed) return
            try {
                if (eligible(user) && target == PenSettings.tailApp(context, user)) openNotes()
            } catch (e: RuntimeException) {
                Log.w(TAG, "Cannot open notes", e)
            }
        }
    }

    fun reset() {
        pending.values.forEach { handler.removeCallbacks(it) }
        presses.clear()
        canceledPresses.clear()
        pending.clear()
        erasing = false
    }

    fun cancel(device: Int) {
        presses.remove(device)
        canceledPresses.remove(device)
        pending.remove(device)?.let { handler.removeCallbacks(it) }
    }

    fun motion(event: MotionEvent) {
        erasing = event.actionMasked != MotionEvent.ACTION_UP &&
            event.actionMasked != MotionEvent.ACTION_CANCEL &&
            event.actionMasked != MotionEvent.ACTION_HOVER_EXIT &&
            event.getToolType(0) == MotionEvent.TOOL_TYPE_ERASER
        if (erasing) {
            canceledPresses.addAll(presses)
            presses.clear()
            pending.values.forEach { handler.removeCallbacks(it) }
            pending.clear()
        }
    }

    private fun eligible(user: Int) = !erasing && !blocked() && power.isInteractive &&
        !keyguard.isKeyguardLocked && user == ActivityManager.getCurrentUser() &&
        Settings.Secure.getIntForUser(context.contentResolver,
            Settings.Secure.STYLUS_BUTTONS_ENABLED, 1, user) != 0

    fun report(intent: Intent) {
        val id = intent.getIntExtra("device", -1)
        val user = intent.getIntExtra(Intent.EXTRA_USER_HANDLE, -1)
        val time = intent.getLongExtra("time", -1L)
        val target = intent.getStringExtra("target")
        val press = intent.getBooleanExtra("press", false)
        try {
            val device = input.getInputDevice(id)
            if (target.isNullOrEmpty() || time < 0 || !eligible(user) ||
                device == null || device.isVirtual || device.vendorId != PenHapticProtocol.VID ||
                device.productId != PenHapticProtocol.PID ||
                target != PenSettings.tailApp(context, user)) {
                cancel(id)
                if (press && device != null) canceledPresses.add(id)
                return
            }
            if (press) {
                canceledPresses.remove(id)
                presses.add(id)
                return
            }

            // An eraser stroke can end before the corresponding HID release arrives.
            if (canceledPresses.remove(id)) return
            // Measure release reports, allowing 50 ms for a second report already in transit.
            val pressed = presses.remove(id)
            val previous = pending[id]
            if (previous != null) {
                handler.removeCallbacks(previous)
                if (previous.pressed == pressed && previous.user == user && previous.target == target &&
                    time - previous.time in 1L..500L) {
                    pending.remove(id)
                    if (!launch(user, target)) openNotes()
                    return
                }
                previous.run()
            }
            val click = Click(id, time, user, target, pressed)
            pending[id] = click
            handler.postAtTime(click, time + 550L)
        } catch (e: RuntimeException) {
            cancel(id)
            Log.w(TAG, "Cannot handle tail button", e)
        }
    }

    private fun launch(user: Int, target: String): Boolean {
        val component = ComponentName.unflattenFromString(target) ?: return false
        val handle = UserHandle.of(user)
        val pm = context.createContextAsUser(handle, 0).packageManager
        val launcher = Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER)
            .setPackage(component.packageName)
        if (pm.queryIntentActivities(launcher, 0).none {
                it.activityInfo.exported && it.activityInfo.permission == null &&
                    it.activityInfo.name == component.className &&
                    it.activityInfo.packageName == component.packageName
            }) return false
        return try {
            context.startActivityAsUser(Intent.makeMainActivity(component)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_RESET_TASK_IF_NEEDED),
                handle)
            true
        } catch (e: RuntimeException) {
            Log.w(TAG, "Cannot launch tail shortcut", e)
            false
        }
    }

    private fun openNotes() {
        val now = SystemClock.uptimeMillis()
        val down = KeyEvent(now, now, KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_STYLUS_BUTTON_TAIL,
            0, 0, -1, 0, KeyEvent.FLAG_FROM_SYSTEM, InputDevice.SOURCE_KEYBOARD)
        if (input.injectInputEvent(down, InputManager.INJECT_INPUT_EVENT_MODE_ASYNC)) {
            input.injectInputEvent(KeyEvent.changeAction(down, KeyEvent.ACTION_UP),
                InputManager.INJECT_INPUT_EVENT_MODE_ASYNC)
        }
    }

    private companion object {
        const val TAG = "PenTailButton"
    }
}
