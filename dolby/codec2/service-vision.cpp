// SPDX-License-Identifier: Apache-2.0

#define LOG_TAG "vendor.dolby.media.c2-service-vision"

#include <android-base/logging.h>
#include <android-base/properties.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <codec2/aidl/ComponentStore.h>
#include <signal.h>

#include <memory>
#include <string>

namespace android {
std::shared_ptr<C2ComponentStore> GetCodec2DolbyComponentStore();
}

int main() {
    namespace c2 = ::aidl::android::hardware::media::c2;
    const bool aidl = android::base::GetProperty("media.c2.hal.selection", "hidl") == "aidl";
    LOG(INFO) << "vendor.dolby.media.c2" << (aidl ? "-V1" : "@1.0")
              << "-service-vision starting...";
    signal(SIGPIPE, SIG_IGN);
    if (!aidl) {
        return 0;
    }

    ABinderProcess_setThreadPoolMaxThreadCount(8);
    ABinderProcess_startThreadPool();
    LOG(INFO) << "Instantiating Dolby Vision Codec2's V1 IComponentStore service...";
    std::shared_ptr<c2::IComponentStore> store =
            ndk::SharedRefBase::make<c2::utils::ComponentStore>(
                    android::GetCodec2DolbyComponentStore());
    if (!store) {
        LOG(ERROR) << "Cannot create Dolby Vision Codec2's IComponentStore service.";
    } else {
        const std::string name = std::string(c2::IComponentStore::descriptor) + "/default8";
        if (AServiceManager_addService(store->asBinder().get(), name.c_str()) == STATUS_OK) {
            LOG(INFO) << "Dolby Vision Codec2's IComponentStore service registered. Instance name: \""
                      << name << "\".";
        } else {
            LOG(ERROR) << "Cannot register Dolby Vision Codec2's IComponentStore service with "
                          "instance name << \""
                       << name << "\".";
        }
    }
    ABinderProcess_joinThreadPool();
    return 0;
}
