// SPDX-License-Identifier: Apache-2.0

#include "LockoutTracker.h"

#include <android-base/logging.h>
#include <chrono>
#include <mutex>

namespace aidl::android::hardware::biometrics::fingerprint {
namespace {

std::mutex gAlarmMutex;
LockoutTracker* gAlarmOwner = nullptr;

LockoutState::Time bootTime() {
    timespec now{};
    if (clock_gettime(CLOCK_BOOTTIME, &now) != 0) return {};
    return std::chrono::duration_cast<LockoutState::Time>(std::chrono::seconds(now.tv_sec) +
                                                        std::chrono::nanoseconds(now.tv_nsec));
}

}  // namespace

LockoutTracker::LockoutTracker(void (*onAlarmClear)())
    : mState(bootTime), mOnAlarmClear(onAlarmClear) {
    std::lock_guard lock(gAlarmMutex);
    gAlarmOwner = this;
}

LockoutTracker::~LockoutTracker() {
    std::lock_guard lock(gAlarmMutex);
    gAlarmOwner = nullptr;
    deleteAlarm();
}

LockoutMode LockoutTracker::mode() {
    std::lock_guard lock(mMutex);
    return mState.mode();
}

LockoutMode LockoutTracker::recordFailure() {
    std::lock_guard lock(mMutex);
    const bool wasTimed = mState.mode() == LockoutMode::Timed;
    const auto mode = mState.recordFailure();
    if (mode == LockoutMode::Timed && !wasTimed) armAlarm();
    return mode;
}

void LockoutTracker::reset() {
    std::lock_guard lock(mMutex);
    mState.reset();
    deleteAlarm();
}

void LockoutTracker::armAlarm() {
    if (!mAlarm) {
        sigevent event{};
        event.sigev_notify = SIGEV_THREAD;
        event.sigev_notify_function = alarmExpired;
        timer_t timer{};
        if (timer_create(CLOCK_BOOTTIME_ALARM, &event, &timer) != 0) {
            LOG(ERROR) << "timer_create failed";
            return;
        }
        mAlarm = timer;
    }

    itimerspec timeout{};
    timeout.it_value.tv_sec =
            std::chrono::duration_cast<std::chrono::seconds>(LockoutState::kDuration).count();
    if (timer_settime(*mAlarm, 0, &timeout, nullptr) != 0) {
        LOG(ERROR) << "timer_settime failed";
        deleteAlarm();
    }
}

void LockoutTracker::deleteAlarm() {
    if (mAlarm) {
        if (timer_delete(*mAlarm) != 0) LOG(ERROR) << "timer_delete failed";
        mAlarm.reset();
    }
}

void LockoutTracker::alarmExpired(sigval) {
    std::lock_guard ownerLock(gAlarmMutex);
    auto* owner = gAlarmOwner;
    if (!owner) return;

    {
        std::lock_guard lock(owner->mMutex);
        if (!owner->mState.expire()) return;
        owner->deleteAlarm();
    }
    owner->mOnAlarmClear();
}

}  // namespace aidl::android::hardware::biometrics::fingerprint
