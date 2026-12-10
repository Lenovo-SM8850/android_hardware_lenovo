// SPDX-License-Identifier: Apache-2.0

#define LOG_TAG "vendor.dolby.media.c2-default-service-dax"

#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <binder/ProcessState.h>
#include <codec2/aidl/ComponentStore.h>
#include <codec2/aidl/ParamTypes.h>
#include <codec2/hidl/1.0/ComponentStore.h>
#include <hidl/HidlTransportSupport.h>
#include <log/log.h>
#include <signal.h>

#include <memory>
#include <string>

namespace android {
std::shared_ptr<C2ComponentStore> GetCodec2DolbyComponentStore();
}

namespace {

namespace aidl_c2 = ::aidl::android::hardware::media::c2;
namespace hidl_c2 = ::android::hardware::media::c2::V1_0;

constexpr int kThreadCount = 8;
constexpr char kCreateError[] = "Cannot create Dolby Codec2's IComponentStore service.";
constexpr char kRegisterError[] = "Cannot register Dolby Codec2's IComponentStore service.";
constexpr char kRegistered[] = "Dolby Codec2's IComponentStore service registered.";

void RegisterAidlStore() {
    ALOGD("Instantiating Dolby Codec2's IComponentStore AIDL service...");
    std::shared_ptr<aidl_c2::IComponentStore> store =
            ndk::SharedRefBase::make<aidl_c2::utils::ComponentStore>(
                    android::GetCodec2DolbyComponentStore());
    if (!store) {
        ALOGE(kCreateError);
        return;
    }

    const std::string name = std::string(aidl_c2::IComponentStore::descriptor) + "/default9";
    if (AServiceManager_addService(store->asBinder().get(), name.c_str()) == STATUS_OK) {
        ALOGI(kRegistered);
    } else {
        ALOGE(kRegisterError);
    }
}

void RegisterHidlStore() {
    ALOGD("Instantiating Dolby Codec2's IComponentStore HIDL service...");
    android::sp<hidl_c2::IComponentStore> store;
    store = new hidl_c2::utils::ComponentStore(android::GetCodec2DolbyComponentStore());
    if (!store) {
        ALOGE(kCreateError);
        return;
    }

    if (store->registerAsService("default9") == android::OK) {
        ALOGI(kRegistered);
    } else {
        ALOGE(kRegisterError);
    }
}

}  // namespace

int main() {
    signal(SIGPIPE, SIG_IGN);
    const bool aidl = aidl_c2::utils::IsSelected();
    ALOGD("vendor.dolby.media.c2%s-service-dax starting...", aidl ? "-V1" : "@1.0");

    if (aidl) {
        ABinderProcess_setThreadPoolMaxThreadCount(kThreadCount);
        ABinderProcess_startThreadPool();
        RegisterAidlStore();
        ABinderProcess_joinThreadPool();
    } else {
        android::ProcessState::initWithDriver("/dev/vndbinder");
        android::ProcessState::self()->startThreadPool();
        android::hardware::configureRpcThreadpool(kThreadCount, true);
        RegisterHidlStore();
        android::hardware::joinRpcThreadpool();
    }
    return 0;
}
