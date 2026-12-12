// SPDX-License-Identifier: Apache-2.0

#define LOG_TAG "PERFHAL-LOG"

#include <cutils/properties.h>
#include <log/log.h>

#include <atomic>
#include <cstdlib>

static std::atomic<unsigned char> logLevel{0};

unsigned char getPerfLogLevel() {
    return logLevel.load(std::memory_order_relaxed);
}

signed char PerfLogInit() {
    constexpr char property[] = "vendor.debug.trace.perf.level";
    char value[PROPERTY_VALUE_MAX];
    if (property_get(property, value, "0") <= 0) {
        ALOGE("Could not find property: %s", property);
        return -1;
    }

    const auto level = static_cast<unsigned char>(std::atoi(value));
    if (level < 1 || level > 4) {
        logLevel.store(0, std::memory_order_relaxed);
        ALOGE("perf log level is misconfigured");
        return -1;
    }

    logLevel.store(level, std::memory_order_relaxed);
    ALOGI("PerfLogLevel: %u", static_cast<unsigned int>(level));
    return 0;
}
