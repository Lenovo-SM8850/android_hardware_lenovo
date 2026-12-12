// SPDX-License-Identifier: Apache-2.0

package vendor.qti.hardware.dsp;

import vendor.qti.hardware.dsp.DSPDomain;
import vendor.qti.hardware.dsp.DSPError;
import vendor.qti.hardware.dsp.FastrpcDev;

@VintfStability
interface IDspManager {
    DSPError closeSession(in DSPDomain domain);
    FastrpcDev openSession(in DSPDomain domain);
}
