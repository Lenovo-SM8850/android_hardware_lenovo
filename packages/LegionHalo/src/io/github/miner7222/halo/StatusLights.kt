// SPDX-License-Identifier: Apache-2.0

package io.github.miner7222.halo

import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.database.ContentObserver
import android.os.UserHandle
import android.provider.Settings
import lineageos.providers.LineageSettings

internal object StatusLights {
    private const val LINEAGEPARTS_PACKAGE = "org.lineageos.lineageparts"
    private const val LINEAGEPARTS_ACTIVITY = "$LINEAGEPARTS_PACKAGE.PartsActivity"
    private const val PARTS_ACTION_PREFIX = "$LINEAGEPARTS_PACKAGE.parts"

    private val uris = listOf(
        Settings.System.getUriFor(Settings.System.NOTIFICATION_LIGHT_PULSE),
        LineageSettings.System.getUriFor(LineageSettings.System.NOTIFICATION_LIGHT_SCREEN_ON),
        LineageSettings.System.getUriFor(LineageSettings.System.BATTERY_LIGHT_ENABLED),
    )

    // Missing keys default to what NotificationManagerService (0) and BatteryService (1) read.
    fun notificationEnabled(context: Context): Boolean = Settings.System.getIntForUser(
        context.contentResolver, Settings.System.NOTIFICATION_LIGHT_PULSE, 0, UserHandle.USER_SYSTEM
    ) == 1

    fun setNotificationEnabled(context: Context, enabled: Boolean): Boolean =
        UserHandle.myUserId() == UserHandle.USER_SYSTEM && try {
            Settings.System.putIntForUser(
                context.contentResolver, Settings.System.NOTIFICATION_LIGHT_PULSE,
                if (enabled) 1 else 0, UserHandle.USER_SYSTEM
            )
        } catch (_: SecurityException) {
            false
        } catch (_: IllegalArgumentException) {
            false
        }

    fun notificationScreenOn(context: Context): Boolean = LineageSettings.System.getIntForUser(
        context.contentResolver, LineageSettings.System.NOTIFICATION_LIGHT_SCREEN_ON, 0, UserHandle.USER_SYSTEM
    ) == 1

    fun batteryEnabled(context: Context): Boolean = LineageSettings.System.getIntForUser(
        context.contentResolver, LineageSettings.System.BATTERY_LIGHT_ENABLED, 1, UserHandle.USER_SYSTEM
    ) == 1

    fun setBatteryEnabled(context: Context, enabled: Boolean): Boolean =
        UserHandle.myUserId() == UserHandle.USER_SYSTEM && try {
            LineageSettings.System.putIntForUser(
                context.contentResolver, LineageSettings.System.BATTERY_LIGHT_ENABLED,
                if (enabled) 1 else 0, UserHandle.USER_SYSTEM
            )
        } catch (_: SecurityException) {
            false
        } catch (_: IllegalArgumentException) {
            false
        }

    fun observe(context: Context, observer: ContentObserver) {
        val resolver = context.contentResolver
        for (uri in uris) {
            resolver.registerContentObserver(uri, false, observer, UserHandle.USER_SYSTEM)
        }
    }

    fun unobserve(context: Context, observer: ContentObserver) {
        context.contentResolver.unregisterContentObserver(observer)
    }

    fun notificationIntent(): Intent = partIntent("notification_lights")

    fun batteryIntent(): Intent = partIntent("battery_lights")

    fun resolves(context: Context, intent: Intent): Boolean =
        context.packageManager.resolveActivity(intent, 0) != null

    private fun partIntent(key: String): Intent =
        Intent("$PARTS_ACTION_PREFIX.$key").setComponent(
            ComponentName(LINEAGEPARTS_PACKAGE, LINEAGEPARTS_ACTIVITY)
        )
}
