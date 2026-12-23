// SPDX-FileCopyrightText: 2026 miner7222
// SPDX-License-Identifier: Apache-2.0

#define LOG_TAG "libtrigger-handler"

#include <aidl/vendor/qti/qspmhal/IQspmhal.h>
#include <android-base/properties.h>
#include <android/binder_manager.h>
#include <log/log.h>

#include <memory>
#include <mutex>
#include <string>

using aidl::vendor::qti::qspmhal::IQspmhal;

namespace {

std::shared_ptr<IQspmhal> getService() {
    static std::mutex mutex;
    static std::shared_ptr<IQspmhal> service;

    std::lock_guard lock(mutex);
    if (service == nullptr || !AIBinder_isAlive(service->asBinder().get())) {
        const std::string instance = std::string(IQspmhal::descriptor) + "/default";
        service = IQspmhal::fromBinder(
                ndk::SpAIBinder(AServiceManager_checkService(instance.c_str())));
    }
    return service;
}

}  // namespace

extern "C" __attribute__((visibility("default"))) void set_info(
        const char* packageName, const char* versionEvent, int* pid) {
    static const bool enabled =
            android::base::GetBoolProperty("ro.vendor.qspm.enable", false);
    if (!enabled || packageName == nullptr || versionEvent == nullptr || pid == nullptr) {
        return;
    }
    const auto service = getService();
    if (service == nullptr) {
        ALOGV("Graphics profile service is not available");
        return;
    }
    const auto status = service->setAppInfoH(*pid, packageName, versionEvent);
    if (!status.isOk()) {
        ALOGW("Failed to register %s (%d): %s", packageName, *pid,
              status.getDescription().c_str());
    }
}
