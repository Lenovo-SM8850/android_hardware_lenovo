/*
 * Copyright (C) 2020 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "Session.h"

#include "FingerprintEngine.h"

#include <android-base/logging.h>

#include "util/CancellationSignal.h"

namespace aidl::android::hardware::biometrics::fingerprint {

Session::Session(int sensorId, int userId, std::shared_ptr<ISessionCallback> cb,
                 FingerprintEngine* engine, WorkerThread* worker)
    : mSensorId(sensorId),
      mUserId(userId),
      mCb(std::move(cb)),
      mEngine(engine),
      mWorker(worker),
      mScheduledState(SessionState::IDLING),
      mCurrentState(SessionState::IDLING) {
    CHECK_GE(mSensorId, 0);
    CHECK_GE(mUserId, 0);
    CHECK(mEngine);
    CHECK(mWorker);
    CHECK(mCb);

    mEngine->setSessionCallback(mCb);
    mEngine->setActiveGroup(mUserId);
}

void Session::scheduleState(SessionState state) {
    mScheduledState = state;
}

void Session::enterState(SessionState state) {
    mCurrentState = state;
    mScheduledState = SessionState::IDLING;
}

void Session::enterIdling() {
    if (mCurrentState != SessionState::CLOSED) {
        mCurrentState = SessionState::IDLING;
    }
}

ndk::ScopedAStatus Session::generateChallenge() {
    LOG(INFO) << "generateChallenge";
    scheduleState(SessionState::GENERATING_CHALLENGE);

    mWorker->schedule(Callable::from([session = ref<Session>()] {
        session->enterState(SessionState::GENERATING_CHALLENGE);
        session->mEngine->generateChallengeImpl(session->mCb.get());
        session->enterIdling();
    }));

    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::revokeChallenge(int64_t challenge) {
    LOG(INFO) << "revokeChallenge";
    scheduleState(SessionState::REVOKING_CHALLENGE);

    mWorker->schedule(Callable::from([session = ref<Session>(), challenge] {
        session->enterState(SessionState::REVOKING_CHALLENGE);
        session->mEngine->revokeChallengeImpl(session->mCb.get(), challenge);
        session->enterIdling();
    }));

    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::enroll(const keymaster::HardwareAuthToken& hat,
                                   std::shared_ptr<common::ICancellationSignal>* out) {
    LOG(INFO) << "enroll";
    scheduleState(SessionState::ENROLLING);

    std::promise<void> cancellationPromise;
    auto cancFuture = cancellationPromise.get_future();

    mWorker->schedule(Callable::from([session = ref<Session>(), hat, cancFuture = std::move(cancFuture)] {
        session->enterState(SessionState::ENROLLING);
        if (shouldCancel(cancFuture)) {
            session->mCb->onError(Error::CANCELED, 0 /* vendorCode */);
        } else {
            session->mEngine->enrollImpl(session->mCb.get(), hat);
        }
        session->enterIdling();
    }));

    *out = SharedRefBase::make<CancellationSignal>(std::move(cancellationPromise), mEngine);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::authenticate(int64_t operationId,
                                         std::shared_ptr<common::ICancellationSignal>* out) {
    LOG(INFO) << "authenticate";
    scheduleState(SessionState::AUTHENTICATING);

    std::promise<void> cancPromise;
    auto cancFuture = cancPromise.get_future();

    mWorker->schedule(Callable::from([session = ref<Session>(), operationId, cancFuture = std::move(cancFuture)] {
        session->enterState(SessionState::AUTHENTICATING);
        if (shouldCancel(cancFuture)) {
            session->mCb->onError(Error::CANCELED, 0 /* vendorCode */);
        } else {
            session->mEngine->authenticateImpl(session->mCb.get(), operationId);
        }
        session->enterIdling();
    }));

    *out = SharedRefBase::make<CancellationSignal>(std::move(cancPromise), mEngine);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::detectInteraction(std::shared_ptr<common::ICancellationSignal>* out) {
    LOG(INFO) << "detectInteraction";
    scheduleState(SessionState::DETECTING_INTERACTION);

    std::promise<void> cancellationPromise;
    auto cancFuture = cancellationPromise.get_future();

    mWorker->schedule(Callable::from([session = ref<Session>(), cancFuture = std::move(cancFuture)] {
        session->enterState(SessionState::DETECTING_INTERACTION);
        if (shouldCancel(cancFuture)) {
            session->mCb->onError(Error::CANCELED, 0 /* vendorCode */);
        } else {
            session->mEngine->detectInteractionImpl(session->mCb.get());
        }
        session->enterIdling();
    }));

    *out = SharedRefBase::make<CancellationSignal>(std::move(cancellationPromise), mEngine);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::enumerateEnrollments() {
    LOG(INFO) << "enumerateEnrollments";
    scheduleState(SessionState::ENUMERATING_ENROLLMENTS);

    mWorker->schedule(Callable::from([session = ref<Session>()] {
        session->enterState(SessionState::ENUMERATING_ENROLLMENTS);
        session->mEngine->enumerateEnrollmentsImpl(session->mCb.get());
        session->enterIdling();
    }));

    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::removeEnrollments(const std::vector<int32_t>& enrollmentIds) {
    LOG(INFO) << "removeEnrollments, size:" << enrollmentIds.size();
    scheduleState(SessionState::REMOVING_ENROLLMENTS);

    mWorker->schedule(Callable::from([session = ref<Session>(), enrollmentIds] {
        session->enterState(SessionState::REMOVING_ENROLLMENTS);
        session->mEngine->removeEnrollmentsImpl(session->mCb.get(), enrollmentIds);
        session->enterIdling();
    }));

    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::getAuthenticatorId() {
    LOG(INFO) << "getAuthenticatorId";
    scheduleState(SessionState::GETTING_AUTHENTICATOR_ID);

    mWorker->schedule(Callable::from([session = ref<Session>()] {
        session->enterState(SessionState::GETTING_AUTHENTICATOR_ID);
        session->mEngine->getAuthenticatorIdImpl(session->mCb.get());
        session->enterIdling();
    }));

    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::invalidateAuthenticatorId() {
    LOG(INFO) << "invalidateAuthenticatorId";
    scheduleState(SessionState::INVALIDATING_AUTHENTICATOR_ID);

    mWorker->schedule(Callable::from([session = ref<Session>()] {
        session->enterState(SessionState::INVALIDATING_AUTHENTICATOR_ID);
        session->mEngine->invalidateAuthenticatorIdImpl(session->mCb.get());
        session->enterIdling();
    }));

    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::resetLockout(const keymaster::HardwareAuthToken& hat) {
    LOG(INFO) << "resetLockout";
    scheduleState(SessionState::RESETTING_LOCKOUT);

    mWorker->schedule(Callable::from([session = ref<Session>(), hat] {
        session->enterState(SessionState::RESETTING_LOCKOUT);
        session->mEngine->resetLockoutImpl(session->mCb.get(), hat);
        session->enterIdling();
    }));

    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::close() {
    LOG(INFO) << "close";
    mCurrentState = SessionState::CLOSED;
    mEngine->setSessionCallback(nullptr);
    mCb->onSessionClosed();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::onPointerDown(int32_t pointerId, int32_t x, int32_t y, float minor,
                                          float major) {
    LOG(INFO) << "onPointerDown";
    mWorker->schedule(Callable::from([session = ref<Session>(), pointerId, x, y, minor, major] {
        session->mEngine->onPointerDownImpl(pointerId, x, y, minor, major);
        session->enterIdling();
    }));
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::onPointerUp(int32_t pointerId) {
    LOG(INFO) << "onPointerUp";
    mWorker->schedule(Callable::from([session = ref<Session>(), pointerId] {
        session->mEngine->onPointerUpImpl(pointerId);
        session->enterIdling();
    }));
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::onUiReady() {
    LOG(INFO) << "onUiReady";
    mWorker->schedule(Callable::from([session = ref<Session>()] {
        session->mEngine->onUiReadyImpl();
        session->enterIdling();
    }));
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::authenticateWithContext(
        int64_t operationId, const common::OperationContext& /*context*/,
        std::shared_ptr<common::ICancellationSignal>* out) {
    return authenticate(operationId, out);
}

ndk::ScopedAStatus Session::enrollWithContext(const keymaster::HardwareAuthToken& hat,
                                              const common::OperationContext& /*context*/,
                                              std::shared_ptr<common::ICancellationSignal>* out) {
    return enroll(hat, out);
}

ndk::ScopedAStatus Session::detectInteractionWithContext(
        const common::OperationContext& /*context*/,
        std::shared_ptr<common::ICancellationSignal>* out) {
    return detectInteraction(out);
}

ndk::ScopedAStatus Session::onPointerDownWithContext(const PointerContext& context) {
    return onPointerDown(context.pointerId, context.x, context.y, context.minor, context.major);
}

ndk::ScopedAStatus Session::onPointerUpWithContext(const PointerContext& context) {
    return onPointerUp(context.pointerId);
}

ndk::ScopedAStatus Session::onContextChanged(const common::OperationContext& /*context*/) {
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::onPointerCancelWithContext(const PointerContext& /*context*/) {
    LOG(INFO) << "onPointerCancelWithContext";
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Session::setIgnoreDisplayTouches(bool shouldIgnore) {
    LOG(INFO) << "setIgnoreDisplayTouches: " << shouldIgnore;
    return ndk::ScopedAStatus::ok();
}

}  // namespace aidl::android::hardware::biometrics::fingerprint
