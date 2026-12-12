// SPDX-License-Identifier: Apache-2.0

package com.qualcomm.timeservice;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.os.PowerManager;
import android.util.Log;

import java.io.DataInputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.TimeZone;
import java.util.concurrent.Executor;
import java.util.concurrent.Executors;

public final class TimeServiceBroadcastReceiver extends BroadcastReceiver {
    private static final String TAG = "TimeService";
    private static final Executor UPDATES = Executors.newSingleThreadExecutor();
    private static final LocalSocketAddress ADDRESS = new LocalSocketAddress(
            "time_genoff", LocalSocketAddress.Namespace.ABSTRACT);
    private static final int ATS_USER = 2;
    private static final int ATS_USER_TZ_DL = 6;
    private static final int TIME_MSEC = 1;
    private static final int SET_TIME = 0;
    private static final int SET_TIMEZONE = 5;
    private static final int REQUEST_SIZE = 24;
    private static final int SOCKET_TIMEOUT_MS = 2000;

    @Override
    public void onReceive(Context context, Intent intent) {
        String action = intent.getAction();
        boolean timezone = Intent.ACTION_TIMEZONE_CHANGED.equals(action);
        if (!timezone && !Intent.ACTION_TIME_CHANGED.equals(action)) return;

        PowerManager.WakeLock lock = context.getSystemService(PowerManager.class)
                .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, TAG);
        lock.acquire(9000);
        PendingResult pending = goAsync();
        UPDATES.execute(() -> {
            try {
                update(timezone);
            } catch (IOException e) {
                Log.e(TAG, "Failed to send " + action, e);
            } finally {
                lock.release();
                pending.finish();
            }
        });
    }

    private static void update(boolean timezone) throws IOException {
        try (LocalSocket socket = new LocalSocket()) {
            socket.connect(ADDRESS);
            socket.setSoTimeout(SOCKET_TIMEOUT_MS);
            long now = System.currentTimeMillis();
            // The daemon expects the timezone offset in minutes even with TIME_MSEC.
            long value = timezone ? TimeZone.getDefault().getOffset(now) / 60000 : now;
            ByteBuffer request = ByteBuffer.allocate(REQUEST_SIZE).order(ByteOrder.LITTLE_ENDIAN);
            request.putInt(timezone ? ATS_USER_TZ_DL : ATS_USER);
            request.putInt(TIME_MSEC);
            request.putInt(timezone ? SET_TIMEZONE : SET_TIME);
            request.putInt(-1);
            request.putLong(value);
            socket.getOutputStream().write(request.array());

            byte[] reply = new byte[REQUEST_SIZE + Integer.BYTES];
            new DataInputStream(socket.getInputStream()).readFully(reply);
            int result = ByteBuffer.wrap(reply).order(ByteOrder.LITTLE_ENDIAN).getInt(REQUEST_SIZE);
            if (result != 0) {
                Log.e(TAG, "time_genoff returned " + result);
            }
        }
    }
}
