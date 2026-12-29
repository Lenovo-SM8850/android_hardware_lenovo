// SPDX-License-Identifier: Apache-2.0

package io.github.miner7222.halo

import android.content.SharedPreferences
import android.os.Bundle
import androidx.preference.SwitchPreferenceCompat

class ReactionsActivity : HaloPageActivity(R.string.media_and_games, ::ReactionsFragment)

class ReactionsFragment : HaloPageFragment() {
    private lateinit var rhythm: SwitchPreferenceCompat
    private val settingsListener = SharedPreferences.OnSharedPreferenceChangeListener { _, _ ->
        updateStates()
    }

    override fun onCreatePreferences(savedInstanceState: Bundle?, rootKey: String?) {
        preparePreferences()
        val context = requireContext()
        val screen = preferenceManager.createPreferenceScreen(context)
        preferenceScreen = screen
        listOf(
            "react_music" to R.string.react_music,
            "react_games" to R.string.react_games,
            "react_rhythm" to R.string.react_rhythm,
        ).forEach { (setting, title) ->
            val option = SwitchPreferenceCompat(context).apply {
                key = setting
                setTitle(title)
                setDefaultValue(true)
            }
            screen.addPreference(option)
            if (setting == "react_rhythm") rhythm = option
        }
        updateStates()
    }

    private fun updateStates() {
        val preferences = RingController.preferences
        val targets = preferences.getBoolean("react_music", true) || preferences.getBoolean("react_games", true)
        rhythm.isEnabled = targets
        rhythm.summary = if (targets) null else getString(R.string.react_rhythm_unavailable)
    }

    override fun onStart() {
        super.onStart()
        RingController.preferences.registerOnSharedPreferenceChangeListener(settingsListener)
        updateStates()
    }

    override fun onStop() {
        RingController.preferences.unregisterOnSharedPreferenceChangeListener(settingsListener)
        super.onStop()
    }
}
