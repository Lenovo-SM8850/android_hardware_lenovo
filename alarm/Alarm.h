// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <aidl/vendor/qti/hardware/alarm/BnAlarm.h>

namespace aidl::vendor::qti::hardware::alarm {

class Alarm : public BnAlarm {
public:
    ~Alarm() override;

    ndk::ScopedAStatus cancelAlarm(int32_t* result) override;
    ndk::ScopedAStatus getAlarm(int64_t* result) override;
    ndk::ScopedAStatus getRtcTime(int64_t* result) override;
    ndk::ScopedAStatus setAlarm(int64_t time, int32_t* result) override;
};

static_assert(sizeof(IAlarm) == 0x20 && alignof(IAlarm) == 8);
static_assert(sizeof(BnAlarm) == 0x50 && alignof(BnAlarm) == 8);
static_assert(sizeof(Alarm) == 0x50 && alignof(Alarm) == 8);

}  // namespace aidl::vendor::qti::hardware::alarm
