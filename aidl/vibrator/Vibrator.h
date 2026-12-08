/*
 * Copyright (c) 2018,2020-2021, The Linux Foundation. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are
 * met:
 *     * Redistributions of source code must retain the above copyright
 *       notice, this list of conditions and the following disclaimer.
 *     * Redistributions in binary form must reproduce the above
 *       copyright notice, this list of conditions and the following
 *       disclaimer in the documentation and/or other materials provided
 *       with the distribution.
 *     * Neither the name of The Linux Foundation nor the names of its
 *       contributors may be used to endorse or promote products derived
 *       from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED "AS IS" AND ANY EXPRESS OR IMPLIED
 * WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
 * MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NON-INFRINGEMENT
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR
 * BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE
 * OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN
 * IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 * Changes from Qualcomm Innovation Center, Inc. are provided under the following license:
 * Copyright (c) 2022-2024, Qualcomm Innovation Center, Inc. All rights reserved.
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 *
 * Source: https://github.com/LineageOS/android_vendor_qcom_opensource_vibrator
 * Revision: 353294439bf669b057c08c5fec22f743ba80678a (lineage-24.0)
 * Original path: aidl/VibratorOL/Vibrator.h
 */

#pragma once

#include <aidl/android/hardware/vibrator/BnVibrator.h>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

struct ff_effect;

namespace aidl {
namespace android {
namespace hardware {
namespace vibrator {

// One /dev/input node of an aw-haptic-hv motor: one fd and one uploaded effect id.
// Used by the worker thread only, there is no lock inside.
class InputFFDevice {
public:
    InputFFDevice(int fd, int index);
    ~InputFFDevice();
    InputFFDevice(InputFFDevice&& other) noexcept;
    InputFFDevice(const InputFFDevice&) = delete;
    InputFFDevice& operator=(const InputFFDevice&) = delete;
    InputFFDevice& operator=(InputFFDevice&&) = delete;

    // Open every aw-haptic-hv device that supports constant, periodic and gain effects,
    // sorted by event number. *supportEffects is set when all of them accept custom waves.
    static std::vector<InputFFDevice> scan(bool* supportEffects);

    // Replace the uploaded effect. Each method returns 0 or -errno.
    int upload(struct ff_effect& effect);
    int setGain(uint16_t gain);
    int start();
    int stop();

private:
    int writeEvent(uint16_t code, int32_t value);
    int eraseEffect();

    int mFd;
    int mIndex;
    int16_t mEffectId;
};

// Capabilities found by the device scan, read by service.cpp and getCapabilities().
class FFInfo {
public:
    bool isPresent() const { return mPresent; }
    bool mPresent = false;
    bool mSupportGain = false;
    bool mSupportEffects = false;
};

// Write the factory f0 calibration of both actuators to the driver.
void restoreF0Calibration();

class Vibrator : public BnVibrator {
public:
    // One stretch of a constant unit.
    struct Step {
        int32_t lengthMs;
        uint16_t startGain;  // gain16, 0..0x7fff
        uint16_t endGain;    // equal to startGain for a flat step
    };
    struct Unit {
        int32_t delayMs = 0;         // silence before the unit
        uint8_t wave = 0;            // RAM id, constant marker or silence-only marker
        uint16_t gain = 0;           // RAM units only
        std::vector<Step> steps;     // constant units only, at least one
    };
    struct Request {
        uint64_t gen = 0;
        std::vector<Unit> units;                      // may be empty
        std::shared_ptr<IVibratorCallback> callback;  // may be null
        bool isOn = false;       // on() session: the gain follows the amplitude
        bool forceStop = false;  // off(): write the stop even if nothing ran
    };

    FFInfo ff;
    Vibrator();
    ~Vibrator();

    ndk::ScopedAStatus getCapabilities(int32_t* _aidl_return) override;
    ndk::ScopedAStatus off() override;
    ndk::ScopedAStatus on(int32_t timeoutMs,
            const std::shared_ptr<IVibratorCallback>& callback) override;
    ndk::ScopedAStatus perform(Effect effect, EffectStrength strength,
            const std::shared_ptr<IVibratorCallback>& callback,
            int32_t* _aidl_return) override;
    ndk::ScopedAStatus getSupportedEffects(std::vector<Effect>* _aidl_return) override;
    ndk::ScopedAStatus setAmplitude(float amplitude) override;
    ndk::ScopedAStatus setExternalControl(bool enabled) override;
    ndk::ScopedAStatus getCompositionDelayMax(int32_t* maxDelayMs) override;
    ndk::ScopedAStatus getCompositionSizeMax(int32_t* maxSize) override;
    ndk::ScopedAStatus getSupportedPrimitives(std::vector<CompositePrimitive>* supported) override;
    ndk::ScopedAStatus getPrimitiveDuration(CompositePrimitive primitive,
                                            int32_t* durationMs) override;
    ndk::ScopedAStatus compose(const std::vector<CompositeEffect>& composite,
                               const std::shared_ptr<IVibratorCallback>& callback) override;
    ndk::ScopedAStatus getSupportedAlwaysOnEffects(std::vector<Effect>* _aidl_return) override;
    ndk::ScopedAStatus alwaysOnEnable(int32_t id, Effect effect, EffectStrength strength) override;
    ndk::ScopedAStatus alwaysOnDisable(int32_t id) override;
    ndk::ScopedAStatus getResonantFrequency(float *resonantFreqHz) override;
    ndk::ScopedAStatus getQFactor(float *qFactor) override;
    ndk::ScopedAStatus getFrequencyResolution(float *freqResolutionHz) override;
    ndk::ScopedAStatus getFrequencyMinimum(float *freqMinimumHz) override;
    ndk::ScopedAStatus getBandwidthAmplitudeMap(std::vector<float> *_aidl_return) override;
    ndk::ScopedAStatus getPwlePrimitiveDurationMax(int32_t *durationMs) override;
    ndk::ScopedAStatus getPwleCompositionSizeMax(int32_t *maxSize) override;
    ndk::ScopedAStatus getSupportedBraking(std::vector<Braking>* supported) override;
    ndk::ScopedAStatus composePwle(const std::vector<PrimitivePwle> &composite,
                               const std::shared_ptr<IVibratorCallback> &callback) override;
private:
    using TimePoint = std::chrono::steady_clock::time_point;
    enum class Wait { Timeout, Cancelled };
    enum class Outcome { Done, Cancelled, Failed };
    // State of the session the worker is running.
    struct Session {
        const Request& req;
        uint64_t seenSeq;  // last amplitude sequence applied
        bool started;      // something was sent to the motors
    };

    void submit(Request&& r, bool resetAmplitude = false);
    void workerLoop();
    void runSession(const Request& r, bool* needConfirm);
    Outcome playUnits(Session& s);
    Outcome playConstant(const Unit& u, TimePoint* cursor, Session& s);
    Wait waitUntil(TimePoint deadline, Session& s);
    size_t startUnit(struct ff_effect& effect, uint16_t gain, bool followAmplitude, Session& s);
    uint16_t readAmplitude(Session& s);
    bool isCurrent(uint64_t gen);
    void stopAll();
    size_t setGainAll(uint16_t gain);
    static void complete(const std::shared_ptr<IVibratorCallback>& callback);

    std::mutex mLock;
    std::condition_variable mCv;
    std::deque<Request> mQueue;
    uint64_t mLatestGen = 0;
    uint16_t mAmplitudeGain = 0x7fff;
    uint64_t mAmplitudeSeq = 0;
    bool mExit = false;
    std::vector<InputFFDevice> mDevices;  // filled in the constructor, touched by the worker only
    std::thread mWorker;                  // started last in the constructor
};

}  // namespace vibrator
}  // namespace hardware
}  // namespace android
}  // namespace aidl
