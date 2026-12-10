// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <chrono>

namespace aidl::android::hardware::biometrics::fingerprint {

enum class LockoutMode { None, Timed, Permanent };

class LockoutState {
  public:
    using Time = std::chrono::milliseconds;
    using Clock = Time (*)();
    static constexpr Time kDuration{30000};

    explicit LockoutState(Clock clock) : mClock(clock) {}

    LockoutMode mode() const {
        if (mFailures >= 20) return LockoutMode::Permanent;
        if (mDeadline != Time::zero() && !mExpired && mClock() < mDeadline) {
            return LockoutMode::Timed;
        }
        return LockoutMode::None;
    }

    LockoutMode recordFailure() {
        if (mFailures < 20) ++mFailures;
        if (isTimedThreshold()) {
            mExpired = false;
            mDeadline = mClock() + kDuration;
        }
        return mode();
    }

    bool expire() {
        if (mExpired || mDeadline == Time::zero() || mClock() < mDeadline) return false;
        mExpired = true;
        mDeadline = Time::zero();
        return true;
    }

    void reset() {
        mFailures = 0;
        mExpired = true;
        mDeadline = Time::zero();
    }

  private:
    bool isTimedThreshold() const {
        return mFailures > 0 && mFailures < 20 && mFailures % 5 == 0;
    }

    Clock mClock;
    Time mDeadline{};
    int mFailures = 0;
    bool mExpired = true;
};

}  // namespace aidl::android::hardware::biometrics::fingerprint
