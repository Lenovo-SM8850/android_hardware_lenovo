// SPDX-License-Identifier: Apache-2.0

package vendor.qti.hardware.qconfig;

import vendor.qti.hardware.qconfig.IQConfigListener;
import vendor.qti.hardware.qconfig.QConfigPresetIdResult;
import vendor.qti.hardware.qconfig.QConfigPresetParam;
import vendor.qti.hardware.qconfig.QConfigUserParam;
import vendor.qti.hardware.qconfig.Result;

@VintfStability
interface IQConfig {
    Result addUserConfigListener(in String[] modules, IQConfigListener listener);
    Result clearUserConfig(String moduleName, String key);
    Result getPresets(String moduleName, String presetId, out QConfigPresetParam[] presets);
    QConfigPresetIdResult getUserConfigValue(String moduleName, String key);
    Result removeUserConfigListener(IQConfigListener listener);
    Result setUserConfigs(String moduleName, in QConfigUserParam[] configs);
}
