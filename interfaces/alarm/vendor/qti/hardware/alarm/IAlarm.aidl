// SPDX-License-Identifier: Apache-2.0
// Reconstructed declaration of an existing vendor interface.

package vendor.qti.hardware.alarm;

@VintfStability
interface IAlarm {
    int cancelAlarm();
    long getAlarm();
    long getRtcTime();
    int setAlarm(in long time);
}
