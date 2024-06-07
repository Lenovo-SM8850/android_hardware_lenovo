/*
 * SPDX-FileCopyrightText: 2024-2025 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include <aidl/android/hardware/power/BnPower.h>

using aidl::android::hardware::power::Mode;

namespace aidl::android::hardware::power::impl {

bool isDeviceSpecificModeSupported(Mode type, bool* /* _aidl_return */) {
    switch (type) {
        default:
            return false;
    }
}

bool setDeviceSpecificMode(Mode type, bool /* enabled */) {
    switch (type) {
        default:
            return false;
    }
}

}  // namespace
