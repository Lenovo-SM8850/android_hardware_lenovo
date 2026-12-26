// SPDX-License-Identifier: Apache-2.0

#include "LenovoPen.h"

#include <mutex>
#include <optional>

namespace aidl::vendor::lineage::accessories {

LenovoPen::LenovoPen() {
    updateAccessoryInfo([this](AccessoryInfo& info) {
        info.id = "active_pen:internal:1";
        info.type = AccessoryType::ACTIVE_PEN;
        info.supportsToggling = false;
        info.displayName = mName;
        info.status = AccessoryStatus::DISCONNECTED;
    });
}

ndk::ScopedAStatus LenovoPen::setEnabled(bool) {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

void LenovoPen::update(const std::string& address, const std::string& name, int32_t level,
                       bool connect) {
    std::lock_guard lock(mLock);
    if (address != mAddress) {
        mLink.reset();
        mAddress = address;
    }
    mName = name;
    mLevel = level;
    publish();
    if (connect) onRequestDataLinkConnection();
}

void LenovoPen::onDataLinkStatusUpdated(const std::optional<DataLinkStatus>& status) {
    std::lock_guard lock(mLock);
    mLink = status;
    publish();
}

void LenovoPen::publish() {
    AccessoryInfo previous;
    getAccessoryInfo(&previous);
    auto next = previous;
    next.dataLinkInfo.reset();
    if (!mAddress.empty()) {
        next.dataLinkInfo = DataLinkInfo{.type = DataLinkType::BLUETOOTH_LE, .id = mAddress};
    }
    const bool linked = mLink.has_value() && !mAddress.empty();
    next.status = linked ? AccessoryStatus::ENABLED : AccessoryStatus::DISCONNECTED;
    next.displayName = mName;
    next.firmwareVersion.reset();
    int32_t level = BatteryInfo::BATTERY_LEVEL_UNKNOWN;
    if (linked) {
        if (mLink->displayName && !mLink->displayName->empty()) next.displayName = *mLink->displayName;
        next.firmwareVersion = mLink->firmwareVersion;
        level = mLevel;
        if (level < 0 && mLink->batteryInfo) level = mLink->batteryInfo->levelPercentage;
    }
    if (level < 0 || level > 100) level = BatteryInfo::BATTERY_LEVEL_UNKNOWN;
    next.batteryInfo.reset();
    if (level >= 0) {
        next.batteryInfo = BatteryInfo{
                .status = BatteryStatus::DISCHARGING,
                .levelPercentage = level,
        };
    }
    if (next != previous) updateAccessoryInfo([&](AccessoryInfo& info) { info = next; });
}

}  // namespace aidl::vendor::lineage::accessories
