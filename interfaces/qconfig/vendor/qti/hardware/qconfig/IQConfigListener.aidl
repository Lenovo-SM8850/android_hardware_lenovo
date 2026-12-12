// SPDX-License-Identifier: Apache-2.0

package vendor.qti.hardware.qconfig;

import vendor.qti.hardware.qconfig.ChangedType;
import vendor.qti.hardware.qconfig.QConfigUserParam;

@VintfStability
interface IQConfigListener {
    void onConfigChanged(String moduleName, ChangedType change, in QConfigUserParam[] configs);
}
