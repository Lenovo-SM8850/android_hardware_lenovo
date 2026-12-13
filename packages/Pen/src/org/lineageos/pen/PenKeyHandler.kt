/*
 * SPDX-License-Identifier: Apache-2.0
 */
package org.lineageos.pen

import android.app.ActivityManager
import android.app.ActivityTaskManager
import android.app.KeyguardManager
import android.content.Context
import android.content.Intent
import android.hardware.input.InputManager
import android.os.Handler
import android.os.PowerManager
import android.os.UserHandle
import android.provider.Settings
import android.util.Log
import android.view.Display
import android.view.InputDevice
import android.view.KeyEvent
import com.android.internal.os.DeviceKeyHandler

class PenKeyHandler(private val context: Context) : DeviceKeyHandler {
    private val handler = Handler(context.mainLooper)
    // Injection replaces the device ID. Match the original UP before sending a fallback.
    private data class Release(val code: Int, val scan: Int, val down: Long, val time: Long)
    private val releases = LinkedHashSet<Release>()
    private val active = mutableMapOf<Pair<Int, Int>, Int>()

    override fun handleKeyEvent(event: KeyEvent): KeyEvent? {
        if (event.action != KeyEvent.ACTION_DOWN && event.action != KeyEvent.ACTION_UP) return event
        val code = event.keyCode
        if (code !in KeyEvent.KEYCODE_MACRO_1..KeyEvent.KEYCODE_MACRO_4 &&
            code !in KeyEvent.KEYCODE_F13..KeyEvent.KEYCODE_F24 &&
            code != KeyEvent.KEYCODE_COPY && code != KeyEvent.KEYCODE_PASTE) return event
        val device = event.device ?: return event
        if (device.vendorId != 0x17ef || device.isVirtual) return event
        val button = when (device.productId) {
            0x617f -> when (code) {
                KeyEvent.KEYCODE_MACRO_1 -> 601
                KeyEvent.KEYCODE_MACRO_2 -> 602
                KeyEvent.KEYCODE_MACRO_3 -> 603
                KeyEvent.KEYCODE_MACRO_4 -> 605
                else -> return event
            }
            0x622e -> when (code) {
                KeyEvent.KEYCODE_MACRO_1 -> 601
                KeyEvent.KEYCODE_F13 -> 610
                KeyEvent.KEYCODE_F14 -> 611
                KeyEvent.KEYCODE_F15 -> 623
                KeyEvent.KEYCODE_PASTE -> 612
                KeyEvent.KEYCODE_COPY -> 613
                KeyEvent.KEYCODE_F16 -> 616
                KeyEvent.KEYCODE_F17 -> 617
                KeyEvent.KEYCODE_F18 -> 618
                KeyEvent.KEYCODE_F19 -> 619
                KeyEvent.KEYCODE_F20 -> 620
                KeyEvent.KEYCODE_F21 -> 621
                KeyEvent.KEYCODE_F22 -> 622
                KeyEvent.KEYCODE_F24 -> 624
                KeyEvent.KEYCODE_F23 -> 625
                else -> return event
            }
            else -> return event
        }
        if (event.repeatCount > 0 && event.action == KeyEvent.ACTION_DOWN) return null
        // Keep task and settings lookups off the input thread.
        val copy = KeyEvent(event)
        handler.post {
            try {
                dispatch(copy, button)
            } catch (e: RuntimeException) {
                Log.w(TAG, "Cannot dispatch pen button $button", e)
            }
        }
        return null
    }

    private fun dispatch(event: KeyEvent, button: Int) {
        val down = event.action == KeyEvent.ACTION_DOWN
        if (button == 605) {
            if (down && !event.isCanceled) {
                context.startServiceAsUser(Intent(PenService.ACTION_LINK_NOTICE)
                    .setClassName("org.lineageos.pen", "org.lineageos.pen.PenService"),
                    UserHandle.SYSTEM)
            }
            return
        }
        val id = event.deviceId to button
        // Keep the same target key through UP even if the app or setting changes.
        val target = if (down) {
            active.remove(id)
            val user = ActivityManager.getCurrentUser()
            if (event.isCanceled || Settings.Secure.getIntForUser(context.contentResolver,
                    Settings.Secure.STYLUS_BUTTONS_ENABLED, 1, user) == 0) return
            val session = Settings.Secure.getStringForUser(
                context.contentResolver, "touch_policy_session", user)
            if (!session.isNullOrEmpty() && Settings.Secure.getIntForUser(
                    context.contentResolver, "game_pen_input", 0, user) != 1) return
            if (button == 601 && !PenSettings.eraserEnabled(context, user)) return
            if (button == 623 || button == 624) {
                val app = PenSettings.tailApp(context, user)
                if (!app.isNullOrEmpty() && context.getSystemService(PowerManager::class.java).isInteractive &&
                    !context.getSystemService(KeyguardManager::class.java).isKeyguardLocked) {
                    context.startServiceAsUser(Intent(PenService.ACTION_TAIL_BUTTON)
                        .setClassName("org.lineageos.pen", "org.lineageos.pen.PenService")
                        .putExtra(Intent.EXTRA_USER_HANDLE, user)
                        .putExtra("device", event.deviceId)
                        .putExtra("time", event.eventTime)
                        .putExtra("press", button == 623)
                        .putExtra("target", app), UserHandle.SYSTEM)
                    return
                }
            }
            when {
                button == 623 -> KeyEvent.KEYCODE_STYLUS_BUTTON_TAIL
                button == 612 && !usesPenSlides() -> KeyEvent.KEYCODE_PASTE
                button == 613 && !usesPenSlides() -> KeyEvent.KEYCODE_COPY
                else -> button
            }
        } else active.remove(id) ?: return
        val key = KeyEvent(
            event.downTime, event.eventTime, event.action, target,
            0, event.metaState, event.deviceId, event.scanCode, event.flags,
            event.source.takeIf { it != InputDevice.SOURCE_UNKNOWN } ?: InputDevice.SOURCE_KEYBOARD,
        )
        val input = context.getSystemService(InputManager::class.java)
        val release = if (!down && !key.isCanceled && target in 601..603) {
            Release(target, key.scanCode, key.downTime, key.eventTime)
        } else null
        if (release != null) synchronized(releases) {
            if (releases.size >= 16) releases.remove(releases.first())
            releases.add(release)
        }
        if (input.injectInputEvent(key, InputManager.INJECT_INPUT_EVENT_MODE_ASYNC)) {
            if (down) active[id] = target
        } else {
            if (release != null) synchronized(releases) { releases.remove(release) }
            Log.w(TAG, "Cannot inject pen button $button")
        }
    }

    override fun onUnhandledKeyUp(event: KeyEvent, windowOwnerUid: Int) {
        val code = event.keyCode
        if (code !in 601..603 || event.isCanceled) return
        val release = Release(code, event.scanCode, event.downTime, event.eventTime)
        if (!synchronized(releases) { releases.remove(release) }) return
        handler.post {
            try {
                val user = UserHandle.getUserId(windowOwnerUid)
                if (user != ActivityManager.getCurrentUser()) return@post
                val pkg = context.packageManager.getPackagesForUid(windowOwnerUid)
                    ?.singleOrNull() ?: return@post
                val intent = Intent("lenovo.intent.action.INPUT_DEVICE_CLICK_STATE_CHANGED")
                    .setPackage(pkg)
                    .addFlags(Intent.FLAG_RECEIVER_FOREGROUND)
                    .putExtra("lenovo.intent.extra.DEVICE_TYPE", 0)
                    .putExtra("lenovo.intent.extra.LENOVO_DEVICE", true)
                    .putExtra("remote_state", 0)
                    .putExtra("lenovo.intent.extra.DEVICE_KEYTIMES_STATE",
                        if (code == 603) 0 else code - 600)
                    .putExtra("lenovo.intent.extra.LENOVO_LONGLICK_STATE", code == 603)
                    .putExtra("lenovo.intent.extra.LENOVO_KEY_TYPE", 0)
                    .putExtra("lenovo.intent.extra.LENOVO_WAKEUP", false)
                context.sendBroadcastAsUser(intent, UserHandle.of(user))
            } catch (e: RuntimeException) {
                Log.w(TAG, "Cannot deliver unhandled pen click", e)
            }
        }
    }

    private fun usesPenSlides(): Boolean {
        val task = ActivityTaskManager.getInstance().getTasks(1, false, false, Display.DEFAULT_DISPLAY)
            .firstOrNull() ?: return false
        return task.isVisible && when (task.topActivity?.packageName) {
            "com.goodnotes.android.app", "com.lenovo.pen.api" -> true
            else -> false
        }
    }

    companion object {
        private const val TAG = "PenKeyHandler"
    }
}
