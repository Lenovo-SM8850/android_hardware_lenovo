// SPDX-License-Identifier: Apache-2.0

#include "Servicetracker.h"

#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <android/log.h>

#include <cstdlib>
#include <new>
#include <string>

using aidl::vendor::qti::hardware::servicetrackeraidl::implementation::Servicetracker;

int main() {
    __android_log_print(ANDROID_LOG_ERROR, nullptr, "Servicetracker AIDL starting up");
    if (!ABinderProcess_setThreadPoolMaxThreadCount(16)) {
        LOG(INFO) << "failed to set thread pool max thread count";
        return 1;
    }
    auto* tracker = ::new (std::calloc(1, sizeof(Servicetracker))) Servicetracker;
    const auto service = tracker->ref<Servicetracker>();
    const std::string instance = std::string{} + Servicetracker::descriptor + "/default";
    const auto status = AServiceManager_addService(service->asBinder().get(), instance.c_str());
    CHECK(status == STATUS_OK);

    ABinderProcess_joinThreadPool();
    return 0;
}
