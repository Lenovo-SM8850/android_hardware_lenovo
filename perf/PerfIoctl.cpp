// SPDX-License-Identifier: Apache-2.0

#define LOG_TAG "PERFHAL-IOCTL"

#include <dlfcn.h>
#include <log/log.h>
#include <xf86drm.h>
#include <display/drm/sde_drm.h>

#include <cstdint>
#include <mutex>

extern unsigned char getPerfLogLevel();

namespace {
std::mutex composerLock;
std::mutex displayLock;
bool composerReady = false;
int displayFd = -1;
}  // namespace

int WaitForComposer() {
    std::lock_guard lock(composerLock);
    if (composerReady) return 0;
    void* library = dlopen("libqdutils.so", RTLD_NOW | RTLD_GLOBAL);
    if (!library) {
        ALOGE("Cannot load libqdutils: %s", dlerror());
        return -1;
    }
    auto wait = reinterpret_cast<int (*)()>(dlsym(library, "waitForComposerInitPerf"));
    const int result = wait ? wait() : -1;
    if (result == 0) composerReady = true;
    if (!wait) {
        ALOGE("Cannot resolve waitForComposerInitPerf: %s", dlerror());
    }
    dlclose(library);
    return result;
}

namespace {
int openLocked() {
    if (displayFd >= 0) return displayFd;
    if (WaitForComposer() != 0) return -1;
    displayFd = drmOpen("msm_drm", nullptr);
    if (displayFd >= 0) drmDropMaster(displayFd);
    return displayFd;
}

void closeLocked() {
    if (displayFd < 0) return;
    const int result = drmClose(displayFd);
    displayFd = -1;
    if (getPerfLogLevel() >= 4) ALOGD("drmClose returned %d", result);
}
}  // namespace

int open_display_driver() {
    std::lock_guard lock(displayLock);
    return openLocked();
}

void close_display_driver() {
    std::lock_guard lock(displayLock);
    closeLocked();
}

int early_wakeup_ioctl(int connector) {
    std::lock_guard lock(displayLock);
    if (openLocked() < 0) return -1;

    drm_msm_early_wakeup wakeup{1, static_cast<uint32_t>(connector)};
    drm_msm_display_hint hint{};
    hint.data = reinterpret_cast<uintptr_t>(&wakeup);
    hint.hint_flags = DRM_MSM_DISPLAY_EARLY_WAKEUP_HINT;
    const int result = drmIoctl(displayFd, DRM_IOCTL_MSM_DISPLAY_HINT, &hint);
    if (result) ALOGE("Display wakeup failed for connector %d (%d)", connector, result);
    closeLocked();
    return result == 0 ? 0 : -1;
}
