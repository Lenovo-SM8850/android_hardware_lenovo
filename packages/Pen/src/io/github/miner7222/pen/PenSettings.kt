/* SPDX-License-Identifier: Apache-2.0 */
package io.github.miner7222.pen

import android.app.ActivityManager
import android.content.Context
import android.provider.Settings

// Per-user pen preferences. Stock stores these in Global; our keys stay in Secure.
internal object PenSettings {
    const val REFRESH_RATE_LIMIT = "pen_refresh_rate_limit"
    const val TAIL_APP = "pen_tail_double_press_app"
    const val ERASER = "pen_eraser_enabled"
    const val WRITING_HAPTICS = "pen_writing_haptics_enabled"
    const val HAPTIC_LEVEL = "pen_writing_haptics_level"
    const val DEFAULT_HAPTIC_LEVEL = 3
    const val MIN_HAPTIC_LEVEL = 1
    const val MAX_HAPTIC_LEVEL = 5

    fun refreshRate(context: Context) =
        context.getString(R.string.config_penSupportedRefreshRate).toFloatOrNull()
            ?.takeIf { it.isFinite() && it > 0f }

    fun user() = ActivityManager.getCurrentUser()

    fun tailApp(context: Context, user: Int): String? =
        Settings.Secure.getStringForUser(context.contentResolver, TAIL_APP, user)

    fun setTailApp(context: Context, user: Int, component: String) =
        Settings.Secure.putStringForUser(context.contentResolver, TAIL_APP, component, user)

    fun eraserEnabled(context: Context, user: Int = user()) =
        getInt(context, ERASER, 1, user) != 0

    fun writingHaptics(context: Context, user: Int = user()): Boolean =
        getInt(context, WRITING_HAPTICS, 1, user) != 0

    fun hapticLevel(context: Context, user: Int = user()): Int =
        getInt(context, HAPTIC_LEVEL, DEFAULT_HAPTIC_LEVEL, user)
            .coerceIn(MIN_HAPTIC_LEVEL, MAX_HAPTIC_LEVEL)

    fun enabled(context: Context, key: String, user: Int) = getInt(context, key, 1, user) != 0

    fun setEnabled(context: Context, key: String, user: Int, enabled: Boolean) =
        putInt(context, key, if (enabled) 1 else 0, user)

    fun setHapticLevel(context: Context, user: Int, level: Int) =
        putInt(context, HAPTIC_LEVEL, level.coerceIn(MIN_HAPTIC_LEVEL, MAX_HAPTIC_LEVEL), user)

    // The haptics toggle used to default to off. Only users that never stored a value move to the
    // stock on-by-default; an explicit 0 from the old Settings toggle is left alone.
    fun migrate(context: Context, user: Int) {
        try {
            if (Settings.Secure.getStringForUser(context.contentResolver, WRITING_HAPTICS, user) == null) {
                Settings.Secure.putIntForUser(context.contentResolver, WRITING_HAPTICS, 1, user)
            }
        } catch (e: RuntimeException) {
            android.util.Log.w("PenSettings", "Cannot migrate pen haptics default", e)
        }
    }

    private fun getInt(context: Context, key: String, def: Int, user: Int): Int = try {
        Settings.Secure.getIntForUser(context.contentResolver, key, def, user)
    } catch (e: RuntimeException) {
        android.util.Log.w("PenSettings", "Cannot read $key", e)
        def
    }

    private fun putInt(context: Context, key: String, value: Int, user: Int): Boolean {
        return try {
            Settings.Secure.putIntForUser(context.contentResolver, key, value, user)
        } catch (e: RuntimeException) {
            android.util.Log.w("PenSettings", "Cannot write $key", e)
            false
        }
    }
}
