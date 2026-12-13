/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include "LenovoPen.h"

#include <aidl/vendor/lenovo/hardware/pen/BnPen.h>
#include <aidl/vendor/lineage/accessories/Accessories.h>
#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <cutils/android_filesystem_config.h>

using aidl::vendor::lenovo::hardware::pen::BnPen;
using aidl::vendor::lineage::accessories::Accessories;
using aidl::vendor::lineage::accessories::LenovoPen;

class PenExtension final : public BnPen {
  public:
    explicit PenExtension(std::shared_ptr<LenovoPen> pen) : mPen(std::move(pen)) {}

    ndk::ScopedAStatus update(const std::string& address, const std::string& name, int32_t level,
                              bool connect) override {
        if (AIBinder_getCallingUid() != AID_SYSTEM) {
            return ndk::ScopedAStatus::fromExceptionCode(EX_SECURITY);
        }
        if ((connect && address.empty()) || level < -1 || level > 100) {
            return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
        }
        mPen->update(address, name, level, connect);
        return ndk::ScopedAStatus::ok();
    }

  private:
    std::shared_ptr<LenovoPen> mPen;
};

class LenovoAccessories final : public Accessories {
  public:
    explicit LenovoAccessories(const std::shared_ptr<LenovoPen>& pen) { addAccessory(pen); }
};

int main() {
    ABinderProcess_setThreadPoolMaxThreadCount(0);
    auto pen = ndk::SharedRefBase::make<LenovoPen>();
    auto service = ndk::SharedRefBase::make<LenovoAccessories>(pen);
    auto extension = ndk::SharedRefBase::make<PenExtension>(pen);
    auto binder = service->asBinder();
    CHECK_EQ(AIBinder_setExtension(binder.get(), extension->asBinder().get()), STATUS_OK);
    const auto instance = std::string(Accessories::descriptor) + "/default";
    CHECK_EQ(AServiceManager_addService(binder.get(), instance.c_str()), STATUS_OK);
    ABinderProcess_joinThreadPool();
    return EXIT_FAILURE;
}
