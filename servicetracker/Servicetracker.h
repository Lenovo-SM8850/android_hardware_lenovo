// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <aidl/vendor/qti/hardware/servicetrackeraidl/BnServicetracker.h>

namespace aidl::vendor::qti::hardware::servicetrackeraidl::implementation {

class Servicetracker : public BnServicetracker {
public:
    ~Servicetracker() override;

    ndk::ScopedAStatus bindService(const ServiceData& service, const ClientData& client) override;
    ndk::ScopedAStatus destroyService(const ServiceData& service) override;
    ndk::ScopedAStatus getClientConnections(const std::string& clientName,
                                            std::vector<ClientConnection>* connections) override;
    ndk::ScopedAStatus getPid(const std::string& processName, int32_t* pid) override;
    ndk::ScopedAStatus getPids(const std::vector<std::string>& services,
                              std::vector<int32_t>* pids) override;
    ndk::ScopedAStatus getRunningServicePid(std::vector<int32_t>* pids) override;
    ndk::ScopedAStatus getServiceBCount(std::vector<ServiceRecord>* services, int32_t* count) override;
    ndk::ScopedAStatus getServiceConnections(const std::string& serviceName,
                                             std::vector<ServiceConnection>* connections) override;
    ndk::ScopedAStatus getclientInfo(const std::string& clientName, ClientRecord* client) override;
    ndk::ScopedAStatus getserviceInfo(const std::string& serviceName, ServiceRecord* service) override;
    ndk::ScopedAStatus isServiceB(const std::string& serviceName, bool* isServiceB) override;
    ndk::ScopedAStatus killProcess(int32_t pid) override;
    ndk::ScopedAStatus startService(const ServiceData& service) override;
    ndk::ScopedAStatus unbindService(const ServiceData& service, const ClientData& client) override;
};

static_assert(sizeof(BnServicetracker) == 0x50 && sizeof(Servicetracker) == 0x50);

}  // namespace aidl::vendor::qti::hardware::servicetrackeraidl::implementation
