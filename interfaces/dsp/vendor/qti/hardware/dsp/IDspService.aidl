// SPDX-License-Identifier: Apache-2.0

package vendor.qti.hardware.dsp;

import vendor.qti.hardware.dsp.IDspManager;

@VintfStability
interface IDspService {
    IDspManager getNewDSPSession(int sessionId);
}
