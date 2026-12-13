// SPDX-License-Identifier: Apache-2.0
package org.lineageos.pen

import android.bluetooth.BluetoothAdapter
import android.os.Handler
import android.os.HandlerThread
import android.os.IBinder
import android.os.ServiceManager
import android.util.Log
import vendor.lenovo.hardware.pen.IPen

// The app knows which BLE identity belongs to the panel. The SDK owns the link.
internal class PenAccessory {
    private val thread = HandlerThread("PenAccessory").apply { start() }
    private val worker = Handler(thread.looper)
    private var service: IPen? = null
    private var address = ""
    private var name = ""
    private var level = -1
    private val restore = Runnable { publish(false) }

    fun select(mac: String, title: String, connect: Boolean = false) {
        if (!BluetoothAdapter.checkBluetoothAddress(mac)) return
        worker.post {
            if (mac != address) {
                level = -1
            } else if (name == title && !connect) {
                return@post
            }
            address = mac
            name = title
            publish(connect)
        }
    }

    fun battery(mac: String, value: Int) {
        worker.post {
            if (mac != address || level == value) return@post
            level = value
            publish(false)
        }
    }

    fun forget(mac: String? = null) {
        worker.post {
            if (mac != null && address != mac) return@post
            address = ""
            level = -1
            publish(false)
        }
    }

    private fun publish(connect: Boolean) {
        worker.removeCallbacks(restore)
        try {
            val target = service ?: run {
                val binder = checkNotNull(ServiceManager.checkService(INSTANCE)?.extension)
                val proxy = checkNotNull(IPen.Stub.asInterface(binder))
                binder.linkToDeath(IBinder.DeathRecipient {
                    worker.post {
                        if (service === proxy) {
                            service = null
                            publish(false)
                        }
                    }
                }, 0)
                service = proxy
                proxy
            }
            target.update(address, name, level, connect)
        } catch (e: Exception) {
            service = null
            Log.w("PenAccessory", "Cannot update accessories HAL", e)
            // Restore the identity after a service restart, never replay user consent.
            worker.postDelayed(restore, 2000)
        }
    }

    fun destroy() {
        worker.removeCallbacksAndMessages(null)
        thread.quitSafely()
    }

    private companion object {
        const val INSTANCE = "vendor.lineage.accessories.IAccessories/default"
    }
}
