/*
 * SPDX-FileCopyrightText: 2024-2025 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include <aidl/android/hardware/power/BnPower.h>

#include <android-base/properties.h>

using aidl::android::hardware::power::Mode;

namespace aidl::android::hardware::power::impl {

bool isDeviceSpecificModeSupported(Mode type, bool* _aidl_return) {
    switch (type) {
        case Mode::GAME:
            *_aidl_return = true;
            return true;
        default:
            return false;
    }
}

bool setDeviceSpecificMode(Mode type, bool enabled) {
    switch (type) {
        case Mode::GAME:
            ::android::base::SetProperty("vendor.lenovo.game_mode", enabled ? "1" : "0");
            return true;
        default:
            return false;
    }
}

}  // namespace
