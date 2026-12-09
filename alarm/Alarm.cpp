// SPDX-License-Identifier: Apache-2.0

#include "Alarm.h"

#include <android/log.h>
#include <fcntl.h>
#include <linux/rtc.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include <cstring>

namespace aidl::vendor::qti::hardware::alarm {
namespace {

constexpr char kLogTag[] = "vendor.qti.hardware.alarm-impl";
constexpr char kRtcDevice[] = "/dev/rtc0";

void copyTmToRtcTime(const struct tm& src, struct rtc_time& dst) {
    dst.tm_sec = src.tm_sec;
    dst.tm_min = src.tm_min;
    dst.tm_hour = src.tm_hour;
    dst.tm_mday = src.tm_mday;
    dst.tm_mon = src.tm_mon;
    dst.tm_year = src.tm_year;
    dst.tm_wday = src.tm_wday;
    dst.tm_yday = src.tm_yday;
    dst.tm_isdst = src.tm_isdst;
}

void copyRtcTimeToTm(const struct rtc_time& src, struct tm& dst) {
    dst.tm_sec = src.tm_sec;
    dst.tm_min = src.tm_min;
    dst.tm_hour = src.tm_hour;
    dst.tm_mday = src.tm_mday;
    dst.tm_mon = src.tm_mon;
    dst.tm_year = src.tm_year;
    dst.tm_wday = src.tm_wday;
    dst.tm_yday = src.tm_yday;
    dst.tm_isdst = src.tm_isdst;
}

}  // namespace

Alarm::~Alarm() = default;

ndk::ScopedAStatus Alarm::setAlarm(int64_t time, int32_t* result) {
    const time_t epoch = static_cast<time_t>(time);
    struct tm tm {};
    gmtime_r(&epoch, &tm);

    struct rtc_wkalrm wkalrm {};
    wkalrm.enabled = 1;
    copyTmToRtcTime(tm, wkalrm.time);

    const int fd = open(kRtcDevice, O_RDONLY);
    if (fd < 0) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "Failed to open %s", kRtcDevice);
        *result = fd;
        return ndk::ScopedAStatus::ok();
    }

    const int ret = ioctl(fd, RTC_WKALM_SET, &wkalrm);
    close(fd);
    if (ret < 0) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "RTC_WKALM_SET failed: %d", ret);
        *result = ret;
        return ndk::ScopedAStatus::ok();
    }

    *result = 0;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Alarm::getAlarm(int64_t* result) {
    const int fd = open(kRtcDevice, O_RDONLY);
    if (fd < 0) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "Failed to open %s", kRtcDevice);
        *result = fd;
        return ndk::ScopedAStatus::ok();
    }

    struct rtc_wkalrm wkalrm {};
    const int ret = ioctl(fd, RTC_WKALM_RD, &wkalrm);
    close(fd);
    if (ret < 0) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "RTC_WKALM_RD failed: %d", ret);
        *result = ret;
        return ndk::ScopedAStatus::ok();
    }

    struct tm tm {};
    copyRtcTimeToTm(wkalrm.time, tm);
    *result = static_cast<int64_t>(timegm(&tm));
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Alarm::cancelAlarm(int32_t* result) {
    const int fd = open(kRtcDevice, O_RDONLY);
    if (fd < 0) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "Failed to open %s", kRtcDevice);
        *result = fd;
        return ndk::ScopedAStatus::ok();
    }

    struct rtc_wkalrm wkalrm {};
    wkalrm.enabled = 0;
    wkalrm.time.tm_mday = 1;
    wkalrm.time.tm_year = 70;

    const int ret = ioctl(fd, RTC_WKALM_SET, &wkalrm);
    close(fd);
    if (ret < 0) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "RTC_WKALM_SET cancel failed: %d", ret);
        *result = ret;
        return ndk::ScopedAStatus::ok();
    }

    *result = 0;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Alarm::getRtcTime(int64_t* result) {
    const int fd = open(kRtcDevice, O_RDONLY);
    if (fd < 0) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "Failed to open %s", kRtcDevice);
        *result = fd;
        return ndk::ScopedAStatus::ok();
    }

    struct rtc_time rt {};
    const int ret = ioctl(fd, RTC_RD_TIME, &rt);
    close(fd);
    if (ret < 0) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "RTC_RD_TIME failed: %d", ret);
        *result = ret;
        return ndk::ScopedAStatus::ok();
    }

    struct tm tm {};
    copyRtcTimeToTm(rt, tm);
    *result = static_cast<int64_t>(timegm(&tm));
    return ndk::ScopedAStatus::ok();
}

}  // namespace aidl::vendor::qti::hardware::alarm
