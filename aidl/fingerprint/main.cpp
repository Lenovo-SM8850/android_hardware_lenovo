// SPDX-License-Identifier: Apache-2.0

#include "FingerprintEngine.h"
#include "Session.h"
#include "thread/WorkerThread.h"

#include <aidl/android/hardware/biometrics/fingerprint/BnFingerprint.h>
#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

namespace aidl::android::hardware::biometrics::fingerprint {

class Fingerprint final : public BnFingerprint {
  public:
    ndk::ScopedAStatus getSensorProps(std::vector<SensorProps>* out) override {
        SensorProps props;
        props.commonProps.sensorId = 1;
        props.commonProps.sensorStrength = common::SensorStrength::STRONG;
        props.commonProps.maxEnrollmentsPerUser = 5;
        props.commonProps.componentInfo = {
            {"fingerprintSensor", "vendor/model/revision", "1.01", "00000001", ""},
            {"matchingAlgorithm", "", "", "", "vendor/version/revision"},
        };
        props.sensorType = FingerprintSensorType::POWER_BUTTON;
        props.sensorLocations.emplace_back();
        props.supportsNavigationGestures = true;
        *out = {std::move(props)};
        return ndk::ScopedAStatus::ok();
    }

    ndk::ScopedAStatus createSession(int32_t sensorId, int32_t userId,
                                     const std::shared_ptr<ISessionCallback>& callback,
                                     std::shared_ptr<ISession>* out) override {
        mSession = ndk::SharedRefBase::make<Session>(sensorId, userId, callback, &mEngine, &mWorker);
        *out = mSession;
        return ndk::ScopedAStatus::ok();
    }

  private:
    FingerprintEngine mEngine;
    WorkerThread mWorker{5};
    std::shared_ptr<Session> mSession;
};

}  // namespace aidl::android::hardware::biometrics::fingerprint

int main() {
    using aidl::android::hardware::biometrics::fingerprint::Fingerprint;
    LOG(INFO) << "Fingerprint HAL started";
    ABinderProcess_setThreadPoolMaxThreadCount(0);
    auto service = ndk::SharedRefBase::make<Fingerprint>();
    const std::string instance = std::string(Fingerprint::descriptor) + "/default";
    const binder_status_t status = AServiceManager_addService(service->asBinder().get(), instance.c_str());
    CHECK_EQ(status, STATUS_OK);
    ABinderProcess_joinThreadPool();
    return 1;
}
