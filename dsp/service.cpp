// SPDX-License-Identifier: Apache-2.0

#define LOG_TAG "dsp-service"

#include <aidl/vendor/qti/hardware/dsp/BnDspManager.h>
#include <aidl/vendor/qti/hardware/dsp/BnDspService.h>
#include <android-base/unique_fd.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <fcntl.h>
#include <log/log.h>
#include <minijail.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>

namespace aidl::vendor::qti::hardware::dsp {

using ::ndk::ScopedAStatus;

class DspManager final : public BnDspManager {
  public:
    ScopedAStatus closeSession(const DSPDomain& request, DSPError* result) override {
        const auto domain = static_cast<uint32_t>(request.domain);
        if (domain >= devices_.size()) {
            *result = DSPError::FAILED;
            return ScopedAStatus::ok();
        }
        std::lock_guard lock(mutex_);
        devices_[domain].reset();
        *result = DSPError::OK;
        return ScopedAStatus::ok();
    }

    ScopedAStatus openSession(const DSPDomain& request, FastrpcDev* result) override {
        const auto domain = static_cast<uint32_t>(request.domain);
        result->result = DSPError::FAILED;
        result->handle.fds.clear();
        result->handle.ints.clear();
        if (domain >= devices_.size()) {
            return ScopedAStatus::fromExceptionCode(static_cast<binder_exception_t>(-38));
        }
        if ((domain & 3u) != 3u) return ScopedAStatus::ok();

        std::lock_guard lock(mutex_);
        auto& device = devices_[domain];
        if (device.get() < 0) {
            device.reset(open("/dev/fastrpc-cdsp", O_RDONLY | O_NONBLOCK | O_CLOEXEC));
            if (device.get() < 0) return ScopedAStatus::ok();
        }
        // Keep a session descriptor independent of the outgoing parcel.
        const int copy = fcntl(device.get(), F_DUPFD_CLOEXEC, 0);
        if (copy < 0) return ScopedAStatus::ok();
        result->handle.fds.emplace_back(copy);
        result->result = DSPError::OK;
        return ScopedAStatus::ok();
    }

  private:
    std::mutex mutex_;
    std::array<::android::base::unique_fd, 24> devices_;
};

class DspService final : public BnDspService {
  public:
    ScopedAStatus getNewDSPSession(int32_t, std::shared_ptr<IDspManager>* result) override {
        *result = ::ndk::SharedRefBase::make<DspManager>();
        return ScopedAStatus::ok();
    }
};

}  // namespace aidl::vendor::qti::hardware::dsp

int main() {
    using aidl::vendor::qti::hardware::dsp::DspService;
    android::SetUpMinijail("/vendor/etc/seccomp_policy/vendor.qti.hardware.dsp.policy", "");
    ABinderProcess_setThreadPoolMaxThreadCount(10);
    const auto service = ndk::SharedRefBase::make<DspService>();
    const std::string instance = std::string(DspService::descriptor) + "/default";
    if (AServiceManager_addServiceWithFlags(service->asBinder().get(), instance.c_str(),
                                           ADD_SERVICE_ALLOW_ISOLATED) != STATUS_OK) {
        ALOGE("Failed to register %s", instance.c_str());
        return EXIT_FAILURE;
    }
    ABinderProcess_joinThreadPool();
    return EXIT_FAILURE;
}
