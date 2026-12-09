// SPDX-License-Identifier: Apache-2.0

#include "Qspmhal.h"

#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <android/log.h>
#include <minijail.h>

#include <csignal>
#include <cstdlib>
#include <new>
#include <string>

using aidl::vendor::qti::qspmhal::Qspmhal;

extern void set_debug_log_flag(int);
extern "C" int debug_mode;

namespace {
constexpr char kLogTag[] = "vendor.qti.qspmhal-service";
}

int main() {
    android::SetUpMinijail("/vendor/etc/seccomp_policy/qspm.policy", "");
    std::signal(SIGHUP, set_debug_log_flag);
    if (debug_mode) {
        __android_log_print(ANDROID_LOG_INFO, kLogTag, "We are inside QSPM HAL service");
    }
    ABinderProcess_setThreadPoolMaxThreadCount(0);

    auto* qspmhal = ::new (std::calloc(1, sizeof(Qspmhal))) Qspmhal;
    const auto service = qspmhal->ref<Qspmhal>();
    const std::string instance = std::string{} + Qspmhal::descriptor + "/default";
    const auto status = AServiceManager_addService(service->asBinder().get(), instance.c_str());
    CHECK_EQ(status, STATUS_OK);

    ABinderProcess_joinThreadPool();
    __android_log_print(ANDROID_LOG_ERROR, kLogTag, "Can't register QSPM HAL service");
    return 1;
}
