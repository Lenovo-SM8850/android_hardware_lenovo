// SPDX-License-Identifier: Apache-2.0

package com.qualcomm.qti.poweroffalarm;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.os.IBinder;
import android.os.RemoteException;
import android.os.ServiceManager;
import android.os.ServiceSpecificException;
import android.os.SystemClock;
import android.preference.PreferenceManager;
import android.text.TextUtils;
import android.util.Log;

import java.util.TreeSet;
import java.util.concurrent.Executor;
import java.util.concurrent.Executors;

import vendor.qti.hardware.alarm.IAlarm;

public final class PowerOffAlarmBroadcastReceiver extends BroadcastReceiver {
    private static final String TAG = "PowerOffAlarm";
    private static final String SET = "org.codeaurora.poweroffalarm.action.SET_ALARM";
    private static final String CANCEL = "org.codeaurora.poweroffalarm.action.CANCEL_ALARM";
    private static final String KEY = "alarm_time_array";
    private static final Executor UPDATES = Executors.newSingleThreadExecutor();
    private static final long START_TIMEOUT_MS = 3000;

    @Override
    public void onReceive(Context context, Intent intent) {
        String action = intent.getAction();
        if (!SET.equals(action) && !CANCEL.equals(action)) return;

        long time = intent.getLongExtra("time", 0L);
        if (SET.equals(action) && time < System.currentTimeMillis()) return;
        PendingResult pending = goAsync();
        UPDATES.execute(() -> {
            try {
                update(context, action, time);
            } finally {
                pending.finish();
            }
        });
    }

    private static IAlarm connect() {
        String name = IAlarm.DESCRIPTOR + "/default";
        if (!ServiceManager.isDeclared(name)) return null;
        // getService starts the lazy HAL. checkService only observes registration.
        long deadline = SystemClock.elapsedRealtime() + START_TIMEOUT_MS;
        IBinder binder = ServiceManager.getService(name);
        while (binder == null && SystemClock.elapsedRealtime() < deadline) {
            SystemClock.sleep(50);
            binder = ServiceManager.checkService(name);
        }
        return IAlarm.Stub.asInterface(binder);
    }

    private static void update(Context context, String action, long time) {
        long now = System.currentTimeMillis();
        SharedPreferences prefs = PreferenceManager.getDefaultSharedPreferences(
                context.createDeviceProtectedStorageContext());
        TreeSet<Long> alarms = new TreeSet<>();
        for (String value : TextUtils.split(prefs.getString(KEY, ""), ",")) {
            try {
                long stored = Long.parseLong(value);
                if (stored >= now) alarms.add(stored);
            } catch (NumberFormatException e) {
                Log.w(TAG, "Ignoring malformed alarm time");
            }
        }
        if (SET.equals(action)) {
            alarms.add(time);
        } else {
            alarms.remove(time);
        }

        try {
            IAlarm service = connect();
            long rtc = service == null || alarms.isEmpty() ? -1 : service.getRtcTime();
            now = System.currentTimeMillis();
            alarms.headSet(now, true).clear();
            if (service == null) {
                Log.e(TAG, "Alarm HAL unavailable");
                return;
            }
            int result;
            if (alarms.isEmpty()) {
                result = service.cancelAlarm();
            } else {
                // PowerOffAlarmService already accounts for boot time.
                long remaining = alarms.first() - now;
                if (rtc < 0) {
                    Log.e(TAG, "Failed to read RTC");
                    return;
                }
                result = service.setAlarm(rtc + remaining / 1000);
            }
            if (result != 0) Log.e(TAG, "RTC update failed: " + result);
        } catch (RemoteException | ServiceSpecificException | SecurityException e) {
            Log.e(TAG, "Unable to update RTC", e);
        } finally {
            if (!prefs.edit().putString(KEY, TextUtils.join(",", alarms)).commit()) {
                Log.e(TAG, "Failed to save alarm times");
            }
        }
    }
}
