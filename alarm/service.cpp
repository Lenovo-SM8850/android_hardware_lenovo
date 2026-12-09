// SPDX-License-Identifier: Apache-2.0

#include "Alarm.h"

#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <android/log.h>

#include <cstdlib>
#include <new>
#include <string>

using aidl::vendor::qti::hardware::alarm::Alarm;

int main() {
    ABinderProcess_setThreadPoolMaxThreadCount(0);
    ABinderProcess_startThreadPool();

    auto* alarm = ::new (std::calloc(1, sizeof(Alarm))) Alarm;
    const auto service = alarm->ref<Alarm>();
    const std::string instance = std::string{} + Alarm::descriptor + "/default";
    const auto status = AServiceManager_addService(service->asBinder().get(), instance.c_str());
    CHECK_EQ(status, STATUS_OK);

    __android_log_print(ANDROID_LOG_INFO, "vendor.qti.hardware.alarm-service",
                        "IAlarm service starts to join service pool");
    ABinderProcess_joinThreadPool();
    return 1;
}
