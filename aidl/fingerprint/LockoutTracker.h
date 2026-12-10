// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "LockoutState.h"

#include <mutex>
#include <optional>
#include <signal.h>
#include <time.h>

namespace aidl::android::hardware::biometrics::fingerprint {

class LockoutTracker {
  public:
    explicit LockoutTracker(void (*onAlarmClear)());
    ~LockoutTracker();

    LockoutMode mode();
    LockoutMode recordFailure();
    void reset();

  private:
    static void alarmExpired(sigval);
    void armAlarm();
    void deleteAlarm();

    std::mutex mMutex;
    LockoutState mState;
    std::optional<timer_t> mAlarm;
    void (*mOnAlarmClear)();
};

}  // namespace aidl::android::hardware::biometrics::fingerprint
