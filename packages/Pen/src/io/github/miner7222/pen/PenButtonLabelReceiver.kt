/* SPDX-License-Identifier: Apache-2.0 */
package io.github.miner7222.pen

import android.bluetooth.BluetoothDevice
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.ResultReceiver
import android.os.UserHandle

class PenButtonLabelReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        val device = intent.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE, BluetoothDevice::class.java)
            ?: return
        val reply = intent.getParcelableExtra(Intent.EXTRA_RESULT_RECEIVER, ResultReceiver::class.java)
            ?: return
        val receiver = object : ResultReceiver(Handler(Looper.getMainLooper())) {
            override fun onReceiveResult(resultCode: Int, resultData: Bundle?) {
                if (resultCode == 0x617f) {
                    reply.send(0, Bundle().apply {
                        putString(Intent.EXTRA_TITLE, context.getString(R.string.pen_side_button_press))
                    })
                }
            }
        }
        try {
            context.startServiceAsUser(Intent(context, PenService::class.java)
                .setAction(PenService.ACTION_QUERY_MODEL)
                .putExtra(BluetoothDevice.EXTRA_DEVICE, device)
                .putExtra(Intent.EXTRA_RESULT_RECEIVER, receiver), UserHandle.SYSTEM)
        } catch (e: RuntimeException) {
            android.util.Log.w("PenSettings", "Cannot query button label", e)
        }
    }
}
