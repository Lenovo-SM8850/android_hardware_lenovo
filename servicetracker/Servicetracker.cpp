// SPDX-License-Identifier: Apache-2.0

#include "Servicetracker.h"

#include <aidl/vendor/qti/hardware/servicetrackeraidl/Status.h>

#include <algorithm>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace aidl::vendor::qti::hardware::servicetrackeraidl::implementation {
namespace {

std::mutex gLock;
std::unordered_map<std::string, ServiceRecord> gServices;
std::unordered_map<std::string, ClientRecord> gClients;

ndk::ScopedAStatus notAvailable() {
    return ndk::ScopedAStatus::fromServiceSpecificError(
            static_cast<int32_t>(Status::ERROR_NOT_AVAILABLE));
}

void updateServiceRecord(const ServiceData& data, ServiceRecord& rec) {
    rec.packageName = data.packageName;
    rec.processName = data.processName;
    rec.pid = data.pid;
    rec.lastActivity = data.lastActivity;
    rec.serviceB = data.serviceB;
}

void updateClientRecord(const ClientData& data, ClientRecord& rec) {
    rec.processName = data.processName;
    rec.pid = data.pid;
}

void addServiceConnection(const ClientData& client, ServiceRecord& rec) {
    for (auto& conn : rec.conn) {
        if (conn.clientName == client.processName) {
            conn.clientPid = client.pid;
            ++conn.count;
            return;
        }
    }
    ServiceConnection conn;
    conn.clientName = client.processName;
    conn.clientPid = client.pid;
    conn.count = 1;
    rec.conn.push_back(std::move(conn));
}

void addClientConnection(const ServiceData& service, ClientRecord& rec) {
    for (auto& conn : rec.conn) {
        if (conn.serviceName == service.processName) {
            conn.servicePid = service.pid;
            ++conn.count;
            return;
        }
    }
    ClientConnection conn;
    conn.serviceName = service.processName;
    conn.servicePid = service.pid;
    conn.count = 1;
    rec.conn.push_back(std::move(conn));
}

void removeServiceConnection(const std::string& clientName, ServiceRecord& rec) {
    for (auto it = rec.conn.begin(); it != rec.conn.end(); ++it) {
        if (it->clientName == clientName) {
            if (--it->count <= 0) {
                rec.conn.erase(it);
            }
            return;
        }
    }
}

void removeClientConnection(const std::string& serviceName, ClientRecord& rec) {
    for (auto it = rec.conn.begin(); it != rec.conn.end(); ++it) {
        if (it->serviceName == serviceName) {
            if (--it->count <= 0) {
                rec.conn.erase(it);
            }
            return;
        }
    }
}

}  // namespace

Servicetracker::~Servicetracker() = default;

ndk::ScopedAStatus Servicetracker::startService(const ServiceData& service) {
    std::lock_guard lock(gLock);
    updateServiceRecord(service, gServices[service.processName]);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Servicetracker::bindService(const ServiceData& service,
                                               const ClientData& client) {
    std::lock_guard lock(gLock);
    auto& sRec = gServices[service.processName];
    updateServiceRecord(service, sRec);
    addServiceConnection(client, sRec);

    auto& cRec = gClients[client.processName];
    updateClientRecord(client, cRec);
    addClientConnection(service, cRec);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Servicetracker::unbindService(const ServiceData& service,
                                                 const ClientData& client) {
    std::lock_guard lock(gLock);
    if (auto it = gServices.find(service.processName); it != gServices.end()) {
        removeServiceConnection(client.processName, it->second);
    }
    if (auto it = gClients.find(client.processName); it != gClients.end()) {
        removeClientConnection(service.processName, it->second);
        if (it->second.conn.empty()) {
            gClients.erase(it);
        }
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Servicetracker::destroyService(const ServiceData& service) {
    std::lock_guard lock(gLock);
    if (auto it = gServices.find(service.processName); it != gServices.end()) {
        for (const auto& conn : it->second.conn) {
            if (auto cit = gClients.find(conn.clientName); cit != gClients.end()) {
                auto& cList = cit->second.conn;
                cList.erase(std::remove_if(cList.begin(), cList.end(),
                                           [&](const ClientConnection& c) {
                                               return c.serviceName == service.processName;
                                           }),
                            cList.end());
                if (cList.empty()) {
                    gClients.erase(cit);
                }
            }
        }
        gServices.erase(it);
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Servicetracker::killProcess(int32_t pid) {
    std::lock_guard lock(gLock);
    for (auto it = gServices.begin(); it != gServices.end();) {
        if (it->second.pid == pid) {
            it = gServices.erase(it);
            continue;
        }
        auto& conns = it->second.conn;
        conns.erase(std::remove_if(conns.begin(), conns.end(),
                                   [pid](const ServiceConnection& c) { return c.clientPid == pid; }),
                    conns.end());
        ++it;
    }

    for (auto it = gClients.begin(); it != gClients.end();) {
        if (it->second.pid == pid) {
            it = gClients.erase(it);
            continue;
        }
        auto& conns = it->second.conn;
        conns.erase(std::remove_if(conns.begin(), conns.end(),
                                   [pid](const ClientConnection& c) { return c.servicePid == pid; }),
                    conns.end());
        if (conns.empty()) {
            it = gClients.erase(it);
        } else {
            ++it;
        }
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Servicetracker::getclientInfo(const std::string& clientName,
                                                 ClientRecord* client) {
    std::lock_guard lock(gLock);
    const auto it = gClients.find(clientName);
    if (it == gClients.end()) {
        return notAvailable();
    }
    *client = it->second;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Servicetracker::getserviceInfo(const std::string& serviceName,
                                                  ServiceRecord* service) {
    std::lock_guard lock(gLock);
    const auto it = gServices.find(serviceName);
    if (it == gServices.end()) {
        return notAvailable();
    }
    *service = it->second;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Servicetracker::getServiceConnections(
        const std::string& serviceName, std::vector<ServiceConnection>* connections) {
    std::lock_guard lock(gLock);
    const auto it = gServices.find(serviceName);
    if (it == gServices.end()) {
        return notAvailable();
    }
    *connections = it->second.conn;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Servicetracker::getClientConnections(
        const std::string& clientName, std::vector<ClientConnection>* connections) {
    std::lock_guard lock(gLock);
    const auto it = gClients.find(clientName);
    if (it == gClients.end()) {
        return notAvailable();
    }
    *connections = it->second.conn;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Servicetracker::getPid(const std::string& processName, int32_t* pid) {
    std::lock_guard lock(gLock);
    if (const auto it = gServices.find(processName); it != gServices.end()) {
        *pid = it->second.pid;
        return ndk::ScopedAStatus::ok();
    }
    if (const auto it = gClients.find(processName); it != gClients.end()) {
        *pid = it->second.pid;
        return ndk::ScopedAStatus::ok();
    }
    return notAvailable();
}

ndk::ScopedAStatus Servicetracker::getPids(const std::vector<std::string>& services,
                                           std::vector<int32_t>* pids) {
    std::lock_guard lock(gLock);
    pids->clear();
    pids->reserve(services.size());
    for (const auto& name : services) {
        if (const auto it = gServices.find(name); it != gServices.end()) {
            pids->push_back(it->second.pid);
        } else if (const auto cit = gClients.find(name); cit != gClients.end()) {
            pids->push_back(cit->second.pid);
        } else {
            pids->push_back(-1);
        }
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Servicetracker::isServiceB(const std::string& serviceName, bool* isServiceB) {
    std::lock_guard lock(gLock);
    const auto it = gServices.find(serviceName);
    if (it == gServices.end()) {
        return notAvailable();
    }
    *isServiceB = it->second.serviceB;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Servicetracker::getServiceBCount(std::vector<ServiceRecord>* services,
                                                    int32_t* count) {
    std::lock_guard lock(gLock);
    services->clear();
    for (const auto& [_, rec] : gServices) {
        if (rec.serviceB) {
            services->push_back(rec);
        }
    }
    *count = static_cast<int32_t>(services->size());
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Servicetracker::getRunningServicePid(std::vector<int32_t>* pids) {
    std::lock_guard lock(gLock);
    pids->clear();
    pids->reserve(gServices.size());
    for (const auto& [_, rec] : gServices) {
        if (rec.pid > 0) {
            pids->push_back(rec.pid);
        }
    }
    return ndk::ScopedAStatus::ok();
}

}  // namespace aidl::vendor::qti::hardware::servicetrackeraidl::implementation
