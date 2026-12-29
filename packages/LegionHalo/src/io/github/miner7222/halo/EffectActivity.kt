// SPDX-License-Identifier: Apache-2.0

package io.github.miner7222.halo

import android.content.SharedPreferences
import android.database.ContentObserver
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.UserHandle
import android.provider.Settings
import android.view.Gravity
import android.widget.TextView
import androidx.preference.ListPreference
import androidx.preference.PreferenceCategory
import androidx.preference.PreferenceViewHolder
import com.android.settingslib.widget.SliderPreference
import com.google.android.material.slider.LabelFormatter

class EffectActivity : HaloPageActivity(R.string.light_effect, ::EffectFragment)

class EffectFragment : HaloPageFragment() {
    private lateinit var colourGrid: ColourGridPreference
    private lateinit var speed: SliderPreference
    private val reactiveObserver = object : ContentObserver(Handler(Looper.getMainLooper())) {
        override fun onChange(selfChange: Boolean) {
            if (isAdded) updateStates()
        }
    }
    private val settingsListener = SharedPreferences.OnSharedPreferenceChangeListener { _, key ->
        if (key == "colours") updateColours() else updateStates()
    }

    override fun onCreatePreferences(savedInstanceState: Bundle?, rootKey: String?) {
        preparePreferences()
        val context = requireContext()
        val screen = preferenceManager.createPreferenceScreen(context)
        preferenceScreen = screen
        // The speed is stored as the same "0".."2" string the ring controller reads.
        val speedNames = arrayOf(getString(R.string.slow), getString(R.string.normal), getString(R.string.fast))
        speed = object : SliderPreference(context) {
            override fun onBindViewHolder(holder: PreferenceViewHolder) {
                super.onBindViewHolder(holder)
                // Without RTL support, TextView uses gravity instead of the layout's viewEnd.
                (holder.findViewById(android.R.id.text2) as? TextView)?.gravity = Gravity.END
            }
        }.apply {
            key = "speed"
            isPersistent = false
            setTitle(R.string.speed)
            min = 0
            max = 2
            sliderIncrement = 1
            setTickVisible(true)
            setTextStart(R.string.slow)
            setTextEnd(R.string.fast)
            showSliderValue = true
            setLabelFormater(LabelFormatter { value -> speedNames[value.toInt().coerceIn(0, 2)] })
            value = RingController.preferences.getString("speed", "1")!!.toInt().coerceIn(0, 2)
            setOnPreferenceChangeListener { _, newValue ->
                RingController.preferences.edit().putString("speed", (newValue as Int).toString()).apply()
                true
            }
        }
        colourGrid = ColourGridPreference(context).apply {
            key = "colours_grid"
            colours = ColourPalette.load()
            onSelect = { index ->
                ColourPickerDialog.newInstance(index, ColourPalette.load()[index]).show(
                    parentFragmentManager, "colour_picker")
            }
            onMove = { from, to -> moveColour(from, to) }
        }
        val effect = ListPreference(context).apply {
            key = "effect"
            setTitle(R.string.effect)
            setDialogTitle(R.string.effect)
            entries = arrayOf(getString(R.string.static_colour), getString(R.string.breathing),
                getString(R.string.rainbow), getString(R.string.colour_cycle))
            entryValues = arrayOf("0", "1", "2", "3")
            setDefaultValue("2")
            summaryProvider = ListPreference.SimpleSummaryProvider.getInstance()
        }
        screen.addPreference(effect)
        val colourGroup = PreferenceCategory(context).apply {
            setTitle(R.string.colours)
        }
        screen.addPreference(colourGroup)
        colourGroup.addPreference(colourGrid)
        screen.addPreference(speed)
        updateStates()
    }

    private fun updateStates() {
        val preferences = RingController.preferences
        val type = preferences.getString("effect", "2")!!
        val enabled = RingController.enabled()
        val targets = preferences.getBoolean("react_music", true) || preferences.getBoolean("react_games", true)
        val reacting = ReactiveSettings.enabled(requireContext()) && targets
        // Rainbow rotation has a fixed speed, so its slider stays visible but disabled.
        val hasSpeed = type == "1" || type == "3"
        speed.isEnabled = hasSpeed
        speed.summary = if (hasSpeed) null else getString(R.string.speed_unavailable)
        // Without the light effect switch, reactions still use only the first colour.
        val multiple = (type == "2" || type == "3") && (enabled || !reacting)
        if (colourGrid.multiple != multiple) colourGrid.multiple = multiple
    }

    // Moving a colour keeps the slots in place and shifts the colours between them.
    private fun moveColour(from: Int, to: Int) {
        val palette = ColourPalette.load().toMutableList()
        if (!colourGrid.multiple || from !in palette.indices || to !in palette.indices || from == to) return
        palette.add(to, palette.removeAt(from))
        ColourPalette.save(palette)
    }

    private fun updateColours() {
        colourGrid.colours = ColourPalette.load()
    }

    override fun onStart() {
        super.onStart()
        requireContext().contentResolver.registerContentObserver(
            Settings.Secure.getUriFor(ReactiveSettings.ENABLED), false,
            reactiveObserver, UserHandle.USER_SYSTEM
        )
        RingController.preferences.registerOnSharedPreferenceChangeListener(settingsListener)
        speed.value = RingController.preferences.getString("speed", "1")!!.toInt().coerceIn(0, 2)
        updateColours()
        updateStates()
    }

    override fun onStop() {
        requireContext().contentResolver.unregisterContentObserver(reactiveObserver)
        RingController.preferences.unregisterOnSharedPreferenceChangeListener(settingsListener)
        super.onStop()
    }
}

internal fun effectNameRes(type: String?): Int = when (type) {
    "0" -> R.string.static_colour
    "1" -> R.string.breathing
    "3" -> R.string.colour_cycle
    else -> R.string.rainbow
}
