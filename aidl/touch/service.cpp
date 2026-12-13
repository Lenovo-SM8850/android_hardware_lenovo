/*
 * SPDX-FileCopyrightText: 2025 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "vendor.lineage.touch-service.lenovo"

#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

#include <cstdlib>
#include <string>

#ifdef ENABLE_HTPR
#include "HighTouchPollingRate.h"
#endif
#include "TouchPolicy.h"

using aidl::vendor::lenovo::hardware::touchpolicy::TouchPolicy;

int main() {
    ABinderProcess_setThreadPoolMaxThreadCount(0);
#ifdef ENABLE_HTPR
    using aidl::vendor::lineage::touch::HighTouchPollingRate;
    const auto polling = ndk::SharedRefBase::make<HighTouchPollingRate>();
    const std::string pollingInstance = std::string(HighTouchPollingRate::descriptor) + "/default";
    const binder_status_t pollingStatus =
            AServiceManager_addService(polling->asBinder().get(), pollingInstance.c_str());
    CHECK_EQ(pollingStatus, STATUS_OK) << "Failed to register " << pollingInstance;
#endif
    const auto policy = ndk::SharedRefBase::make<TouchPolicy>();
    const std::string policyInstance = std::string(TouchPolicy::descriptor) + "/default";
    const binder_status_t status =
            AServiceManager_addService(policy->asBinder().get(), policyInstance.c_str());
    CHECK_EQ(status, STATUS_OK) << "Failed to register " << policyInstance;
    ABinderProcess_joinThreadPool();
    return EXIT_FAILURE;
}
