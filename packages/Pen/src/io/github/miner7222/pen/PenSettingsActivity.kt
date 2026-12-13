/* SPDX-License-Identifier: Apache-2.0 */
package io.github.miner7222.pen

import android.bluetooth.BluetoothDevice
import android.content.Intent
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.ResultReceiver
import android.os.UserHandle
import androidx.preference.PreferenceCategory
import androidx.preference.SwitchPreferenceCompat
import com.android.settingslib.collapsingtoolbar.CollapsingToolbarBaseActivity
import com.android.settingslib.widget.SettingsBasePreferenceFragment
import com.android.settingslib.widget.SliderPreference
import com.google.android.material.slider.LabelFormatter

class PenSettingsActivity : CollapsingToolbarBaseActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val frame = com.android.settingslib.collapsingtoolbar.R.id.content_frame
        if (supportFragmentManager.findFragmentById(frame) == null) {
            supportFragmentManager.beginTransaction().add(frame, PenSettingsFragment()).commit()
        }
    }
}

class PenSettingsFragment : SettingsBasePreferenceFragment() {
    private val user get() = requireContext().userId

    override fun onCreatePreferences(savedInstanceState: Bundle?, rootKey: String?) {
        preferenceManager.setStorageDeviceProtected()
        preferenceManager.sharedPreferencesName = "pen_settings"
        preferenceScreen = preferenceManager.createPreferenceScreen(requireContext())
        showSettings(0)
    }

    override fun onResume() {
        super.onResume()
        val device = requireActivity().intent.getParcelableExtra(
            BluetoothDevice.EXTRA_DEVICE, BluetoothDevice::class.java)
        val receiver = object : ResultReceiver(Handler(Looper.getMainLooper())) {
            override fun onReceiveResult(resultCode: Int, resultData: Bundle?) {
                if (isResumed) showSettings(resultCode)
            }
        }
        val context = requireContext()
        val query = Intent(context, PenService::class.java)
            .setAction(PenService.ACTION_QUERY_MODEL)
            .putExtra(BluetoothDevice.EXTRA_DEVICE, device)
            .putExtra(Intent.EXTRA_RESULT_RECEIVER, receiver)
        try {
            if (context.startServiceAsUser(query, UserHandle.SYSTEM) == null) showSettings(0)
        } catch (e: RuntimeException) {
            android.util.Log.w("PenSettings", "Cannot query paired pen", e)
            showSettings(0)
        }
    }

    private fun showSettings(product: Int) {
        val context = requireContext()
        val screen = requireNotNull(preferenceScreen)
        screen.removeAll()
        val pro = product == PenHapticProtocol.PID
        val vibration = pro && resources.getBoolean(R.bool.config_penWritingHapticsSupported)
        val cap = PenSettings.refreshRate(context) != null

        if (cap || vibration) {
            val writing = PreferenceCategory(context).apply { setTitle(R.string.pen_writing) }
            screen.addPreference(writing)
            if (cap) {
                writing.addPreference(toggle(PenSettings.REFRESH_RATE_LIMIT,
                    R.string.pen_refresh_rate_limit, R.string.pen_refresh_rate_limit_summary))
            }
            if (vibration) {
                writing.addPreference(toggle(PenSettings.WRITING_HAPTICS,
                    R.string.pen_writing_haptics, R.string.pen_writing_haptics_summary))
                addStrength(writing)
            }
        }
        if (pro || product == 0x617f) {
            val buttons = PreferenceCategory(context).apply { setTitle(R.string.pen_buttons) }
            screen.addPreference(buttons)
            buttons.addPreference(if (pro) {
                toggle(PenSettings.ERASER, R.string.pen_eraser, R.string.pen_eraser_summary)
            } else {
                toggle(PenSettings.ERASER, R.string.pen_double_press)
            })
        }
    }

    private fun toggle(setting: String, titleRes: Int, summaryRes: Int = 0) =
        SwitchPreferenceCompat(requireContext()).apply {
            key = setting
            isPersistent = false
            setTitle(titleRes)
            if (summaryRes != 0) setSummary(summaryRes)
            isChecked = PenSettings.enabled(context, setting, user)
            setOnPreferenceChangeListener { _, value ->
                PenSettings.setEnabled(context, setting, user, value as Boolean)
            }
        }

    private fun addStrength(writing: PreferenceCategory) {
        val context = requireContext()
        val names = arrayOf(
            getString(R.string.pen_haptic_level_1), getString(R.string.pen_haptic_level_2),
            getString(R.string.pen_haptic_level_3), getString(R.string.pen_haptic_level_4),
            getString(R.string.pen_haptic_level_5),
        )
        val level = SliderPreference(context).apply {
            key = PenSettings.HAPTIC_LEVEL
            isPersistent = false
            setTitle(R.string.pen_haptic_level)
            min = PenSettings.MIN_HAPTIC_LEVEL
            max = PenSettings.MAX_HAPTIC_LEVEL
            sliderIncrement = 1
            setTickVisible(true)
            setTextStart(R.string.pen_haptic_level_1)
            setTextEnd(R.string.pen_haptic_level_5)
            showSliderValue = true
            setLabelFormater(LabelFormatter { value ->
                names[value.toInt().coerceIn(
                    PenSettings.MIN_HAPTIC_LEVEL, PenSettings.MAX_HAPTIC_LEVEL) -
                    PenSettings.MIN_HAPTIC_LEVEL]
            })
            value = PenSettings.hapticLevel(context, user)
            setOnPreferenceChangeListener { _, newValue ->
                PenSettings.setHapticLevel(context, user, newValue as Int)
            }
        }
        writing.addPreference(level)
        level.dependency = PenSettings.WRITING_HAPTICS
    }
}
