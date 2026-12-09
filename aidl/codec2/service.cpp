// SPDX-License-Identifier: Apache-2.0

#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <android/log.h>
#include <codec2/aidl/ComponentStore.h>
#include <dlfcn.h>
#include <minijail.h>
#include <signal.h>
#include <string.h>

#include <memory>
#include <string>

struct QC2ComponentStoreFactory {
    virtual ~QC2ComponentStoreFactory();
    virtual std::shared_ptr<C2ComponentStore> getStore();
};

namespace {

using aidl::android::hardware::media::c2::IComponentStore;
using aidl::android::hardware::media::c2::utils::ComponentStore;
using StoreFactoryGetter = QC2ComponentStoreFactory* (*)(int, int);

#ifdef C2_AUDIO_SERVICE
constexpr char kLogTag[] = "vendor.qti.media.c2audio@1.0-service";
constexpr char kCore[] = "libqc2audio_core.so";
constexpr char kFactoryGetter[] = "QC2AudioComponentStoreFactoryGetter";
constexpr char kBasePolicy[] = "/vendor/etc/seccomp_policy/c2audio.vendor.base-arm64.policy";
constexpr char kExtPolicy[] = "/vendor/etc/seccomp_policy/c2audio.vendor.ext-arm64.policy";
constexpr char kProcessName[] = "media.audio.qc.codec";
constexpr char kInstanceSuffix[] = "/default2";
constexpr char kOpenError[] = "QC2AudioHALService: failed to open %s: %s";
constexpr char kLookupError[] = "QC2AudioHALService: failed to load symbol %s: %s";
constexpr char kFactoryError[] = "QC2AudioHALService: failed to get Store factory !";
constexpr char kStoreError[] = "Cannot create Codec2Audio's IComponentStore default2 service.";
constexpr char kRegistered[] = "Codec2Audio's IComponentStore default2 service registered.";
#else
constexpr char kLogTag[] = "vendor.qti.media.c2@1.0-service";
constexpr char kCore[] = "libqcodec2_core.so";
constexpr char kFactoryGetter[] = "QC2ComponentStoreFactoryGetter";
constexpr char kBasePolicy[] = "/vendor/etc/seccomp_policy/codec2.vendor.base-arm64.policy";
constexpr char kExtPolicy[] = "/vendor/etc/seccomp_policy/codec2.vendor.ext-arm64.policy";
constexpr char kProcessName[] = "media.hwcodec";
constexpr char kInstanceSuffix[] = "/default";
constexpr char kOpenError[] = "QC2HALService: failed to open %s: %s";
constexpr char kLookupError[] = "QC2HALService: failed to load symbol %s: %s";
constexpr char kFactoryError[] = "QC2HALService: failed to get Store factory !";
constexpr char kStoreError[] = "Cannot create Codec2's IComponentStore default AIDL service.";
constexpr char kRegistered[] = "Codec2's IComponentStore default AIDL service created.";
#endif

QC2ComponentStoreFactory* loadFactory(void* handle) {
    auto getter = reinterpret_cast<StoreFactoryGetter>(dlsym(handle, kFactoryGetter));
    if (getter == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, kLookupError, kFactoryGetter, dlerror());
        return nullptr;
    }

    auto* factory = getter(1, 0);
    if (factory == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, kFactoryError);
    }
    return factory;
}

}  // namespace

int main(int argc, char** argv) {
#ifdef C2_AUDIO_SERVICE
    __android_log_print(ANDROID_LOG_DEBUG, kLogTag, "media HW codec service starting...");
#endif
    signal(SIGPIPE, SIG_IGN);
    __android_log_print(ANDROID_LOG_DEBUG, kLogTag, "media HW codec (64-bit) service starting...");
    android::SetUpMinijail(
            std::string(kBasePolicy, strlen(kBasePolicy)), std::string(kExtPolicy, strlen(kExtPolicy)));

    if (argc > 0 && argv != nullptr && argv[0] != nullptr) {
        strlcpy(argv[0], kProcessName, strlen(argv[0]));
    }

    ABinderProcess_setThreadPoolMaxThreadCount(8);
    ABinderProcess_startThreadPool();

    void* handle = dlopen(kCore, RTLD_NOW);
    if (handle == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, kOpenError, kCore, dlerror());
#ifdef C2_AUDIO_SERVICE
        ABinderProcess_joinThreadPool();
#endif
        return 0;
    }

    std::shared_ptr<ComponentStore> service;
    if (auto* factory = loadFactory(handle)) {
        service = ndk::SharedRefBase::make<ComponentStore>(factory->getStore());
        if (service) {
            std::string instance(IComponentStore::descriptor);
            // Keep the out-of-line libc++ append call.
            [[clang::noinline]] instance.append(kInstanceSuffix, strlen(kInstanceSuffix));

            ndk::ICInterface& binderInterface = *service;
            const auto status =
                    AServiceManager_addService(binderInterface.asBinder().get(), instance.c_str());
            if (status == STATUS_OK) {
                __android_log_print(ANDROID_LOG_INFO, kLogTag, kRegistered);
            } else {
#ifdef C2_AUDIO_SERVICE
                __android_log_print(
                        ANDROID_LOG_ERROR, kLogTag,
                        "Codec2Audio's IComponentStore default2 service registration "
                        "failed with error %d",
                        status);
#else
                __android_log_print(
                        ANDROID_LOG_ERROR, kLogTag,
                        "Cannot register Codec2's IComponentStore default AIDL service...");
                dlclose(handle);
                return 0;
#endif
            }
        } else {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag, kStoreError);
        }
    }

    if (service) {
        ABinderProcess_joinThreadPool();
    } else {
        dlclose(handle);
    }
    return 0;
}
