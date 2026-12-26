/*
 * Copyright (c) 2018-2021, The Linux Foundation. All rights reserved.
 *
 * Not a contribution.
 */

/*
 * Copyright 2018 The Android Open Source Project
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

/*
 * Changes from Qualcomm Technologies, Inc. are provided under the following license:
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 *
 * Source: https://github.com/LineageOS/android_vendor_qcom_opensource_vibrator
 * Revision: 353294439bf669b057c08c5fec22f743ba80678a (lineage-24.0)
 * Original path: aidl/VibratorOL/Vibrator.cpp
 */

#define LOG_TAG "android.hardware.vibrator-service.lenovo"

#include <algorithm>
#include <android-base/properties.h>
#include <chrono>
#include <cmath>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/input.h>
#include <log/log.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <mutex>
#include <string>
#include <sys/ioctl.h>
#include <unistd.h>
#include <thread>
#include <utility>

#include "Vibrator.h"

namespace aidl {
namespace android {
namespace hardware {
namespace vibrator {

#define NAME_BUF_SIZE           32

#define test_bit(bit, array)    ((array)[(bit)/8] & (1<<((bit)%8)))

// Composition limits, the QTI values.
static constexpr int32_t kCompositionSizeMax = 256;
static constexpr int32_t kCompositionDelayMaxMs = 1000;

// Timing constants, milliseconds.
// Upload to motor start measured on the device (9-15 ms).
static constexpr int32_t kStartLatencyMs = 12;
// A constant effect this long makes the camera actuator park its lens first: the kernel
// holds the motor start for this settle time while the actuator rails are off.
static constexpr int32_t kVcmParkingMinMs = 200;
static constexpr int32_t kVcmSettleMs = 100;
// Settle time after a unit before the stop is written, initial value.
static constexpr int32_t kBrakeMs = 5;
// Silence between the two clicks of DOUBLE_CLICK, initial value.
static constexpr int32_t kDoubleClickGapMs = 70;
// FF replay.length is a 16-bit field: a longer constant effect is played in chunks.
static constexpr int32_t kConstantChunkMs = 60000;
static constexpr int32_t kConstantChunkMaxMs = 65000;
// Overlap of a chunk with the next one so the re-arm leaves no stop in between
// (kConstantChunkMs + kRearmOverlapMs stays below 65535).
static constexpr int32_t kRearmOverlapMs = 500;
// The stop is written again after this much idle time (it must exceed the start latency).
static constexpr int32_t kStopConfirmMs = 40;
// Granularity of a gain ramp, initial value.
static constexpr int32_t kRampStepMs = 5;
// Gain floor of a composed pulse: scale 0 plays at this fraction of the full gain, initial value.
static constexpr float kMinPulseScale = 0.35f;

// Gain is the driver's 16-bit FF_GAIN range.
static constexpr uint16_t kGainMax = 0x7fff;
static constexpr uint16_t kGainMin = 0x3fff;
static constexpr uint16_t kGainLight = 0x3fff;
static constexpr uint16_t kGainMedium = 0x5fff;
static constexpr uint16_t kGainStrong = 0x7fff;

// Unit wave markers; 1, 2, 3 and 5 are RAM waveform ids of the driver.
static constexpr uint8_t kWaveNone = 0;
static constexpr uint8_t kWaveConstant = 0xff;

// Length of a RAM waveform, ceil(samples / 24) with the sample counts of the driver RAM.
static int32_t waveMs(uint8_t wave) {
    switch (wave) {
    case 1: return (380 + 23) / 24;
    case 2: return (273 + 23) / 24;
    case 3: return (247 + 23) / 24;
    case 5: return (359 + 23) / 24;
    default: return 0;
    }
}

// One stretch of a ramp primitive: gain goes from base * a to base * b over lengthMs.
struct PrimitiveStep {
    int32_t lengthMs;
    float a;
    float b;
};

// A composition primitive is one unit: silence, a RAM wave, or a ramp of the constant effect.
struct PrimitiveDef {
    CompositePrimitive primitive;
    float base;  // gain fraction at scale 1
    uint8_t wave;
    size_t stepCount;
    PrimitiveStep steps[2];
};

static constexpr PrimitiveDef kPrimitives[] = {
    {CompositePrimitive::NOOP, 0.0f, kWaveNone, 0, {{0, 0.0f, 0.0f}, {0, 0.0f, 0.0f}}},
    {CompositePrimitive::CLICK, 1.0f, 1, 0, {{0, 0.0f, 0.0f}, {0, 0.0f, 0.0f}}},
    {CompositePrimitive::THUD, 1.0f, 3, 0, {{0, 0.0f, 0.0f}, {0, 0.0f, 0.0f}}},
    {CompositePrimitive::SPIN, 1.0f, kWaveConstant, 2, {{60, 0.2f, 1.0f}, {60, 1.0f, 0.2f}}},
    {CompositePrimitive::QUICK_RISE, 1.0f, kWaveConstant, 1, {{100, 0.1f, 1.0f}, {0, 0.0f, 0.0f}}},
    // 199 ms, not longer: the unit must stay below the camera actuator parking threshold.
    {CompositePrimitive::SLOW_RISE, 1.0f, kWaveConstant, 1, {{199, 0.1f, 1.0f}, {0, 0.0f, 0.0f}}},
    {CompositePrimitive::QUICK_FALL, 1.0f, kWaveConstant, 1, {{100, 1.0f, 0.1f}, {0, 0.0f, 0.0f}}},
    {CompositePrimitive::LIGHT_TICK, 1.0f, 2, 0, {{0, 0.0f, 0.0f}, {0, 0.0f, 0.0f}}},
    {CompositePrimitive::LOW_TICK, 0.7f, 3, 0, {{0, 0.0f, 0.0f}, {0, 0.0f, 0.0f}}},
};

// Every ramp unit of the table keeps its motion below the parking threshold, so a composed
// timeline never depends on the state of the camera actuator.
static constexpr bool primitiveMotionBelowParking() {
    for (const PrimitiveDef& d : kPrimitives) {
        if (d.wave != kWaveConstant)
            continue;
        int64_t motion = 0;
        for (size_t i = 0; i < d.stepCount; i++)
            motion += d.steps[i].lengthMs;
        if (d.stepCount == 0 || motion >= kVcmParkingMinMs)
            return false;
    }
    return true;
}
static_assert(primitiveMotionBelowParking(),
              "a ramp primitive must stay below kVcmParkingMinMs");

struct EffectUnit {
    int32_t delayMs;
    uint8_t wave;
};

struct EffectDef {
    Effect effect;
    size_t count;
    EffectUnit units[2];
};

static const EffectDef kEffects[] = {
    {Effect::CLICK, 1, {{0, 1}, {0, 0}}},
    {Effect::DOUBLE_CLICK, 2, {{0, 1}, {kDoubleClickGapMs, 1}}},
    {Effect::TICK, 1, {{0, 2}, {0, 0}}},
    {Effect::THUD, 1, {{0, 3}, {0, 0}}},
    {Effect::POP, 1, {{0, 3}, {0, 0}}},
    {Effect::HEAVY_CLICK, 1, {{0, 5}, {0, 0}}},
};

static const EffectDef* findEffect(Effect effect) {
    for (const EffectDef& d : kEffects) {
        if (d.effect == effect)
            return &d;
    }
    return nullptr;
}

static bool strengthGain(EffectStrength strength, uint16_t* gain) {
    switch (strength) {
    case EffectStrength::LIGHT:
        *gain = kGainLight;
        return true;
    case EffectStrength::MEDIUM:
        *gain = kGainMedium;
        return true;
    case EffectStrength::STRONG:
        *gain = kGainStrong;
        return true;
    default:
        return false;
    }
}

// Amplitude 0..1 maps to the gain range 0x3fff..0x7fff.
static uint16_t amplitudeToGain(float amplitude) {
    const int amp8 = static_cast<int>(255 * amplitude);
    return static_cast<uint16_t>(kGainMin + amp8 * 0x4000 / 255);
}

// Length of a unit: the single source for the worker timeline and the reported time.
static int64_t unitLengthMs(const Vibrator::Unit& u) {
    if (u.wave == kWaveNone)
        return u.delayMs;
    if (u.wave == kWaveConstant) {
        int64_t motion = 0;
        for (const Vibrator::Step& s : u.steps)
            motion += s.lengthMs;
        const int64_t latency =
                kStartLatencyMs + (motion >= kVcmParkingMinMs ? kVcmSettleMs : 0);
        return u.delayMs + latency + motion + kBrakeMs;
    }
    return u.delayMs + kStartLatencyMs + waveMs(u.wave) + kBrakeMs;
}

// Camera suppression: keep the request's timeline and callback, play nothing.
static bool silenceIfCameraActive(Vibrator::Request* r) {
    if (!::android::base::GetBoolProperty("persist.vendor.disable.vibrator", false))
        return false;
    for (Vibrator::Unit& u : r->units) {
        const int64_t len = std::min<int64_t>(unitLengthMs(u), INT32_MAX);
        u = Vibrator::Unit{};
        u.delayMs = static_cast<int32_t>(len);
        u.wave = kWaveNone;
    }
    r->isOn = false;
    return true;
}

// Table gain fraction 0..1 to the driver's gain range.
static uint16_t toGain(float f) {
    return static_cast<uint16_t>(std::lround(std::clamp(f, 0.0f, 1.0f) * kGainMax));
}

// A scale of 0 still plays at the floor gain.
static float mapScale(float scale) {
    return kMinPulseScale + (1.0f - kMinPulseScale) * scale;
}

static const PrimitiveDef* findPrimitive(CompositePrimitive primitive) {
    for (const PrimitiveDef& d : kPrimitives) {
        if (d.primitive == primitive)
            return &d;
    }
    return nullptr;
}

// The unit of one composed element. The primitive must come from the table.
static Vibrator::Unit buildPrimitiveUnit(const PrimitiveDef& d, int32_t delayMs, float scale) {
    const float f = d.base * mapScale(scale);
    Vibrator::Unit u;
    u.delayMs = delayMs;
    u.wave = d.wave;
    if (d.wave == kWaveConstant) {
        for (size_t i = 0; i < d.stepCount; i++) {
            const PrimitiveStep& st = d.steps[i];
            u.steps.push_back(Vibrator::Step{st.lengthMs, toGain(f * st.a), toGain(f * st.b)});
        }
    } else if (d.wave != kWaveNone) {
        u.gain = toGain(f);
    }
    return u;
}

InputFFDevice::InputFFDevice(int fd, int index) : mFd(fd), mIndex(index), mEffectId(-1) {}

InputFFDevice::InputFFDevice(InputFFDevice&& other) noexcept
    : mFd(other.mFd), mIndex(other.mIndex), mEffectId(other.mEffectId) {
    other.mFd = -1;
    other.mEffectId = -1;
}

InputFFDevice::~InputFFDevice() {
    if (mFd < 0)
        return;
    eraseEffect();
    close(mFd);
}

std::vector<InputFFDevice> InputFFDevice::scan(bool* supportEffects) {
    const char *INPUT_DIR = "/dev/input/";
    std::vector<std::pair<int, int>> found;  // event number, fd
    uint8_t ffBitmask[FF_CNT / 8];
    char name[NAME_BUF_SIZE];
    bool effects = true;

    DIR *dp = opendir(INPUT_DIR);
    if (!dp) {
        ALOGE("open %s failed, errno = %d", INPUT_DIR, errno);
        *supportEffects = false;
        return {};
    }

    struct dirent *dir;
    while ((dir = readdir(dp)) != NULL) {
        if (strncmp(dir->d_name, "event", 5) != 0)
            continue;

        char devicename[PATH_MAX];
        snprintf(devicename, PATH_MAX, "%s%s", INPUT_DIR, dir->d_name);
        // Read-only until the name matches: other input devices are never opened for writing.
        int fd = TEMP_FAILURE_RETRY(open(devicename, O_RDONLY | O_CLOEXEC));
        if (fd < 0) {
            ALOGE("open %s failed, errno = %d", devicename, errno);
            continue;
        }

        memset(name, 0, sizeof(name));
        if (TEMP_FAILURE_RETRY(ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name)) < 0) {
            ALOGE("get input device name %s failed, errno = %d", devicename, errno);
            close(fd);
            continue;
        }

        if (strcmp(name, "aw-haptic-hv") != 0) {
            close(fd);
            continue;
        }

        memset(ffBitmask, 0, sizeof(ffBitmask));
        if (TEMP_FAILURE_RETRY(ioctl(fd, EVIOCGBIT(EV_FF, sizeof(ffBitmask)), ffBitmask)) < 0) {
            ALOGE("get force feedback bits of %s failed, errno = %d", devicename, errno);
            close(fd);
            continue;
        }

        if (!test_bit(FF_CONSTANT, ffBitmask) || !test_bit(FF_PERIODIC, ffBitmask) ||
                !test_bit(FF_GAIN, ffBitmask)) {
            ALOGE("%s lacks constant, periodic or gain force feedback", devicename);
            close(fd);
            continue;
        }

        close(fd);
        fd = TEMP_FAILURE_RETRY(open(devicename, O_RDWR | O_CLOEXEC));
        if (fd < 0) {
            ALOGE("open %s for writing failed, errno = %d", devicename, errno);
            continue;
        }

        if (!test_bit(FF_CUSTOM, ffBitmask))
            effects = false;
        ALOGI("%s is detected at %s", name, devicename);
        found.emplace_back(atoi(dir->d_name + 5), fd);
    }
    closedir(dp);

    std::sort(found.begin(), found.end());

    std::vector<InputFFDevice> devices;
    devices.reserve(found.size());
    for (const std::pair<int, int>& f : found)
        devices.emplace_back(f.second, static_cast<int>(devices.size()));

    *supportEffects = effects && !devices.empty();
    return devices;
}

int InputFFDevice::eraseEffect() {
    if (mEffectId < 0)
        return 0;

    const int id = mEffectId;
    mEffectId = -1;
    if (TEMP_FAILURE_RETRY(ioctl(mFd, EVIOCRMFF, id)) < 0) {
        const int err = errno;
        ALOGE("device %d: erase effect %d failed, errno = %d", mIndex, id, err);
        return -err;
    }
    return 0;
}

int InputFFDevice::upload(struct ff_effect& effect) {
    // A failed erase is logged and the id forgotten, the new upload goes ahead.
    eraseEffect();

    effect.id = -1;
    if (TEMP_FAILURE_RETRY(ioctl(mFd, EVIOCSFF, &effect)) < 0) {
        const int err = errno;
        ALOGE("device %d: upload effect failed, errno = %d", mIndex, err);
        return -err;
    }
    mEffectId = effect.id;
    return 0;
}

int InputFFDevice::writeEvent(uint16_t code, int32_t value) {
    struct input_event ev;

    memset(&ev, 0, sizeof(ev));
    ev.type = EV_FF;
    ev.code = code;
    ev.value = value;

    const ssize_t n = TEMP_FAILURE_RETRY(write(mFd, &ev, sizeof(ev)));
    if (n < 0) {
        const int err = errno;
        ALOGE("device %d: event write (code %d, value %d) failed, errno = %d", mIndex,
              static_cast<int>(code), static_cast<int>(value), err);
        return -err;
    }
    if (n != static_cast<ssize_t>(sizeof(ev))) {
        ALOGE("device %d: short event write (code %d, value %d), %zd of %zu bytes", mIndex,
              static_cast<int>(code), static_cast<int>(value), n, sizeof(ev));
        return -EIO;
    }
    return 0;
}

int InputFFDevice::setGain(uint16_t gain) {
    return writeEvent(FF_GAIN, gain);
}

int InputFFDevice::start() {
    if (mEffectId < 0) {
        ALOGE("device %d: start without an uploaded effect", mIndex);
        return -EINVAL;
    }
    return writeEvent(static_cast<uint16_t>(mEffectId), 1);
}

int InputFFDevice::stop() {
    if (mEffectId < 0)
        return 0;
    return writeEvent(static_cast<uint16_t>(mEffectId), 0);
}

static const char kF0CalibrationDir[] = "/mnt/vendor/persist/factory";

static bool readCalibration(const std::string& path, std::string* value) {
    int fd = TEMP_FAILURE_RETRY(open(path.c_str(), O_RDONLY | O_CLOEXEC));
    if (fd < 0) {
        ALOGW("open %s failed, errno = %d", path.c_str(), errno);
        return false;
    }

    char buf[64];
    size_t len = 0;
    ssize_t n = 0;
    while (len < sizeof(buf) &&
           (n = TEMP_FAILURE_RETRY(read(fd, buf + len, sizeof(buf) - len))) > 0)
        len += n;
    int err = errno;
    close(fd);
    if (len < sizeof(buf) && n < 0) {
        ALOGW("read %s failed, errno = %d", path.c_str(), err);
        return false;
    }
    if (len == sizeof(buf)) {
        ALOGW("%s is too large", path.c_str());
        return false;
    }
    value->assign(buf, len);

    while (!value->empty() && isspace(static_cast<unsigned char>(value->back())))
        value->pop_back();
    if (value->empty()) {
        ALOGW("%s is empty", path.c_str());
        return false;
    }
    return true;
}

void restoreF0Calibration() {
    for (const char *side : {"l", "r"}) {
        const std::string src = std::string(kF0CalibrationDir) + "/vibcali_" + side;
        const std::string dst = std::string("/sys/class/leds/vibrator_") + side + "/f0_save";
        std::string value;

        if (!readCalibration(src, &value))
            continue;

        int fd = TEMP_FAILURE_RETRY(open(dst.c_str(), O_WRONLY | O_CLOEXEC));
        if (fd < 0) {
            ALOGE("open %s failed, errno = %d", dst.c_str(), errno);
            continue;
        }

        ssize_t ret = TEMP_FAILURE_RETRY(write(fd, value.data(), value.size()));
        int err = errno;
        close(fd);
        if (ret != static_cast<ssize_t>(value.size()))
            ALOGE("write %s failed, ret = %zd, errno = %d", dst.c_str(), ret, err);
    }
}

Vibrator::Vibrator() {
    bool supportEffects = false;

    mDevices = InputFFDevice::scan(&supportEffects);
    ff.mPresent = !mDevices.empty();
    // Every opened device has the gain bit, the scan requires it.
    ff.mSupportGain = ff.mPresent;
    ff.mSupportEffects = supportEffects;

    // Started last: the worker owns the devices from here on.
    mWorker = std::thread(&Vibrator::workerLoop, this);
}

Vibrator::~Vibrator() {
    {
        std::lock_guard<std::mutex> l(mLock);
        mExit = true;
    }
    mCv.notify_one();
    // Join before the devices go away: the worker stops the motors on its way out.
    if (mWorker.joinable())
        mWorker.join();
}

void Vibrator::submit(Request&& r, bool resetAmplitude) {
    {
        std::lock_guard<std::mutex> l(mLock);
        if (resetAmplitude) {
            mAmplitudeGain = kGainMax;
            ++mAmplitudeSeq;
        }
        r.gen = ++mLatestGen;
        mQueue.push_back(std::move(r));
    }
    mCv.notify_one();
}

bool Vibrator::isCurrent(uint64_t gen) {
    std::lock_guard<std::mutex> l(mLock);
    return !mExit && mLatestGen == gen;
}

uint16_t Vibrator::readAmplitude(Session& s) {
    std::lock_guard<std::mutex> l(mLock);
    s.seenSeq = mAmplitudeSeq;
    return mAmplitudeGain;
}

void Vibrator::complete(const std::shared_ptr<IVibratorCallback>& callback) {
    if (callback) {
        if (!callback->onComplete().isOk())
            ALOGW("completion callback failed");
    }
}

void Vibrator::stopAll() {
    for (InputFFDevice& d : mDevices)
        d.stop();
}

// Returns the number of devices that took the gain.
size_t Vibrator::setGainAll(uint16_t gain) {
    size_t ok = 0;
    for (InputFFDevice& d : mDevices) {
        if (d.setGain(gain) == 0)
            ok++;
    }
    return ok;
}

// Upload, gain and start phase by phase over all devices so the motors start together.
// Returns the number of devices started, 0 means the unit failed.
size_t Vibrator::startUnit(struct ff_effect& effect, uint16_t gain, bool followAmplitude,
                           Session& s) {
    const size_t n = mDevices.size();
    std::vector<char> ok(n, 0);
    size_t started = 0;

    for (size_t i = 0; i < n; i++)
        ok[i] = mDevices[i].upload(effect) == 0;

    const uint16_t g = followAmplitude ? readAmplitude(s) : gain;
    for (size_t i = 0; i < n; i++) {
        if (ok[i] && mDevices[i].setGain(g) != 0)
            ok[i] = 0;
    }

    for (size_t i = 0; i < n; i++) {
        if (ok[i] && mDevices[i].start() == 0)
            started++;
    }

    if (started == 0)
        ALOGE("no vibrator device started");
    return started;
}

Vibrator::Wait Vibrator::waitUntil(TimePoint deadline, Session& s) {
    std::unique_lock<std::mutex> l(mLock);
    for (;;) {
        const bool changed = mCv.wait_until(l, deadline, [&] {
            return mExit || mLatestGen != s.req.gen ||
                   (s.req.isOn && mAmplitudeSeq != s.seenSeq);
        });
        if (!changed)
            return Wait::Timeout;
        if (mExit || mLatestGen != s.req.gen)
            return Wait::Cancelled;
        // Amplitude updates never push a deadline back; a pending one is applied at the next wait.
        if (std::chrono::steady_clock::now() >= deadline)
            return Wait::Timeout;

        // The amplitude of a running on() changed: apply it and keep waiting.
        const uint16_t gain = mAmplitudeGain;
        s.seenSeq = mAmplitudeSeq;
        l.unlock();
        setGainAll(gain);
        l.lock();
    }
}

// A constant unit: the kernel owns the motion length, this timeline owns the rest.
// The effect is played in chunks when it does not fit the 16-bit length field.
Vibrator::Outcome Vibrator::playConstant(const Unit& u, TimePoint* cursor, Session& s) {
    using std::chrono::milliseconds;

    const TimePoint start = *cursor;
    int64_t total = 0;
    for (const Step& st : u.steps)
        total += st.lengthMs;

    int64_t remaining = total;
    int64_t offset = 0;
    for (;;) {
        const bool last = remaining <= kConstantChunkMaxMs;
        const int64_t chunk = last ? remaining : kConstantChunkMs;

        if (offset > 0 && waitUntil(start + milliseconds(offset), s) == Wait::Cancelled)
            return Outcome::Cancelled;

        struct ff_effect effect;
        memset(&effect, 0, sizeof(effect));
        effect.id = -1;
        effect.type = FF_CONSTANT;
        effect.u.constant.level = 0x7fff;  // ignored by the driver
        effect.replay.delay = 0;
        effect.replay.length = static_cast<uint16_t>(last ? chunk : chunk + kRearmOverlapMs);

        const uint16_t gain = u.steps.empty() ? kGainMax : u.steps.front().startGain;
        if (startUnit(effect, gain, s.req.isOn, s) == 0)
            return Outcome::Failed;
        s.started = true;

        remaining -= chunk;
        offset += chunk;
        if (last)
            break;
    }

    // Ramp (composition, single chunk): gain steps follow the assumed motion start. The start
    // wrote the first gain, a flat stretch writes nothing.
    if (!s.req.isOn && total <= kConstantChunkMaxMs && !u.steps.empty()) {
        const TimePoint m0 = start + milliseconds(kStartLatencyMs);
        uint16_t last = u.steps.front().startGain;
        int64_t begin = 0;
        for (const Step& st : u.steps) {
            if (st.startGain != last) {
                if (waitUntil(m0 + milliseconds(begin), s) == Wait::Cancelled)
                    return Outcome::Cancelled;
                if (setGainAll(st.startGain) == 0)
                    return Outcome::Failed;
                last = st.startGain;
            }
            const int32_t n = st.lengthMs / kRampStepMs;
            if (st.endGain != st.startGain) {
                const int delta = static_cast<int>(st.endGain) - static_cast<int>(st.startGain);
                for (int32_t k = 1; k <= n; k++) {
                    const uint16_t g = static_cast<uint16_t>(st.startGain + delta * k / n);
                    if (g == last)
                        continue;
                    if (waitUntil(m0 + milliseconds(begin + int64_t{k} * kRampStepMs), s) ==
                        Wait::Cancelled)
                        return Outcome::Cancelled;
                    if (setGainAll(g) == 0)
                        return Outcome::Failed;
                    last = g;
                }
            }
            begin += st.lengthMs;
        }
    }

    // Motion starts at the assumed start latency, the brake follows its end.
    *cursor = start + milliseconds(unitLengthMs(u) - u.delayMs);
    if (waitUntil(*cursor, s) == Wait::Cancelled)
        return Outcome::Cancelled;
    stopAll();
    return Outcome::Done;
}

Vibrator::Outcome Vibrator::playUnits(Session& s) {
    using std::chrono::milliseconds;

    TimePoint cursor = std::chrono::steady_clock::now();
    for (const Unit& u : s.req.units) {
        cursor += milliseconds(u.delayMs);
        // Every start, the first one included, is preceded by a cancellation check.
        if (waitUntil(cursor, s) == Wait::Cancelled)
            return Outcome::Cancelled;

        if (u.wave == kWaveNone)
            continue;

        if (u.wave == kWaveConstant) {
            const Outcome o = playConstant(u, &cursor, s);
            if (o != Outcome::Done)
                return o;
            continue;
        }

        int16_t data[3] = {static_cast<int16_t>(u.wave), static_cast<int16_t>(u.gain), 0};
        struct ff_effect effect;
        memset(&effect, 0, sizeof(effect));
        effect.id = -1;
        effect.type = FF_PERIODIC;
        effect.u.periodic.waveform = FF_CUSTOM;
        effect.u.periodic.magnitude = u.gain;
        effect.u.periodic.custom_len = sizeof(data);
        effect.u.periodic.custom_data = data;
        effect.replay.delay = 0;

        if (startUnit(effect, u.gain, false, s) == 0)
            return Outcome::Failed;
        s.started = true;

        cursor += milliseconds(unitLengthMs(u) - u.delayMs);
        if (waitUntil(cursor, s) == Wait::Cancelled)
            return Outcome::Cancelled;
        stopAll();
    }
    return Outcome::Done;
}

void Vibrator::runSession(const Request& r, bool* needConfirm) {
    if (!isCurrent(r.gen))
        return;  // superseded before it started: no device I/O

    if (r.forceStop) {
        stopAll();
        *needConfirm = true;
    }

    Session s{r, 0, false};
    {
        std::lock_guard<std::mutex> l(mLock);
        s.seenSeq = mAmplitudeSeq;
    }

    const Outcome o = playUnits(s);
    // A new start replaces any playback a pending stop might have missed.
    if (s.started)
        *needConfirm = false;
    if (o == Outcome::Done)
        return;

    // Cancelled or failed: nothing may keep running.
    if (o == Outcome::Failed || s.started) {
        stopAll();
        *needConfirm = true;
    }
}

void Vibrator::workerLoop() {
    bool needConfirm = false;
    std::unique_lock<std::mutex> lock(mLock);

    for (;;) {
        if (mQueue.empty() && needConfirm && !mExit) {
            // A stop written while the previous erase is still pending can run before the
            // start work: write it a second time once the worker has been idle for a while.
            const bool arrived = mCv.wait_for(lock, std::chrono::milliseconds(kStopConfirmMs),
                                              [&] { return !mQueue.empty() || mExit; });
            if (!arrived) {
                lock.unlock();
                stopAll();
                lock.lock();
                needConfirm = false;
            }
            // Otherwise the confirmation stays due until a new session starts a motor.
        }

        mCv.wait(lock, [&] { return !mQueue.empty() || mExit; });
        if (mExit)
            break;

        Request r = std::move(mQueue.front());
        mQueue.pop_front();
        lock.unlock();

        runSession(r, &needConfirm);
        complete(r.callback);

        lock.lock();
    }

    std::deque<Request> rest;
    rest.swap(mQueue);
    lock.unlock();

    stopAll();
    for (const Request& r : rest)
        complete(r.callback);
}

ndk::ScopedAStatus Vibrator::getCapabilities(int32_t* _aidl_return) {
    *_aidl_return = IVibrator::CAP_ON_CALLBACK;

    if (ff.mSupportGain)
        *_aidl_return |= IVibrator::CAP_AMPLITUDE_CONTROL;
    if (ff.mSupportEffects)
        *_aidl_return |= IVibrator::CAP_PERFORM_CALLBACK | IVibrator::CAP_COMPOSE_EFFECTS;

    ALOGD("QTI Vibrator reporting capabilities: %d", *_aidl_return);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::off() {
    Request r;
    r.forceStop = true;
    submit(std::move(r), true);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::on(int32_t timeoutMs,
                                const std::shared_ptr<IVibratorCallback>& callback) {
    Request r;
    r.callback = callback;

    if (timeoutMs <= 0) {
        // A zero length means stop.
        r.forceStop = true;
        submit(std::move(r));
        return ndk::ScopedAStatus::ok();
    }

    Unit u;
    u.wave = kWaveConstant;
    u.steps.push_back(Step{timeoutMs, 0, 0});  // the gain is the amplitude
    r.units.push_back(std::move(u));
    r.isOn = true;
    if (silenceIfCameraActive(&r))
        ALOGI("vibrator disabled by property, on() skipped");
    submit(std::move(r));
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::perform(Effect effect, EffectStrength es,
                                     const std::shared_ptr<IVibratorCallback>& callback,
                                     int32_t* _aidl_return) {
    if (!ff.mSupportEffects)
        return ndk::ScopedAStatus(AStatus_fromExceptionCode(EX_UNSUPPORTED_OPERATION));

    const EffectDef* def = findEffect(effect);
    uint16_t gain = 0;
    if (def == nullptr || !strengthGain(es, &gain))
        return ndk::ScopedAStatus(AStatus_fromExceptionCode(EX_UNSUPPORTED_OPERATION));

    Request r;
    r.callback = callback;
    int64_t length = 0;
    for (size_t i = 0; i < def->count; i++) {
        Unit u;
        u.delayMs = def->units[i].delayMs;
        u.wave = def->units[i].wave;
        u.gain = gain;
        length += unitLengthMs(u);
        r.units.push_back(std::move(u));
    }
    *_aidl_return = static_cast<int32_t>(length);

    if (silenceIfCameraActive(&r))
        ALOGI("vibrator disabled by property, perform() skipped");

    submit(std::move(r));
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::getSupportedEffects(std::vector<Effect>* _aidl_return) {
    if (!ff.mSupportEffects)
        return ndk::ScopedAStatus::ok();

    *_aidl_return = {Effect::CLICK, Effect::DOUBLE_CLICK, Effect::TICK, Effect::THUD,
                     Effect::POP, Effect::HEAVY_CLICK};

    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::setAmplitude(float amplitude) {
    if (!ff.mSupportGain)
        return ndk::ScopedAStatus(AStatus_fromExceptionCode(EX_UNSUPPORTED_OPERATION));

    if (!(amplitude > 0.0f && amplitude <= 1.0f))
        return ndk::ScopedAStatus(AStatus_fromExceptionCode(EX_ILLEGAL_ARGUMENT));

    {
        std::lock_guard<std::mutex> l(mLock);
        mAmplitudeGain = amplitudeToGain(amplitude);
        ++mAmplitudeSeq;
    }
    mCv.notify_one();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::setExternalControl(bool enabled __unused) {
    return ndk::ScopedAStatus(AStatus_fromExceptionCode(EX_UNSUPPORTED_OPERATION));
}

ndk::ScopedAStatus Vibrator::getCompositionDelayMax(int32_t* maxDelayMs) {
    *maxDelayMs = kCompositionDelayMaxMs;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::getCompositionSizeMax(int32_t* maxSize) {
    *maxSize = kCompositionSizeMax;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::getSupportedPrimitives(std::vector<CompositePrimitive>* supported) {
    supported->clear();
    if (!ff.mSupportEffects)
        return ndk::ScopedAStatus::ok();

    for (const PrimitiveDef& d : kPrimitives)
        supported->push_back(d.primitive);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::getPrimitiveDuration(CompositePrimitive primitive,
                                                  int32_t* durationMs) {
    const PrimitiveDef* def = ff.mSupportEffects ? findPrimitive(primitive) : nullptr;
    if (def == nullptr)
        return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);

    *durationMs = static_cast<int32_t>(unitLengthMs(buildPrimitiveUnit(*def, 0, 1.0f)));
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::compose(const std::vector<CompositeEffect>& composite,
                                     const std::shared_ptr<IVibratorCallback>& callback) {
    if (!ff.mSupportEffects)
        return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);

    // Validation first: nothing is submitted and a running session is not cancelled.
    if (composite.size() > static_cast<size_t>(kCompositionSizeMax))
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);

    std::vector<const PrimitiveDef*> defs;
    defs.reserve(composite.size());
    for (const CompositeEffect& e : composite) {
        const PrimitiveDef* def = findPrimitive(e.primitive);
        if (def == nullptr)
            return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
        if (e.delayMs < 0 || e.delayMs > kCompositionDelayMaxMs)
            return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
        if (!std::isfinite(e.scale) || e.scale < 0.0f || e.scale > 1.0f)
            return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
        defs.push_back(def);
    }

    Request r;
    r.callback = callback;
    for (size_t i = 0; i < composite.size(); i++)
        r.units.push_back(buildPrimitiveUnit(*defs[i], composite[i].delayMs, composite[i].scale));

    if (silenceIfCameraActive(&r))
        ALOGI("vibrator disabled by property, compose() skipped");

    submit(std::move(r));
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::getSupportedAlwaysOnEffects(std::vector<Effect>* _aidl_return __unused) {
    return ndk::ScopedAStatus(AStatus_fromExceptionCode(EX_UNSUPPORTED_OPERATION));
}

ndk::ScopedAStatus Vibrator::alwaysOnEnable(int32_t id __unused, Effect effect __unused,
                                            EffectStrength strength __unused) {
    return ndk::ScopedAStatus(AStatus_fromExceptionCode(EX_UNSUPPORTED_OPERATION));
}

ndk::ScopedAStatus Vibrator::alwaysOnDisable(int32_t id __unused) {
    return ndk::ScopedAStatus(AStatus_fromExceptionCode(EX_UNSUPPORTED_OPERATION));
}

ndk::ScopedAStatus Vibrator::getResonantFrequency(float *resonantFreqHz __unused) {
    return ndk::ScopedAStatus(AStatus_fromExceptionCode(EX_UNSUPPORTED_OPERATION));
}

ndk::ScopedAStatus Vibrator::getQFactor(float *qFactor __unused) {
    return ndk::ScopedAStatus(AStatus_fromExceptionCode(EX_UNSUPPORTED_OPERATION));
}

ndk::ScopedAStatus Vibrator::getFrequencyResolution(float *freqResolutionHz __unused) {
    return ndk::ScopedAStatus(AStatus_fromExceptionCode(EX_UNSUPPORTED_OPERATION));
}

ndk::ScopedAStatus Vibrator::getFrequencyMinimum(float *freqMinimumHz __unused) {
    return ndk::ScopedAStatus(AStatus_fromExceptionCode(EX_UNSUPPORTED_OPERATION));
}

ndk::ScopedAStatus Vibrator::getBandwidthAmplitudeMap(std::vector<float> *_aidl_return __unused) {
    return ndk::ScopedAStatus(AStatus_fromExceptionCode(EX_UNSUPPORTED_OPERATION));
}

ndk::ScopedAStatus Vibrator::getPwlePrimitiveDurationMax(int32_t *durationMs __unused) {
    return ndk::ScopedAStatus(AStatus_fromExceptionCode(EX_UNSUPPORTED_OPERATION));
}

ndk::ScopedAStatus Vibrator::getPwleCompositionSizeMax(int32_t *maxSize __unused) {
    return ndk::ScopedAStatus(AStatus_fromExceptionCode(EX_UNSUPPORTED_OPERATION));
}

ndk::ScopedAStatus Vibrator::getSupportedBraking(std::vector<Braking> *supported __unused) {
    return ndk::ScopedAStatus(AStatus_fromExceptionCode(EX_UNSUPPORTED_OPERATION));
}

ndk::ScopedAStatus Vibrator::composePwle(const std::vector<PrimitivePwle> &composite __unused,
                           const std::shared_ptr<IVibratorCallback> &callback __unused) {
    return ndk::ScopedAStatus(AStatus_fromExceptionCode(EX_UNSUPPORTED_OPERATION));
}

}  // namespace vibrator
}  // namespace hardware
}  // namespace android
}  // namespace aidl
