// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <aidl/vendor/lineage/accessories/Accessory.h>
#include <mutex>
#include <optional>

namespace aidl::vendor::lineage::accessories {

class LenovoPen final : public Accessory {
  public:
    LenovoPen();
    ndk::ScopedAStatus setEnabled(bool) override;
    void update(const std::string& address, const std::string& name, int32_t level,
                bool connect);

  private:
    void onDataLinkStatusUpdated(const std::optional<DataLinkStatus>& status) override;
    void publish();

    std::mutex mLock;
    std::string mAddress;
    std::string mName = "Lenovo Pen";
    int32_t mLevel = BatteryInfo::BATTERY_LEVEL_UNKNOWN;
    std::optional<DataLinkStatus> mLink;
};

}  // namespace aidl::vendor::lineage::accessories
