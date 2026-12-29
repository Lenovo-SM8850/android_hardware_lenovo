// SPDX-License-Identifier: Apache-2.0

package io.github.miner7222.halo

import android.content.Intent
import android.database.Cursor
import android.database.MatrixCursor
import android.os.UserHandle
import android.provider.SearchIndexablesContract as Index
import android.provider.SearchIndexablesProvider

class HaloSearchIndexablesProvider : SearchIndexablesProvider() {
    override fun onCreate() = true

    override fun queryXmlResources(projection: Array<String?>?): Cursor =
        MatrixCursor(Index.INDEXABLES_XML_RES_COLUMNS)

    override fun queryNonIndexableKeys(projection: Array<String?>?): Cursor =
        MatrixCursor(Index.NON_INDEXABLES_KEYS_COLUMNS)

    override fun queryRawData(projection: Array<String?>?): Cursor {
        val ctx = requireNotNull(context)
        val cursor = MatrixCursor(Index.INDEXABLES_RAW_COLUMNS)
        for ((key, target) in targets) {
            val screen = ctx.getString(target.screen)
            val row = arrayOfNulls<Any>(Index.INDEXABLES_RAW_COLUMNS.size)
            row[Index.COLUMN_INDEX_RAW_TITLE] = ctx.getString(target.title)
            row[Index.COLUMN_INDEX_RAW_SCREEN_TITLE] = screen
            row[Index.COLUMN_INDEX_RAW_SUMMARY_ON] = screen
            row[Index.COLUMN_INDEX_RAW_ICON_RESID] = R.drawable.ic_legion_halo
            row[Index.COLUMN_INDEX_RAW_INTENT_ACTION] = Intent.ACTION_MAIN
            row[Index.COLUMN_INDEX_RAW_INTENT_TARGET_PACKAGE] = ctx.packageName
            row[Index.COLUMN_INDEX_RAW_INTENT_TARGET_CLASS] = target.activity.name
            row[Index.COLUMN_INDEX_RAW_KEY] = PREFIX + key
            row[Index.COLUMN_INDEX_RAW_USER_ID] = UserHandle.myUserId()
            cursor.addRow(row)
        }
        return cursor
    }

    private data class Target(val title: Int, val activity: Class<*>, val screen: Int)

    companion object {
        private const val PREFIX = "legion_halo_"
        // The pages exist only for the system user.
        private val targets: Map<String, Target> = if (UserHandle.myUserId() != UserHandle.USER_SYSTEM) emptyMap() else mapOf(
            "ring_enabled" to Target(R.string.ring_enabled, SettingsActivity::class.java, R.string.app_name),
            "enabled" to Target(R.string.light_effect, SettingsActivity::class.java, R.string.app_name),
            ReactiveSettings.ENABLED to Target(R.string.media_and_games, SettingsActivity::class.java, R.string.app_name),
            "brightness" to Target(R.string.effect_brightness, SettingsActivity::class.java, R.string.app_name),
            "effect" to Target(R.string.effect, EffectActivity::class.java, R.string.light_effect),
            "colours_grid" to Target(R.string.colours, EffectActivity::class.java, R.string.light_effect),
            "speed" to Target(R.string.speed, EffectActivity::class.java, R.string.light_effect),
            "react_music" to Target(R.string.react_music, ReactionsActivity::class.java, R.string.media_and_games),
            "react_games" to Target(R.string.react_games, ReactionsActivity::class.java, R.string.media_and_games),
            "react_rhythm" to Target(R.string.react_rhythm, ReactionsActivity::class.java, R.string.media_and_games),
        )

        fun preferenceKey(result: String?): String? =
            result?.takeIf { it.startsWith(PREFIX) }?.removePrefix(PREFIX)?.takeIf { it in targets }
    }
}
