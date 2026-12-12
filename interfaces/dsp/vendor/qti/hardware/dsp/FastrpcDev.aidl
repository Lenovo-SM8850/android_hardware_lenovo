// SPDX-License-Identifier: Apache-2.0

package vendor.qti.hardware.dsp;

import android.hardware.common.NativeHandle;
import vendor.qti.hardware.dsp.DSPError;

@VintfStability
parcelable FastrpcDev {
    DSPError result;
    NativeHandle handle;
}
