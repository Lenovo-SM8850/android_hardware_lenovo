// SPDX-License-Identifier: Apache-2.0

#include "FingerprintEngine.h"

#include "GoodixConversions.h"

#include <aidl/android/hardware/biometrics/fingerprint/AcquiredInfo.h>
#include <aidl/android/hardware/biometrics/fingerprint/Error.h>
#include <android-base/logging.h>
#include <cutils/properties.h>
#include <hardware/hardware.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <optional>
#include <thread>

namespace aidl::android::hardware::biometrics::fingerprint {
namespace {

std::mutex gEngineMutex;
FingerprintEngine* gEngine = nullptr;

static_assert(static_cast<int>(Error::VENDOR) == 7);
static_assert(static_cast<int>(Error::UNABLE_TO_PROCESS) == 2);
static_assert(static_cast<int>(AcquiredInfo::VENDOR) == 7);
static_assert(static_cast<int>(AcquiredInfo::INSUFFICIENT) == 3);

std::optional<hw_auth_token_t> encodeAidlHat(const keymaster::HardwareAuthToken& hat) {
    return encodeHat({hat.challenge, hat.userId, hat.authenticatorId,
                      static_cast<int32_t>(hat.authenticatorType), hat.timestamp.milliSeconds},
                     hat.mac);
}

keymaster::HardwareAuthToken decodeAidlHat(const hw_auth_token_t& token) {
    const auto fields = decodeHat(token);
    keymaster::HardwareAuthToken hat;
    hat.challenge = fields.challenge;
    hat.userId = fields.userId;
    hat.authenticatorId = fields.authenticatorId;
    hat.authenticatorType = static_cast<keymaster::HardwareAuthenticatorType>(fields.authenticatorType);
    hat.timestamp.milliSeconds = fields.timestamp;
    hat.mac.assign(token.mac.begin(), token.mac.end());
    return hat;
}

bool callbackOk(ndk::ScopedAStatus status, const char* name) {
    if (status.isOk()) return true;
    LOG(ERROR) << "failed to invoke fingerprint " << name << " callback";
    return false;
}

}  // namespace

FingerprintEngine::FingerprintEngine() : mLockout(alarmCleared) {
    {
        std::lock_guard lock(gEngineMutex);
        gEngine = this;
    }
    mDevice = openHal();
}

FingerprintEngine::~FingerprintEngine() {
    {
        std::lock_guard lock(gEngineMutex);
        gEngine = nullptr;
    }
    if (mDevice) {
        const int error = mDevice->close(reinterpret_cast<hw_device_t*>(mDevice));
        if (error != 0) LOG(ERROR) << "Can't close fingerprint module, error: " << error;
    }
}

fingerprint_device* FingerprintEngine::openHal() {
    LOG(INFO) << "Opening fingerprint hal library...";
    property_set("persist.vendor.fingerprint", "none");
    for (const char* id : {"gf_fingerprint", "fingerprint"}) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        const hw_module_t* module = nullptr;
        const int lookup = hw_get_module(id, &module);
        if (lookup != 0) {
            LOG(ERROR) << "Can't open HAL module: " << id << ", error: " << lookup;
            continue;
        }
        if (!module || !module->methods || !module->methods->open) {
            LOG(ERROR) << "No valid fingerprint module";
            continue;
        }
        hw_device_t* device = nullptr;
        const int opened = module->methods->open(module, nullptr, &device);
        if (opened != 0) LOG(ERROR) << "Can't open fingerprint methods, error: " << opened;
        if (!device) continue;
        if (opened == 0 && property_get_bool("persist.vendor.debug.fp.support", false)) {
            LOG(ERROR) << "fingerprint open hal the varient_key is " << id;
        }
        auto* goodix = reinterpret_cast<fingerprint_device*>(device);
        const int registered = goodix->setNotify(goodix, notify);
        if (registered == 0) {
            LOG(ERROR) << "fingerprint HAL successfully initialized,cur sensor " << id;
            property_set("persist.vendor.fingerprint", "goodix");
            return goodix;
        }
        LOG(ERROR) << "Can't register fingerprint module callback, error" << registered;
    }
    LOG(ERROR) << "fingerprint HAL can't initialized";
    return nullptr;
}

void FingerprintEngine::setSessionCallback(std::shared_ptr<ISessionCallback> callback) {
    LOG(ERROR) << (callback ? "set session callback" : "set session callback to null");
    std::lock_guard lock(mCallbackMutex);
    mCallback = std::move(callback);
}

void FingerprintEngine::setActiveGroup(int32_t userId) {
    LOG(ERROR) << "setActiveGroup: " << userId;
    if (!mDevice) {
        LOG(ERROR) << "setActiveGroup: device unavailable";
        return;
    }
    std::array<char, 256> path{};
    std::snprintf(path.data(), path.size(), "/data/vendor_de/%d/fpdata", userId);
    mDevice->setActiveGroup(mDevice, static_cast<uint32_t>(userId), path.data());
}

void FingerprintEngine::cancel() {
    if (mDevice) mDevice->cancel(mDevice);
}

void FingerprintEngine::generateChallengeImpl(ISessionCallback* cb) {
    LOG(ERROR) << "generateChallengeImpl";
    if (mDevice) mDevice->preEnroll(mDevice);
    else cb->onError(Error::HW_UNAVAILABLE, 0);
}

void FingerprintEngine::revokeChallengeImpl(ISessionCallback* cb, int64_t challenge) {
    LOG(ERROR) << "revokeChallengeImpl";
    if (mDevice) mDevice->postEnroll(mDevice, static_cast<uint64_t>(challenge));
    else cb->onError(Error::HW_UNAVAILABLE, 0);
}

void FingerprintEngine::enrollImpl(ISessionCallback* cb, const keymaster::HardwareAuthToken& hat) {
    LOG(ERROR) << "enrollImpl";
    const auto token = encodeAidlHat(hat);
    if (!token) {
        cb->onError(Error::UNABLE_TO_PROCESS, 0);
    } else if (!mDevice) {
        cb->onError(Error::HW_UNAVAILABLE, 0);
    } else {
        mDevice->enroll(mDevice, &*token);
    }
}

void FingerprintEngine::authenticateImpl(ISessionCallback* cb, int64_t operationId) {
    LOG(ERROR) << "authenticateImpl";
    {
        std::lock_guard lock(mCallbackMutex);
        mDetectingInteraction = false;
        const auto mode = mLockout.mode();
        if (mode != LockoutMode::None) {
            notifyLockout(mode);
            return;
        }
    }
    if (mDevice) mDevice->authenticate(mDevice, static_cast<uint64_t>(operationId));
    else cb->onError(Error::HW_UNAVAILABLE, 0);
}

void FingerprintEngine::detectInteractionImpl(ISessionCallback* cb) {
    LOG(ERROR) << "detectInteractionImpl";
    {
        std::lock_guard lock(mCallbackMutex);
        mDetectingInteraction = true;
    }
    if (mDevice) mDevice->detectInteraction(mDevice);
    else cb->onError(Error::HW_UNAVAILABLE, 0);
}

void FingerprintEngine::enumerateEnrollmentsImpl(ISessionCallback* cb) {
    LOG(ERROR) << "enumerateEnrollmentsImpl";
    if (mDevice) mDevice->enumerate(mDevice);
    else cb->onError(Error::HW_UNAVAILABLE, 0);
}

void FingerprintEngine::removeEnrollmentsImpl(ISessionCallback* cb, const std::vector<int32_t>& ids) {
    LOG(ERROR) << "removeEnrollmentsImpl";
    if (!mDevice) {
        cb->onError(Error::HW_UNAVAILABLE, 0);
        return;
    }
    std::vector<uint32_t> pending(ids.begin(), ids.end());
    uint32_t* data = pending.empty() ? nullptr : pending.data();
    mDevice->remove(mDevice, data, static_cast<uint32_t>(pending.size()));
}

void FingerprintEngine::getAuthenticatorIdImpl(ISessionCallback* cb) {
    LOG(ERROR) << "getAuthenticatorIdImpl";
    if (mDevice) mDevice->getAuthenticatorId(mDevice);
    else cb->onError(Error::HW_UNAVAILABLE, 0);
}

void FingerprintEngine::invalidateAuthenticatorIdImpl(ISessionCallback* cb) {
    LOG(ERROR) << "invalidateAuthenticatorIdImpl";
    if (mDevice) mDevice->invalidateAuthenticatorId(mDevice, 0);
    else cb->onError(Error::HW_UNAVAILABLE, 0);
}

void FingerprintEngine::resetLockoutImpl(ISessionCallback* cb, const keymaster::HardwareAuthToken& hat) {
    LOG(ERROR) << "resetLockoutImpl";
    const auto token = encodeAidlHat(hat);
    if (!token) {
        cb->onError(Error::UNABLE_TO_PROCESS, 0);
    } else if (!mDevice) {
        cb->onError(Error::HW_UNAVAILABLE, 0);
    } else if (mDevice->resetLockout(mDevice, &*token) < 0) {
        cb->onError(Error::UNABLE_TO_PROCESS, 0);
    } else {
        std::lock_guard lock(mCallbackMutex);
        mLockout.reset();
        notifyLockout(LockoutMode::None);
    }
}

void FingerprintEngine::onPointerDownImpl(int32_t, int32_t, int32_t, float, float) {
    LOG(ERROR) << "onPointerDownImpl";
}

void FingerprintEngine::onPointerUpImpl(int32_t) {
    LOG(ERROR) << "onPointerUpImpl";
}

void FingerprintEngine::onUiReadyImpl() {
    LOG(ERROR) << "onUiReadyImpl";
}

void FingerprintEngine::notify(const fingerprint_msg* message) {
    std::lock_guard lock(gEngineMutex);
    if (gEngine && message) gEngine->notifyInternal(*message);
}

void FingerprintEngine::notifyInternal(const fingerprint_msg& message) {
    std::lock_guard lock(mCallbackMutex);
    if (!mCallback) return;

    const auto& payload = message.payload;
    auto& cb = *mCallback;
    switch (message.type) {
        case GoodixEvent::Error: {
            const auto code = mapError(payload.code);
            callbackOk(cb.onError(static_cast<Error>(code.aidl), code.vendor), "onError");
            break;
        }
        case GoodixEvent::Acquired: {
            const auto code = mapAcquired(payload.code);
            callbackOk(cb.onAcquired(static_cast<AcquiredInfo>(code.aidl), code.vendor), "onAcquired");
            break;
        }
        case GoodixEvent::Enrolled:
            callbackOk(cb.onEnrollmentProgress(payload.enrollment.id, payload.enrollment.remaining),
                       "onEnrollResult");
            break;
        case GoodixEvent::Removed:
            callbackOk(cb.onEnrollmentsRemoved(enrollmentIds(payload.ids)), "onEnrollmentsRemoved");
            break;
        case GoodixEvent::Authenticated:
            if (mDetectingInteraction) {
                cb.onInteractionDetected();
            } else if (payload.authentication.id != 0) {
                callbackOk(cb.onAuthenticationSucceeded(payload.authentication.id,
                                                         decodeAidlHat(payload.authentication.hat)),
                           "onAuthenticationSucceeded");
                mLockout.reset();
                notifyLockout(LockoutMode::None);
            } else {
                callbackOk(cb.onAuthenticationFailed(), "onAuthenticationFailed");
                const auto mode = mLockout.recordFailure();
                if (mode != LockoutMode::None) {
                    notifyLockout(mode);
                    LOG(ERROR) << "fingerprint engine need cancel";
                }
            }
            break;
        case GoodixEvent::Enumerated:
            callbackOk(cb.onEnrollmentsEnumerated(enrollmentIds(payload.ids)),
                       "onEnrollmentsEnumerated");
            break;
        case GoodixEvent::ChallengeGenerated:
            callbackOk(cb.onChallengeGenerated(payload.value), "onChallengeGenerated");
            break;
        case GoodixEvent::ChallengeRevoked:
            callbackOk(cb.onChallengeRevoked(payload.value), "onChallengeRevoked");
            break;
        case GoodixEvent::AuthenticatorIdRetrieved:
            callbackOk(cb.onAuthenticatorIdRetrieved(payload.value), "onAuthenticatorIdRetrieved");
            break;
        case GoodixEvent::AuthenticatorIdInvalidated:
            callbackOk(cb.onAuthenticatorIdInvalidated(payload.value),
                       "onAuthenticatorIdInvalidated");
            break;
    }
}

void FingerprintEngine::alarmCleared() {
    std::lock_guard engineLock(gEngineMutex);
    if (!gEngine) return;
    std::lock_guard callbackLock(gEngine->mCallbackMutex);
    gEngine->notifyLockout(LockoutMode::None);
}

void FingerprintEngine::notifyLockout(LockoutMode mode) {
    if (!mCallback) return;
    switch (mode) {
        case LockoutMode::None:
            LOG(ERROR) << "onLockoutCleared()";
            mCallback->onLockoutCleared();
            break;
        case LockoutMode::Timed:
            LOG(ERROR) << "onLockoutTimed(" << LockoutState::kDuration.count() << ")";
            mCallback->onLockoutTimed(LockoutState::kDuration.count());
            break;
        case LockoutMode::Permanent:
            LOG(ERROR) << "onLockoutPermanent()";
            mCallback->onLockoutPermanent();
            break;
    }
}

}  // namespace aidl::android::hardware::biometrics::fingerprint
