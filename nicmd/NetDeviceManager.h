// SPDX-License-Identifier: Apache-2.0

#pragma once

namespace Nicm {

class NetDeviceManager {
  public:
    NetDeviceManager();
    virtual ~NetDeviceManager();
    void initialize();
    void cleanup();

  private:
    [[maybe_unused]] unsigned char storage_[416 - sizeof(void*)];
};

static_assert(sizeof(NetDeviceManager) == 416);
static_assert(alignof(NetDeviceManager) <= 16);

}  // namespace Nicm
