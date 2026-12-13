/*
 * SPDX-License-Identifier: Apache-2.0
 */
package io.github.miner7222.pen

import android.app.ActivityManager
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothHidHost
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothProfile
import android.bluetooth.le.BluetoothLeScanner
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanFilter
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.database.ContentObserver
import android.hardware.input.InputManager
import android.os.Handler
import android.os.IBinder
import android.os.ParcelUuid
import android.os.PowerManager
import android.os.ResultReceiver
import android.os.SystemProperties
import android.os.UEventObserver
import android.os.UserHandle
import android.provider.Settings
import android.util.Log
import android.view.Display
import android.view.InputDevice
import android.view.InputEvent
import android.view.InputEventReceiver
import android.view.InputMonitor
import android.view.MotionEvent
import java.util.Locale

class PenService : Service() {
    private val handler by lazy { Handler(mainLooper) }
    private val inputManager by lazy { getSystemService(InputManager::class.java) }
    private val bluetoothManager by lazy { getSystemService(BluetoothManager::class.java) }
    private val notifications by lazy { getSystemService(NotificationManager::class.java) }
    private val powerManager by lazy { getSystemService(PowerManager::class.java) }
    private val tail by lazy { PenTailButton(this, handler) { false } }
    private val cap by lazy { PenRefreshRateCap(this, handler) }
    private val gattSessions by lazy { PenGattSessions(this) }
    private val battery by lazy { PenBattery(this, handler, gattSessions) }
    private val haptics by lazy { PenHapticController(this, handler, gattSessions) }
    private val models by lazy {
        createDeviceProtectedStorageContext().getSharedPreferences("pen_models", Context.MODE_PRIVATE)
    }
    private val penTypes by lazy {
        val format = Regex("([0-9A-Fa-f]{4}):([0-9A-Fa-f]{4})=([0-9]+)")
        resources.getStringArray(R.array.config_penIdentityToControllerType).mapNotNull { entry ->
            val match = format.matchEntire(entry)
            val value = match?.groupValues?.get(3)?.toIntOrNull()?.takeIf { it in 0..255 }
            if (match == null || value == null) {
                Log.w(TAG, "Invalid pen type mapping: $entry")
                null
            } else {
                (match.groupValues[1].toInt(16) to match.groupValues[2].toInt(16)) to value
            }
        }.toMap()
    }
    private val inputName by lazy { getString(R.string.config_penInputName) }
    private val penDevPath by lazy { getString(R.string.config_penUEventDevPath) }
    private val penUEventTarget by lazy { getString(R.string.config_penUEventTarget) }
    private val earlyChangeActivity by lazy { resources.getBoolean(R.bool.config_penEarlyChangeActivity) }
    private val penSupportBridge by lazy { resources.getBoolean(R.bool.config_penSupportBridge) }
    private var monitor: InputMonitor? = null
    private var inputReceiver: InputEventReceiver? = null
    private var scanner: BluetoothLeScanner? = null
    private var scanCallback: ScanCallback? = null
    private var discoveryScanner: BluetoothLeScanner? = null
    private var discoveryCallback: ScanCallback? = null
    private var pen: PenInfo? = null
    private var attemptedAddress: String? = null
    private var pairingAddress: String? = null
    private var pairing = false
    private var pairingShown = false
    private var status: Int? = null
    private var destroyed = false
    private var sessionActive = false
    private var connectedPen = false
    private var hidHost: BluetoothHidHost? = null
    private val connectedHidAddresses = mutableSetOf<String>()
    private val reconnectTimeouts = mutableMapOf<String, Runnable>()
    private var touchPairing = false
    private val release = Runnable {
        if (connectedPen && powerManager.isInteractive) {
            // Stock expires only the display request; keep the connected pen ready.
            cap.releaseRefresh()
            return@Runnable
        }
        sessionActive = false
        cap.release()
        notifications.cancel(NOTIFICATION_ID)
        pairingShown = false
        if (!pairing) attemptedAddress = null
    }
    private val pairingTimeout = Runnable {
        // The link can come up on another address than the one the pairing started with.
        val linked = connectedPen || pairingAddress?.let { isBonded(it) } == true
        finishPairing(if (linked) R.string.pen_paired else R.string.pen_pair_failed)
    }
    private val eraserObserver by lazy {
        object : ContentObserver(handler) {
            override fun onChange(selfChange: Boolean) = updateEraser()
        }
    }

    private fun updateEraser() {
        if (destroyed || !penTypes.containsKey(0x17ef to 0x622e)) return
        try {
            SystemProperties.set("sys.lenovo.pen.eraser",
                if (PenSettings.eraserEnabled(this)) "1" else "0")
        } catch (e: RuntimeException) {
            Log.w(TAG, "Cannot update pen eraser", e)
        }
    }

    private val retryMonitor = Runnable { startInputMonitor() }

    private val hidListener = object : BluetoothProfile.ServiceListener {
        override fun onServiceConnected(profile: Int, proxy: BluetoothProfile) {
            if (profile != BluetoothProfile.HID_HOST) return
            if (destroyed) {
                bluetoothManager.adapter?.closeProfileProxy(profile, proxy)
                return
            }
            hidHost = proxy as BluetoothHidHost
            try {
                connectedHidAddresses.clear()
                connectedHidAddresses.addAll(proxy.connectedDevices.filter { isKnownPen(it) }.map { it.address })
                connectedHidAddresses.forEach { haptics.connectionChanged(it, true) }
                updatePenSupport()
            } catch (e: RuntimeException) {
                Log.w(TAG, "Cannot query pen HID connections", e)
            }
        }

        override fun onServiceDisconnected(profile: Int) {
            if (profile != BluetoothProfile.HID_HOST) return
            connectedHidAddresses.clear()
            stopReconnects()
        }
    }

    private val observer = object : UEventObserver() {
        override fun onUEvent(event: UEvent) {
            if (penDevPath.isEmpty() || penUEventTarget.isEmpty() ||
                event.get("UEVENT_TO") != penUEventTarget ||
                event.get("DEVPATH") != penDevPath || event.get("ACTION") != "change") return
            val address = PenInfo.parseAddress(event.get("MAC"))
            val info = PenInfo.parse(event.get("INFO"), event.get("MAC"))
            handler.post {
                if (destroyed) return@post
                // A bonded pen can touch a dark screen before an identity report.
                if (address != null) reconnectPen(address)
                // Timing/status events need not contain a valid identity report.
                haptics.timingChanged()
                if (info == null) return@post
                // Startup/idle placeholders are not evidence of a different pen model.
                if (info.identified) {
                    haptics.touchIdentity(info.vid, info.pid, info.address, info.controllerType)
                }
                // TP-only pens have no BAS channel; stock uses the NVT INFO battery field instead.
                if (info.bleSupported && info.address != null && info.battery != null &&
                    info.address !in connectedHidAddresses) {
                    battery.reportTouchLevel(info.address, info.battery)
                }
                if (info.identified) selectPenType(info)
                if (!powerManager.isInteractive) return@post
                if (!info.identified) {
                    // Only a verified controller report path may cap before identity.
                    if (earlyChangeActivity) markActivity(false)
                    return@post
                }
                // A partial panel report must not replace the same pen's BLE identity.
                if (info.partial && pen?.bleSupported == true &&
                    (info.address == null || pen?.address == info.address)) {
                    markActivity()
                    return@post
                }
                val samePairingAddress = pairing && info.address != null && pairingAddress == info.address
                if (!samePairingAddress &&
                    (pen?.identity != info.identity || (info.address != null && pen?.address != info.address))) {
                    stopPairing()
                    attemptedAddress = null
                    status = null
                }
                pen = info
                if (info.bleSupported) setStylusMetadata(info.address, info.vid, info.pid)
                // Identity/ready reports can arrive before the first routed MotionEvent.
                markActivity()
                showNotification()
                if (info.bleSupported && info.address != null && attemptedAddress != info.address) {
                    pair(info.address, fromTouch = true)
                }
            }
        }
    }

    private val deviceListener = object : InputManager.InputDeviceListener {
        override fun onInputDeviceAdded(deviceId: Int) = checkPenDevice()
        override fun onInputDeviceChanged(deviceId: Int) = checkPenDevice()
        override fun onInputDeviceRemoved(deviceId: Int) {
            tail.cancel(deviceId)
            checkPenDevice()
        }
    }

    private val receiver = object : BroadcastReceiver() {
        override fun onReceive(context: Context, intent: Intent) {
            when (intent.action) {
                Intent.ACTION_SCREEN_ON -> checkPenDevice()
                Intent.ACTION_SCREEN_OFF -> {
                    tail.reset()
                    endSession()
                }
                Intent.ACTION_USER_SWITCHED -> {
                    tail.reset()
                    endSession()
                    PenSettings.migrate(this@PenService, ActivityManager.getCurrentUser())
                    updateEraser()
                    haptics.userSwitched()
                    battery.onUserSwitched()
                    checkPenDevice()
                }
                BluetoothDevice.ACTION_BOND_STATE_CHANGED -> {
                    val device = intent.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE, BluetoothDevice::class.java)
                    if (device != null && intent.getIntExtra(BluetoothDevice.EXTRA_BOND_STATE,
                            BluetoothDevice.ERROR) == BluetoothDevice.BOND_NONE) {
                        models.edit().remove(device.address).apply()
                    }
                    device?.let { haptics.connectionChanged(it.address,
                        it.bondState == BluetoothDevice.BOND_BONDED) }
                    if (device?.bondState == BluetoothDevice.BOND_BONDED) {
                        pen?.takeIf { it.bleSupported && it.address == device.address }?.let {
                            setStylusMetadata(it.address, it.vid, it.pid)
                        }
                        updateConnectedStylusMetadata()
                    }
                    if (!pairing || device == null) return
                    val state = intent.getIntExtra(BluetoothDevice.EXTRA_BOND_STATE, BluetoothDevice.ERROR)
                    if (device.address == pairingAddress) {
                        when (state) {
                            BluetoothDevice.BOND_BONDED -> finishPairing(R.string.pen_paired)
                            BluetoothDevice.BOND_NONE -> finishPairing(R.string.pen_pair_failed)
                        }
                    } else if (state == BluetoothDevice.BOND_BONDED && isKnownPen(device)) {
                        // The pen may bond under its identity address instead of the reported one.
                        finishPairing(R.string.pen_paired)
                    }
                }
                BluetoothHidHost.ACTION_CONNECTION_STATE_CHANGED -> {
                    val device = intent.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE, BluetoothDevice::class.java)
                        ?: return
                    try {
                        if (device.address !in connectedHidAddresses &&
                            device.address !in reconnectTimeouts && !isKnownPen(device)) return
                        when (intent.getIntExtra(BluetoothProfile.EXTRA_STATE, BluetoothProfile.STATE_DISCONNECTED)) {
                            BluetoothProfile.STATE_CONNECTED -> {
                                connectedHidAddresses.add(device.address)
                                haptics.connectionChanged(device.address, true)
                                finishReconnect(device.address)
                                if (pairing) finishPairing(R.string.pen_paired)
                            }
                            BluetoothProfile.STATE_DISCONNECTED -> {
                                connectedHidAddresses.remove(device.address)
                                haptics.connectionChanged(device.address, false)
                                finishReconnect(device.address)
                            }
                        }
                    } catch (e: RuntimeException) {
                        Log.w(TAG, "Cannot update pen HID connection", e)
                    }
                }
                android.bluetooth.BluetoothAdapter.ACTION_STATE_CHANGED -> {
                    if (bluetoothManager.adapter?.isEnabled != true) {
                        haptics.bluetoothOff()
                        connectedHidAddresses.clear()
                        stopReconnects()
                        if (pairing) finishPairing(R.string.pen_bluetooth_off) else stopPairing()
                        stopDiscovery()
                    } else {
                        checkPenDevice()
                        pen?.takeIf { powerManager.isInteractive && it.bleSupported }?.address?.let {
                            attemptedAddress = null
                            pair(it)
                        }
                    }
                }
            }
        }
    }

    override fun onCreate() {
        super.onCreate()
        PenSettings.migrate(this, ActivityManager.getCurrentUser())
        cap.recover()
        if (penTypes.containsKey(0x17ef to 0x622e)) {
            contentResolver.registerContentObserver(Settings.Secure.getUriFor(PenSettings.ERASER),
                false, eraserObserver, UserHandle.USER_ALL)
            updateEraser()
        }
        // Channel importance cannot be raised once created, so replace the old low channel
        notifications.deleteNotificationChannel(LEGACY_CHANNEL)
        notifications.createNotificationChannel(NotificationChannel(CHANNEL,
            getString(R.string.pen_notification_channel), NotificationManager.IMPORTANCE_HIGH))
        haptics.start()
        battery.start()
        registerReceiver(receiver, IntentFilter().apply {
            addAction(Intent.ACTION_SCREEN_ON)
            addAction(Intent.ACTION_SCREEN_OFF)
            addAction(Intent.ACTION_USER_SWITCHED)
            addAction(BluetoothDevice.ACTION_BOND_STATE_CHANGED)
            addAction(BluetoothHidHost.ACTION_CONNECTION_STATE_CHANGED)
            addAction(android.bluetooth.BluetoothAdapter.ACTION_STATE_CHANGED)
        }, Context.RECEIVER_EXPORTED)
        try {
            bluetoothManager.adapter?.getProfileProxy(this, hidListener, BluetoothProfile.HID_HOST)
        } catch (e: RuntimeException) {
            Log.w(TAG, "Cannot obtain pen HID proxy", e)
        }
        inputManager.registerInputDeviceListener(deviceListener, handler)
        if (penDevPath.isNotEmpty() && penUEventTarget.isNotEmpty()) {
            observer.startObserving("DEVPATH=$penDevPath")
        }
        startInputMonitor()
        checkPenDevice()
        updatePenSupport()
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent?.action == ACTION_QUERY_MODEL) {
            val device = intent.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE, BluetoothDevice::class.java)
            intent.getParcelableExtra(Intent.EXTRA_RESULT_RECEIVER, ResultReceiver::class.java)
                ?.send(pairedProduct(device), null)
        } else if (intent?.action == ACTION_TAIL_BUTTON) {
            tail.report(intent)
        } else if (intent?.action == ACTION_LINK_NOTICE) {
            // The HID report can precede the actual disconnect callback.
            checkPenDevice()
        } else if (intent?.action == ACTION_PAIR) {
            val info = pen
            val address = intent.identifier
            if (info != null && address != null && info.address == address && canOfferPairing(info)) {
                pair(address, fromTouch = info.partial)
            }
        }
        return START_STICKY
    }

    // Only the single-user service reads the bonded model cache, including for secondary users.
    private fun pairedProduct(device: BluetoothDevice?): Int {
        if (device == null) return 0
        return try {
            if (device.bondState != BluetoothDevice.BOND_BONDED) return 0
            val live = inputManager.inputDeviceIds.asSequence().mapNotNull { inputManager.getInputDevice(it) }
                .firstOrNull { it.isExternal && !it.isVirtual && it.bluetoothAddress == device.address }
            val product = live?.productId ?: models.getInt(device.address, 0)
            val vendor = live?.vendorId ?: PenHapticProtocol.VID
            if (isSupportedStylus(vendor, product) && penTypes.containsKey(vendor to product)) {
                product
            } else {
                models.edit().remove(device.address).apply()
                0
            }
        } catch (e: RuntimeException) {
            Log.w(TAG, "Cannot identify paired pen", e)
            0
        }
    }

    override fun onBind(intent: Intent?): IBinder? = null

    private fun canOfferPairing(info: PenInfo): Boolean {
        if (info.bleSupported) return true
        // Goodix reports type and MAC separately. Only offer an explicit action.
        if (!info.partial) return false
        return when (info.controllerType) {
            2, 3 -> penTypes.containsKey(0x17ef to 0x617f)
            6 -> penTypes.containsKey(0x17ef to 0x622e)
            else -> false
        }
    }

    private fun selectPenType(info: PenInfo) {
        // Overlay controller types differ from event report IDs.
        selectPenType(info.vid, info.pid)
    }

    private fun selectPenType(vid: Int, pid: Int) {
        val value = penTypes[vid to pid]?.toString() ?: return
        try {
            if (SystemProperties.get(PEN_TYPE_PROPERTY) != value) {
                SystemProperties.set(PEN_TYPE_PROPERTY, value)
            }
        } catch (e: RuntimeException) {
            // Retry on the next identity report without interrupting input, BLE or the cap.
            Log.w(TAG, "Cannot select controller pen type $value", e)
        }
    }

    private fun updatePenSupport() {
        haptics.updateDevices(inputManager.inputDeviceIds.map {
            inputManager.getInputDevice(it)
        }.filterNotNull(), connectedHidAddresses)
        if (!penSupportBridge) return
        val value = when {
            connectedPen || connectedHidAddresses.isNotEmpty() -> "1"
            touchPairing || reconnectTimeouts.isNotEmpty() -> "2"
            else -> "0"
        }
        try {
            if (SystemProperties.get(PEN_SUPPORT_PROPERTY) != value) {
                SystemProperties.set(PEN_SUPPORT_PROPERTY, value)
            }
        } catch (e: RuntimeException) {
            Log.w(TAG, "Cannot report pen support $value", e)
        }
    }

    private fun isKnownPen(device: BluetoothDevice): Boolean {
        val type = BluetoothDevice.DEVICE_TYPE_STYLUS.toByteArray(Charsets.UTF_8)
        return device.getMetadata(BluetoothDevice.METADATA_DEVICE_TYPE)?.contentEquals(type) == true ||
            PEN_NAMES.any { (ids, name) -> device.name == name && penTypes.containsKey(ids) }
    }

    private fun reconnectPen(address: String) {
        try {
            val adapter = bluetoothManager.adapter ?: return
            if (!adapter.isEnabled) return
            val device = adapter.getRemoteDevice(address)
            if (device.bondState != BluetoothDevice.BOND_BONDED || !isKnownPen(device)) return
            val host = hidHost ?: return
            when (host.getConnectionState(device)) {
                BluetoothProfile.STATE_CONNECTED -> {
                    connectedHidAddresses.add(address)
                    finishReconnect(address)
                }
                BluetoothProfile.STATE_DISCONNECTED -> {
                    if (reconnectTimeouts.containsKey(address)) return
                    // A touch must not enable a disabled HID profile.
                    if (host.getConnectionPolicy(device) != BluetoothProfile.CONNECTION_POLICY_ALLOWED) return
                    connectedHidAddresses.remove(address)
                    val timeout = Runnable {
                        try {
                            if (hidHost?.getConnectionState(device) == BluetoothProfile.STATE_CONNECTED) {
                                connectedHidAddresses.add(address)
                            }
                        } catch (e: RuntimeException) {
                            Log.w(TAG, "Cannot query pen reconnect result", e)
                        }
                        finishReconnect(address)
                    }
                    reconnectTimeouts[address] = timeout
                    handler.postDelayed(timeout, RECONNECT_TIMEOUT_MS)
                    updatePenSupport()
                    // Allowing the policy also requests a connection when already allowed.
                    if (!host.setConnectionPolicy(device, BluetoothProfile.CONNECTION_POLICY_ALLOWED)) {
                        finishReconnect(address)
                    }
                }
            }
        } catch (e: RuntimeException) {
            Log.w(TAG, "Cannot reconnect pen", e)
            finishReconnect(address)
        }
    }

    private fun finishReconnect(address: String) {
        reconnectTimeouts.remove(address)?.let { handler.removeCallbacks(it) }
        updatePenSupport()
    }

    private fun stopReconnects() {
        reconnectTimeouts.values.forEach { handler.removeCallbacks(it) }
        reconnectTimeouts.clear()
        updatePenSupport()
    }

    private fun startInputMonitor() {
        if (destroyed || monitor != null) return
        try {
            val newMonitor = inputManager.monitorGestureInput("LenovoPen", Display.DEFAULT_DISPLAY)
            monitor = newMonitor
            inputReceiver = object : InputEventReceiver(newMonitor.inputChannel, mainLooper) {
                override fun onInputEvent(event: InputEvent) {
                    try {
                        if (event is MotionEvent) {
                            if (event.isFromSource(InputDevice.SOURCE_STYLUS) &&
                                event.device?.name == inputName) tail.motion(event)
                            haptics.motion(event)
                            if (inputName.isNotEmpty() && event.device?.name == inputName &&
                                event.isFromSource(InputDevice.SOURCE_STYLUS) &&
                                powerManager.isInteractive &&
                                event.actionMasked != MotionEvent.ACTION_CANCEL) {
                                markActivity()
                            }
                        }
                    } finally {
                        finishInputEvent(event, false)
                    }
                }
                override fun onBatchedInputEventPending(source: Int) {
                    consumeBatchedInputEvents(-1)
                }
            }
            haptics.updateDevices(inputManager.inputDeviceIds.map {
                inputManager.getInputDevice(it)
            }.filterNotNull(), connectedHidAddresses)
        } catch (e: RuntimeException) {
            haptics.suspend("monitor disposed")
            inputReceiver?.dispose()
            inputReceiver = null
            monitor?.dispose()
            monitor = null
            Log.e(TAG, "Cannot monitor pen input; retrying", e)
            handler.postDelayed(retryMonitor, 5000)
        }
    }

    private fun markActivity(showStatus: Boolean = true) {
        if (!sessionActive) {
            sessionActive = true
            if (showStatus) showNotification()
        }
        cap.activate()
        handler.removeCallbacks(release)
        handler.postDelayed(release, PEN_IDLE_MS)
    }

    private fun checkPenDevice() {
        val devices = inputManager.inputDeviceIds.map { inputManager.getInputDevice(it) }.filterNotNull()
        updateConnectedStylusMetadata(devices)
        // AP501U's BLE HID exposes mouse/consumer inputs, not SOURCE_STYLUS.
        // Stock enables TP pen mode on HID connection, before any NVT report.
        val device = devices.firstOrNull {
            it.isExternal && !it.isVirtual && penTypes.containsKey(it.vendorId to it.productId)
        }
        val wasConnected = connectedPen
        connectedPen = device != null
        if (connectedPen != wasConnected) updatePenSupport()
        if (device != null) {
            if (pairing) finishPairing(R.string.pen_paired)
            stopDiscovery()
            if (!wasConnected) Log.i(TAG, "Connected pen HID: ${device.name}")
            selectPenType(device.vendorId, device.productId)
            if (powerManager.isInteractive) {
                cap.activatePolling()
                // Bootstrap before the first stroke, including screen/user resume.
                // Device changes while connected must not renew pen activity.
                if (!wasConnected || !sessionActive) markActivity(false)
            }
        } else if (wasConnected || devices.none { inputName.isNotEmpty() && it.name == inputName }) {
            if (wasConnected) Log.i(TAG, "Disconnected pen HID")
            endSession()
        }
        if (!connectedPen) startDiscovery()
    }

    private fun startDiscovery() {
        if (destroyed || !powerManager.isInteractive || connectedPen || pairing ||
            discoveryCallback != null || !penTypes.containsKey(0x17ef to 0x617f)) return
        try {
            val adapter = bluetoothManager.adapter ?: return
            if (!adapter.isEnabled) return
            val newScanner = adapter.bluetoothLeScanner ?: return
            val callback = object : ScanCallback() {
                override fun onScanResult(callbackType: Int, result: ScanResult) {
                    val record = result.scanRecord ?: return
                    val data = record.getManufacturerSpecificData(0x02c5) ?: return
                    val info = PenInfo.fromAdvertisement(data) ?: return
                    handler.post {
                        if (discoveryCallback !== this ||
                            (pen?.address == info.address && pen?.bleSupported == true)) return@post
                        pen = info
                        status = null
                        selectPenType(info)
                        Log.i(TAG, "Discovered Tab Pen Plus pairing advertisement")
                        // Use the existing Pair action, as stock's discovery popup does.
                        showNotification()
                    }
                }
                override fun onScanFailed(errorCode: Int) {
                    handler.post {
                        if (discoveryCallback === this) {
                            Log.w(TAG, "Pen discovery failed: $errorCode")
                            stopDiscovery()
                        }
                    }
                }
            }
            discoveryScanner = newScanner
            discoveryCallback = callback
            newScanner.startScan(listOf(ScanFilter.Builder().setServiceUuid(PAIRING_UUID).build()),
                ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_POWER)
                    .setLegacy(false).build(), callback)
        } catch (e: RuntimeException) {
            stopDiscovery()
            Log.w(TAG, "Cannot discover pen", e)
        }
    }

    private fun stopDiscovery() {
        val callback = discoveryCallback
        discoveryCallback = null
        try {
            if (callback != null) discoveryScanner?.stopScan(callback)
        } catch (e: RuntimeException) {
            Log.w(TAG, "Cannot stop pen discovery", e)
        }
        discoveryScanner = null
    }

    private fun pair(address: String, fromTouch: Boolean = false) {
        if (pairing) return
        stopDiscovery()
        try {
            val adapter = bluetoothManager.adapter ?: return
            if (!adapter.isEnabled) {
                status = R.string.pen_bluetooth_off
                showNotification()
                return
            }
            val device = adapter.getRemoteDevice(address)
            if (device.bondState == BluetoothDevice.BOND_BONDED) {
                pen?.takeIf { it.address == address && it.bleSupported }?.let {
                    setStylusMetadata(address, it.vid, it.pid)
                }
                attemptedAddress = address
                status = null
                notifications.cancel(NOTIFICATION_ID)
                return
            }
            attemptedAddress = address
            pairingAddress = address
            pairing = true
            touchPairing = fromTouch
            updatePenSupport()
            status = R.string.pen_pairing
            handler.postDelayed(pairingTimeout, PAIR_TIMEOUT_MS)
            if (device.bondState == BluetoothDevice.BOND_BONDING) {
                showNotification()
                return
            }
            if (pen?.identity == "ble:$address" || pen?.partial == true) {
                // ZuiUDevice bonds the protocol's public MAC directly. The scan
                // result itself may use a different advertising address.
                if (!device.createBond(BluetoothDevice.TRANSPORT_LE)) {
                    finishPairing(R.string.pen_pair_failed)
                } else {
                    showNotification()
                }
                return
            }
            val newScanner = adapter.bluetoothLeScanner ?: run {
                finishPairing(R.string.pen_pair_failed)
                return
            }
            val callback = object : ScanCallback() {
                override fun onScanResult(callbackType: Int, result: ScanResult) {
                    handler.post {
                        if (scanCallback !== this || result.device.address != address) return@post
                        stopScan()
                        try {
                            // The controller reports an already reversed, colon-separated address.
                            if (!result.device.createBond(BluetoothDevice.TRANSPORT_LE)) {
                                finishPairing(R.string.pen_pair_failed)
                            }
                        } catch (e: RuntimeException) {
                            Log.w(TAG, "Cannot bond pen", e)
                            finishPairing(R.string.pen_pair_failed)
                        }
                    }
                }
                override fun onScanFailed(errorCode: Int) {
                    handler.post {
                        if (scanCallback === this) finishPairing(R.string.pen_pair_failed)
                    }
                }
            }
            scanner = newScanner
            scanCallback = callback
            newScanner.startScan(listOf(ScanFilter.Builder().setDeviceAddress(address).build()),
                ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY)
                    .setLegacy(false).build(), callback)
            showNotification()
        } catch (e: RuntimeException) {
            Log.w(TAG, "Cannot scan for pen", e)
            finishPairing(R.string.pen_pair_failed)
        }
    }

    private fun stopScan() {
        val callback = scanCallback
        scanCallback = null
        try {
            if (callback != null) scanner?.stopScan(callback)
        } catch (e: RuntimeException) {
            Log.w(TAG, "Cannot stop pen scan", e)
        }
        scanner = null
    }

    private fun stopPairing() {
        stopScan()
        handler.removeCallbacks(pairingTimeout)
        pairing = false
        pairingAddress = null
        touchPairing = false
        updatePenSupport()
    }

    private fun finishPairing(message: Int) {
        stopPairing()
        status = message
        if (powerManager.isInteractive) {
            showNotification()
        } else {
            // A screen-off result would otherwise leave the pairing notification behind.
            notifications.cancel(NOTIFICATION_ID)
            pairingShown = false
            status = null
        }
        startDiscovery()
    }

    private fun showNotification() {
        val info = pen ?: return
        // Bluetooth settings already show the battery; only pairing needs a notification.
        val message = status
        val canPair = canOfferPairing(info) && info.address != null && !pairing &&
            message != R.string.pen_paired && !isBonded(info.address)
        if (message == null && !canPair) {
            // Never leave a finished pairing showing as in progress.
            if (pairingShown) notifications.cancel(NOTIFICATION_ID)
            pairingShown = false
            return
        }
        try {
            val notification = Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.ic_stylus).setContentTitle(PEN_NAMES[info.vid to info.pid]
                    ?.let { getString(R.string.pen_detected_named, it) } ?: getString(R.string.pen_detected))
                .setOnlyAlertOnce(true)
            if (message != null) notification.setContentText(getString(message))
            if (message == R.string.pen_paired) {
                notification.setTimeoutAfter(PAIRED_NOTIFICATION_MS)
                status = null
            }
            if (canPair) {
                val action = PendingIntent.getService(this, 1,
                    Intent(this, PenService::class.java).setAction(ACTION_PAIR).setIdentifier(info.address),
                    PendingIntent.FLAG_IMMUTABLE)
                notification.addAction(Notification.Action.Builder(null,
                    getString(R.string.pen_pair_action), action).build())
            }
            notifications.notify(NOTIFICATION_ID, notification.build())
            pairingShown = message == R.string.pen_pairing
        } catch (e: RuntimeException) {
            Log.w(TAG, "Cannot post pen notification", e)
        }
    }

    private fun isSupportedStylus(vid: Int, pid: Int) =
        vid == 0x17ef && (pid == 0x617f || pid == 0x622e)

    private fun updateConnectedStylusMetadata(devices: List<InputDevice> =
        inputManager.inputDeviceIds.map { inputManager.getInputDevice(it) }.filterNotNull()) {
        battery.updateDevices(devices)
        haptics.updateDevices(devices, connectedHidAddresses)
        devices.filter { it.isExternal && !it.isVirtual && isSupportedStylus(it.vendorId, it.productId) }
            .forEach {
                try {
                    setStylusMetadata(it.bluetoothAddress, it.vendorId, it.productId)
                } catch (e: RuntimeException) {
                    Log.w(TAG, "Cannot identify Bluetooth pen", e)
                }
            }
    }

    private fun setStylusMetadata(address: String?, vid: Int, pid: Int) {
        if (address == null || !isSupportedStylus(vid, pid)) return
        try {
            val device = bluetoothManager.adapter?.getRemoteDevice(address) ?: return
            if (device.bondState != BluetoothDevice.BOND_BONDED) return
            if (penTypes.containsKey(vid to pid) && models.getInt(address, 0) != pid) {
                models.edit().putInt(address, pid).apply()
            }
            val type = BluetoothDevice.DEVICE_TYPE_STYLUS.toByteArray(Charsets.UTF_8)
            if (device.getMetadata(BluetoothDevice.METADATA_DEVICE_TYPE)?.contentEquals(type) == true) return
            if (!device.setMetadata(BluetoothDevice.METADATA_DEVICE_TYPE, type)) {
                Log.w(TAG, "Cannot set pen stylus metadata")
            }
        } catch (e: RuntimeException) {
            Log.w(TAG, "Cannot set pen stylus metadata", e)
        }
    }

    private fun isBonded(address: String) = try {
        bluetoothManager.adapter?.getRemoteDevice(address)?.bondState == BluetoothDevice.BOND_BONDED
    } catch (e: RuntimeException) {
        false
    }

    private fun endSession() {
        haptics.suspend("session ended")
        sessionActive = false
        handler.removeCallbacks(release)
        cap.release()
        stopPairing()
        stopDiscovery()
        notifications.cancel(NOTIFICATION_ID)
        pairingShown = false
        pen = null
        attemptedAddress = null
        status = null
    }

    override fun onDestroy() {
        destroyed = true
        tail.reset()
        if (penTypes.containsKey(0x17ef to 0x622e)) {
            contentResolver.unregisterContentObserver(eraserObserver)
        }
        haptics.destroy()
        observer.stopObserving()
        inputManager.unregisterInputDeviceListener(deviceListener)
        unregisterReceiver(receiver)
        inputReceiver?.dispose()
        monitor?.dispose()
        endSession()
        stopReconnects()
        hidHost?.let { bluetoothManager.adapter?.closeProfileProxy(BluetoothProfile.HID_HOST, it) }
        hidHost = null
        battery.destroy()
        gattSessions.destroy()
        cap.destroy()
        handler.removeCallbacksAndMessages(null)
        super.onDestroy()
    }

    private data class PenInfo(val identity: String, val vid: Int, val pid: Int,
        val address: String?,
        val bleSupported: Boolean, val identified: Boolean, val controllerType: Int? = null,
        val battery: Int? = null) {
        val partial get() = vid == 0xffff && pid == 0xffff

        companion object {
            fun parseAddress(mac: String?): String? = mac?.uppercase(Locale.ROOT)?.takeIf {
                it.matches(Regex("(?:[0-9A-F]{2}:){5}[0-9A-F]{2}")) &&
                    it != "00:00:00:00:00:00" && it != "FF:FF:FF:FF:FF:FF"
            }

            fun fromAdvertisement(data: ByteArray): PenInfo? {
                // The baldur stock ZuiUDevice: ZuiPairV2, Lenovo company 0x02c5,
                // little-endian check code 0x908570 and Picasso device ID 1.
                if (data.size < 13 || data[0] != 0x70.toByte() || data[1] != 0x85.toByte() ||
                    data[2] != 0x90.toByte() || data[4] != 1.toByte()) return null
                val address = (11 downTo 6).joinToString(":") {
                    "%02X".format(Locale.ROOT, data[it].toInt() and 0xff)
                }
                if (address == "00:00:00:00:00:00" || address == "FF:FF:FF:FF:FF:FF") return null
                return PenInfo("ble:$address", 0x17ef, 0x617f, address, true, true)
            }

            fun parse(info: String?, mac: String?): PenInfo? {
                val fields = info?.split(';') ?: return null
                if (fields.size != 5) return null
                val type = fields[0].toIntOrNull()?.takeIf { it in 0..255 && it != 170 } ?: return null
                val second = fields[1].toIntOrNull()?.takeIf { it in 0..255 } ?: return null
                val battery = second.takeIf { it in 0..100 }
                val pid = fields[2].removePrefix("0x").toIntOrNull(16)?.takeIf { it in 0..65535 } ?: return null
                val vid = fields[3].removePrefix("0x").toIntOrNull(16)?.takeIf { it in 0..65535 } ?: return null
                val sn = fields[4].removePrefix("0x").toIntOrNull(16)?.takeIf { it in 0..0xffffff } ?: return null
                val identified = !((type == 0 || type == 255) &&
                    pid == 0xffff && vid == 0xffff && sn == 0x3fffff)
                val address = parseAddress(mac)
                // Exclude non-BLE Monet types (4/7/255).
                val supported = vid == 0x17ef && when (type) {
                    1 -> pid == 0x612b
                    2, 3 -> pid == 0x617f
                    5 -> pid == 0x61a1
                    6 -> pid == 0x622e
                    else -> false
                }
                return PenInfo("$type:$pid:$vid:$sn", vid, pid, address, supported, identified, type,
                    battery)
            }
        }
    }

    companion object {
        private const val TAG = "LenovoPenService"
        private val PAIRING_UUID = ParcelUuid.fromString("0000f9ea-0000-1000-8000-00805f9b34fb")
        private const val PEN_TYPE_PROPERTY = "sys.lenovo.pen.type"
        private const val PEN_SUPPORT_PROPERTY = "sys.lenovo.pen.support"
        private const val PEN_IDLE_MS = 10000L
        private const val PAIR_TIMEOUT_MS = 30000L
        private const val RECONNECT_TIMEOUT_MS = 15000L
        private const val PAIRED_NOTIFICATION_MS = 5000L
        private const val CHANNEL = "LenovoPenAlerts"
        private const val LEGACY_CHANNEL = "LenovoPen"
        private const val NOTIFICATION_ID = 1000
        internal const val ACTION_QUERY_MODEL = "io.github.miner7222.pen.QUERY_MODEL"
        internal const val ACTION_TAIL_BUTTON = "io.github.miner7222.pen.TAIL_BUTTON"
        internal const val ACTION_LINK_NOTICE = "io.github.miner7222.pen.LINK_NOTICE"
        private const val ACTION_PAIR = "io.github.miner7222.pen.PAIR"
        // Product names the pens advertise over Bluetooth.
        private val PEN_NAMES = mapOf(
            (0x17ef to 0x617f) to "Lenovo Tab Pen Plus",
            (0x17ef to 0x622e) to "Lenovo Tab Pen Pro 2",
        )
    }
}
