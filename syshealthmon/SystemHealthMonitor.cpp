// SPDX-License-Identifier: Apache-2.0

#include <aidl/vendor/qti/syshealthmon/ISysHealthMon.h>
#include <android/binder_manager.h>

#include <cstdint>
#include <string>

using aidl::vendor::qti::syshealthmon::ISysHealthMon;

extern "C" int check_system_health() {
    const std::string instance = std::string(ISysHealthMon::descriptor) + "/default";
    ndk::SpAIBinder binder(AServiceManager_getService(instance.c_str()));
    if (!binder.get()) return -1;

    const auto monitor = ISysHealthMon::fromBinder(binder);
    if (!monitor) return -1;

    int32_t result = -1;
    const auto status = monitor->checkSystemHealth("all", &result);
    return status.isOk() ? result : -1;
}
