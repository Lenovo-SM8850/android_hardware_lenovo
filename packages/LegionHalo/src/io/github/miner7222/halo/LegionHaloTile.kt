// SPDX-License-Identifier: Apache-2.0

package io.github.miner7222.halo

import android.content.SharedPreferences
import android.os.UserHandle
import android.service.quicksettings.Tile
import android.service.quicksettings.TileService

class LegionHaloTile : TileService() {
    private val listener = SharedPreferences.OnSharedPreferenceChangeListener { _, _ -> update() }
    override fun onStartListening() {
        super.onStartListening()
        RingController.preferences.registerOnSharedPreferenceChangeListener(listener)
        update()
    }
    override fun onStopListening() {
        RingController.preferences.unregisterOnSharedPreferenceChangeListener(listener)
        super.onStopListening()
    }
    override fun onClick() {
        super.onClick()
        RingController.preferences.edit().apply {
            putBoolean("enabled", !active())
            if (!active()) putBoolean("ring_enabled", true)
        }.apply()
        update()
    }
    private fun active() = RingController.ringEnabled() && RingController.enabled()
    private fun update() {
        val tile = qsTile ?: return
        tile.state = when {
            UserHandle.myUserId() != UserHandle.USER_SYSTEM -> Tile.STATE_UNAVAILABLE
            active() -> Tile.STATE_ACTIVE
            else -> Tile.STATE_INACTIVE
        }
        tile.subtitle = if (active() && !RingController.allowed()) getString(R.string.paused)
            else if (!RingController.connected) getString(R.string.service_unavailable) else null
        tile.updateTile()
    }
}
