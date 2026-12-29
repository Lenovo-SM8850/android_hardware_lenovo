// SPDX-License-Identifier: Apache-2.0

package io.github.miner7222.halo

import android.content.Intent
import android.content.SharedPreferences
import android.content.res.Configuration
import android.content.res.Resources
import android.database.ContentObserver
import android.graphics.Canvas
import android.graphics.Paint
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.os.UserHandle
import android.provider.Settings
import android.util.TypedValue
import android.view.View
import androidx.preference.PreferenceCategory
import androidx.preference.PreferenceGroupAdapter
import androidx.preference.PreferenceManager
import androidx.recyclerview.widget.RecyclerView
import com.android.settingslib.PrimarySwitchPreference
import com.android.settingslib.collapsingtoolbar.CollapsingToolbarBaseActivity
import com.android.settingslib.widget.FooterPreference
import com.android.settingslib.widget.IllustrationPreference
import com.android.settingslib.widget.MainSwitchPreference
import com.android.settingslib.widget.SettingsBasePreferenceFragment
import com.android.settingslib.widget.SliderPreference
import io.github.miner7222.settings.ContentWidth
import lineageos.providers.LineageSettings

abstract class HaloPageActivity(
    private val titleRes: Int,
    private val createFragment: () -> HaloPageFragment,
) : CollapsingToolbarBaseActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setTitle(titleRes)
        ContentWidth.alignTitle(this, expandInLandscape = savedInstanceState == null)
        val frame = com.android.settingslib.collapsingtoolbar.R.id.content_frame
        if (supportFragmentManager.findFragmentById(frame) == null) {
            supportFragmentManager.beginTransaction().add(frame, createFragment()).commit()
        }
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        val frame = com.android.settingslib.collapsingtoolbar.R.id.content_frame
        (supportFragmentManager.findFragmentById(frame) as? HaloPageFragment)?.showResult(intent)
    }

    // The base class reapplies its own theme on every call, so the dialog overlay goes on last.
    override fun getTheme(): Resources.Theme =
        super.getTheme().also { it.applyStyle(R.style.ThemeOverlay_Halo, true) }
}

abstract class HaloPageFragment : SettingsBasePreferenceFragment() {
    protected fun preparePreferences() {
        preferenceManager.setStorageDeviceProtected()
        preferenceManager.sharedPreferencesName = "light_ring"
        preferenceManager.preferenceComparisonCallback = PreferenceManager.SimplePreferenceComparisonCallback()
    }

    override fun onViewCreated(view: View, savedInstanceState: Bundle?) {
        super.onViewCreated(view, savedInstanceState)
        listView?.let { ContentWidth.constrain(it) }
        if (savedInstanceState == null) showResult(requireActivity().intent)
    }

    fun showResult(intent: Intent) {
        val key = HaloSearchIndexablesProvider.preferenceKey(
            intent.getStringExtra(":settings:fragment_args_key")
        ) ?: return
        val list = listView ?: return
        list.post {
            if (!list.isAttachedToWindow) return@post
            val adapter = list.adapter as? PreferenceGroupAdapter ?: return@post
            val position = adapter.getPreferenceAdapterPosition(key)
            if (position == RecyclerView.NO_POSITION) return@post
            list.scrollToPosition(position)
            val highlight = SearchHighlight(list, position)
            list.addItemDecoration(highlight)
            list.postDelayed({ list.removeItemDecoration(highlight) }, HIGHLIGHT_MS)
        }
    }
}

class SettingsActivity : HaloPageActivity(R.string.app_name, ::SettingsFragment)

class SettingsFragment : HaloPageFragment() {
    private lateinit var ringSwitch: MainSwitchPreference
    private lateinit var lightEffect: PrimarySwitchPreference
    private lateinit var reactions: PrimarySwitchPreference
    private lateinit var brightness: SliderPreference
    private lateinit var statusGroup: PreferenceCategory
    private lateinit var notificationLight: PrimarySwitchPreference
    private lateinit var batteryLight: PrimarySwitchPreference
    private lateinit var notificationIntent: Intent
    private lateinit var batteryIntent: Intent
    private val reactiveObserver = object : ContentObserver(Handler(Looper.getMainLooper())) {
        override fun onChange(selfChange: Boolean) {
            if (isAdded) updateStates()
        }
    }
    private val statusObserver = object : ContentObserver(Handler(Looper.getMainLooper())) {
        override fun onChange(selfChange: Boolean) {
            if (isAdded) updateStatus()
        }
    }
    private val settingsListener = SharedPreferences.OnSharedPreferenceChangeListener { _, _ ->
        updateStates()
    }

    override fun onCreatePreferences(savedInstanceState: Bundle?, rootKey: String?) {
        preparePreferences()
        val context = requireContext()
        val screen = preferenceManager.createPreferenceScreen(context)
        preferenceScreen = screen
        screen.addPreference(IllustrationPreference(context).apply {
            isSelectable = false
            setLottieAnimationResId(R.raw.legion_halo)
            setContentDescription(R.string.settings_summary)
            if (resources.configuration.orientation == Configuration.ORIENTATION_LANDSCAPE) {
                // The invisible tablet background still reserves space above the switch.
                setOnBindListener { view ->
                    val frame = view.parent as? View ?: return@setOnBindListener
                    frame.layoutParams = frame.layoutParams.apply {
                        height = minOf(view.maxHeight, view.resources.displayMetrics.heightPixels / 3)
                    }
                }
            }
        })
        ringSwitch = MainSwitchPreference(context).apply {
            key = KEY_RING_ENABLED
            setTitle(R.string.ring_enabled)
            setDefaultValue(true)
        }
        screen.addPreference(ringSwitch)

        val screenOnGroup = PreferenceCategory(context).apply {
            setTitle(R.string.screen_on_category)
        }
        screen.addPreference(screenOnGroup)
        lightEffect = PrimarySwitchPreference(context).apply {
            key = KEY_ENABLED
            setTitle(R.string.light_effect)
            setDefaultValue(false)
            intent = Intent(context, EffectActivity::class.java)
        }
        screenOnGroup.addPreference(lightEffect)
        reactions = PrimarySwitchPreference(context).apply {
            key = ReactiveSettings.ENABLED
            isPersistent = false
            setTitle(R.string.media_and_games)
            intent = Intent(context, ReactionsActivity::class.java)
            bindSwitch { checked ->
                ReactiveSettings.setEnabled(context, checked).also { written ->
                    if (written) updateStates()
                }
            }
        }
        screenOnGroup.addPreference(reactions)
        brightness = SliderPreference(context).apply {
            key = "brightness"
            setTitle(R.string.effect_brightness)
            min = 0
            max = 255
            sliderIncrement = 1
            showSliderValue = true
            setDefaultValue(128)
        }
        screenOnGroup.addPreference(brightness)

        statusGroup = PreferenceCategory(context).apply {
            setTitle(R.string.status_category)
        }
        screen.addPreference(statusGroup)
        notificationIntent = StatusLights.notificationIntent()
        notificationLight = PrimarySwitchPreference(context).apply {
            key = Settings.System.NOTIFICATION_LIGHT_PULSE
            isPersistent = false
            setTitle(R.string.notification_light)
            intent = notificationIntent
            bindSwitch { checked -> StatusLights.setNotificationEnabled(context, checked) }
        }
        statusGroup.addPreference(notificationLight)
        batteryIntent = StatusLights.batteryIntent()
        batteryLight = PrimarySwitchPreference(context).apply {
            key = LineageSettings.System.BATTERY_LIGHT_ENABLED
            isPersistent = false
            setTitle(R.string.battery_light)
            setSummary(R.string.battery_light_summary)
            intent = batteryIntent
            bindSwitch { checked -> StatusLights.setBatteryEnabled(context, checked) }
        }
        statusGroup.addPreference(batteryLight)

        screen.addPreference(FooterPreference(context).apply {
            title = getString(R.string.availability)
        })
        // Dependencies resolve against the hierarchy, so set them after the rows are added.
        listOf(lightEffect, reactions, brightness, notificationLight, batteryLight)
            .forEach { it.dependency = KEY_RING_ENABLED }
        updateStates()
    }

    private fun PrimarySwitchPreference.bindSwitch(write: (Boolean) -> Boolean) {
        setOnPreferenceChangeListener { _, value ->
            val checked = value as Boolean
            val written = write(checked)
            // CompoundButton flips before onClick, so revert the widget when the write is rejected.
            if (!written) switch?.isChecked = !checked
            written
        }
    }

    private fun updateStates() {
        val context = requireContext()
        val preferences = RingController.preferences
        val ringOn = RingController.ringEnabled()
        if (ringSwitch.isChecked != ringOn) ringSwitch.isChecked = ringOn
        val enabled = RingController.enabled()
        val reactiveEnabled = ReactiveSettings.enabled(context)
        val music = preferences.getBoolean("react_music", true)
        val games = preferences.getBoolean("react_games", true)
        val targets = music || games
        val reacting = reactiveEnabled && targets
        val systemUser = UserHandle.myUserId() == UserHandle.USER_SYSTEM
        lightEffect.setChecked(enabled)
        lightEffect.setSwitchEnabled(ringOn)
        lightEffect.setSummary(effectNameRes(preferences.getString("effect", "2")))
        reactions.setChecked(reactiveEnabled)
        reactions.setSwitchEnabled(ringOn && systemUser)
        reactions.summary = when {
            music && games -> getString(
                R.string.react_targets_both,
                getString(R.string.react_music),
                getString(R.string.react_games),
            )
            music -> getString(R.string.react_music)
            games -> getString(R.string.react_games)
            else -> getString(R.string.react_none)
        }
        // Without the light effect switch, reactions still use the brightness.
        brightness.isEnabled = ringOn && (enabled || reacting)
        updateStatus()
    }

    private fun updateStatus() {
        val context = requireContext()
        val ringOn = RingController.ringEnabled()
        val hasNotification = StatusLights.resolves(context, notificationIntent)
        val hasBattery = StatusLights.resolves(context, batteryIntent)
        notificationLight.isVisible = hasNotification
        batteryLight.isVisible = hasBattery
        statusGroup.isVisible = hasNotification || hasBattery
        if (hasNotification) {
            notificationLight.setChecked(StatusLights.notificationEnabled(context))
            notificationLight.setSwitchEnabled(ringOn)
            notificationLight.setSummary(
                if (StatusLights.notificationScreenOn(context)) R.string.notification_light_screen_on
                else R.string.notification_light_screen_off
            )
        }
        if (hasBattery) {
            batteryLight.setChecked(StatusLights.batteryEnabled(context))
            batteryLight.setSwitchEnabled(ringOn)
        }
    }

    override fun onStart() {
        super.onStart()
        val context = requireContext()
        context.contentResolver.registerContentObserver(
            Settings.Secure.getUriFor(ReactiveSettings.ENABLED), false,
            reactiveObserver, UserHandle.USER_SYSTEM
        )
        StatusLights.observe(context, statusObserver)
        RingController.preferences.registerOnSharedPreferenceChangeListener(settingsListener)
        updateStates()
    }

    override fun onStop() {
        val context = requireContext()
        context.contentResolver.unregisterContentObserver(reactiveObserver)
        StatusLights.unobserve(context, statusObserver)
        RingController.preferences.unregisterOnSharedPreferenceChangeListener(settingsListener)
        super.onStop()
    }
}

private const val HIGHLIGHT_MS = 1200L

// Draw over the row without pressing a switch or changing a slider.
private class SearchHighlight(
    list: RecyclerView,
    private val position: Int,
) : RecyclerView.ItemDecoration() {
    private val start = SystemClock.uptimeMillis()
    private val radius = 16f * list.resources.displayMetrics.density
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        val accent = TypedValue()
        list.context.theme.resolveAttribute(android.R.attr.colorAccent, accent, true)
        color = accent.data
    }

    override fun onDrawOver(canvas: Canvas, parent: RecyclerView, state: RecyclerView.State) {
        val row = parent.findViewHolderForAdapterPosition(position)?.itemView ?: return
        val remaining = start + HIGHLIGHT_MS - SystemClock.uptimeMillis()
        if (remaining <= 0) return
        paint.alpha = (48 * remaining / HIGHLIGHT_MS).toInt()
        canvas.drawRoundRect(row.x, row.y, row.x + row.width, row.y + row.height,
            radius, radius, paint)
        parent.postInvalidateOnAnimation()
    }
}

private const val KEY_RING_ENABLED = "ring_enabled"
private const val KEY_ENABLED = "enabled"
