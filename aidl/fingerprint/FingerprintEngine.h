// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "GoodixHal.h"
#include "LockoutTracker.h"

#include <aidl/android/hardware/biometrics/fingerprint/ISessionCallback.h>

#include <memory>
#include <mutex>

namespace aidl::android::hardware::biometrics::fingerprint {

namespace keymaster = aidl::android::hardware::keymaster;

class FingerprintEngine {
  public:
    FingerprintEngine();
    ~FingerprintEngine();

    void setSessionCallback(std::shared_ptr<ISessionCallback> callback);
    void setActiveGroup(int32_t userId);
    void cancel();

    void generateChallengeImpl(ISessionCallback* cb);
    void revokeChallengeImpl(ISessionCallback* cb, int64_t challenge);
    void enrollImpl(ISessionCallback* cb, const keymaster::HardwareAuthToken& hat);
    void authenticateImpl(ISessionCallback* cb, int64_t operationId);
    void detectInteractionImpl(ISessionCallback* cb);
    void enumerateEnrollmentsImpl(ISessionCallback* cb);
    void removeEnrollmentsImpl(ISessionCallback* cb, const std::vector<int32_t>& ids);
    void getAuthenticatorIdImpl(ISessionCallback* cb);
    void invalidateAuthenticatorIdImpl(ISessionCallback* cb);
    void resetLockoutImpl(ISessionCallback* cb, const keymaster::HardwareAuthToken& hat);
    void onPointerDownImpl(int32_t, int32_t, int32_t, float, float);
    void onPointerUpImpl(int32_t);
    void onUiReadyImpl();

  private:
    static fingerprint_device* openHal();
    static void notify(const fingerprint_msg* message);
    static void alarmCleared();
    void notifyInternal(const fingerprint_msg& message);
    void notifyLockout(LockoutMode mode);

    std::mutex mCallbackMutex;
    std::shared_ptr<ISessionCallback> mCallback;
    fingerprint_device* mDevice = nullptr;
    bool mDetectingInteraction = false;
    LockoutTracker mLockout;
};

}  // namespace aidl::android::hardware::biometrics::fingerprint
