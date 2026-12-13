// SPDX-License-Identifier: Apache-2.0

package io.github.miner7222.halo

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
        val screen = ctx.getString(R.string.app_name)
        val cursor = MatrixCursor(Index.INDEXABLES_RAW_COLUMNS)
        for ((key, title) in targets) {
            val row = arrayOfNulls<Any>(Index.INDEXABLES_RAW_COLUMNS.size)
            row[Index.COLUMN_INDEX_RAW_TITLE] = ctx.getString(title)
            row[Index.COLUMN_INDEX_RAW_SCREEN_TITLE] = screen
            row[Index.COLUMN_INDEX_RAW_SUMMARY_ON] = screen
            row[Index.COLUMN_INDEX_RAW_ICON_RESID] = R.drawable.ic_legion_halo
            row[Index.COLUMN_INDEX_RAW_INTENT_ACTION] = "com.android.settings.action.IA_SETTINGS"
            row[Index.COLUMN_INDEX_RAW_INTENT_TARGET_PACKAGE] = ctx.packageName
            row[Index.COLUMN_INDEX_RAW_INTENT_TARGET_CLASS] = SettingsActivity::class.java.name
            row[Index.COLUMN_INDEX_RAW_KEY] = PREFIX + key
            row[Index.COLUMN_INDEX_RAW_USER_ID] = UserHandle.myUserId()
            cursor.addRow(row)
        }
        return cursor
    }

    companion object {
        private const val PREFIX = "legion_halo_"
        private val targets = buildMap {
            put("effect", R.string.effect)
            put("colours_grid", R.string.colours)
            put("speed", R.string.speed)
            put("brightness", R.string.brightness)
            if (UserHandle.myUserId() == UserHandle.USER_SYSTEM) {
                put(ReactiveSettings.ENABLED, R.string.react_enabled)
                put("react_rhythm", R.string.react_rhythm)
            }
        }

        fun preferenceKey(result: String?): String? =
            result?.takeIf { it.startsWith(PREFIX) }?.removePrefix(PREFIX)?.takeIf { it in targets }
    }
}
