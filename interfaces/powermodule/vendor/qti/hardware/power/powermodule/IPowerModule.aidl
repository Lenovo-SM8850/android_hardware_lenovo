// SPDX-License-Identifier: Apache-2.0

package vendor.qti.hardware.power.powermodule;

@VintfStability
interface IPowerModule {
    oneway void powerSendEvents(int event, String name, int pid, int tid, in int[] data);
}
