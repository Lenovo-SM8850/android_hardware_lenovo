// SPDX-License-Identifier: Apache-2.0

#define LOG_TAG "QCOM-qpt"

#include <android-base/unique_fd.h>
#include <dirent.h>
#include <fcntl.h>
#include <log/log.h>
#include <regex.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using android::base::unique_fd;

namespace {

constexpr unsigned long kError = ULONG_MAX;
constexpr int kMaxSamples = 600;
std::atomic<unsigned int> interval{5};
std::mutex rootLock;
std::string rootName;

struct Sample {
    unsigned long power;
    unsigned long energy;
};

struct Rail {
    std::string name;
    unique_fd power;
    unique_fd energy;
    std::vector<Sample> samples;
    size_t next = 0;
    size_t used = 0;

    void append(Sample value) {
        samples[next] = value;
        next = (next + 1) % samples.size();
        if (used < samples.size()) ++used;
    }

    const Sample& latest(size_t offset) const {
        return samples[(next + samples.size() - 1 - offset) % samples.size()];
    }
};

unsigned long readNumber(int fd) {
    char buffer[26];
    const ssize_t len = TEMP_FAILURE_RETRY(pread(fd, buffer, sizeof(buffer) - 1, 0));
    if (len <= 0) return kError;
    buffer[len] = 0;
    char* end;
    const auto value = strtoul(buffer, &end, 10);
    return end == buffer ? kError : value;
}

}  // namespace

struct sysfs_handler {
    std::vector<Rail> rails;
    std::vector<const char*> names;
    std::string root;

    const Rail* find(const char* name) const {
        if (!name) return nullptr;
        for (const auto& rail : rails) {
            if (rail.name == name) return &rail;
        }
        return nullptr;
    }
};

extern "C" {

sysfs_handler* sysfs_create(int, unsigned int, const char*) {
    std::unique_ptr<DIR, decltype(&closedir)> dir(opendir("/sys/class/powercap"), closedir);
    if (!dir) return nullptr;
    auto handle = std::make_unique<sysfs_handler>();
    while (auto* item = readdir(dir.get())) {
        if (strncmp(item->d_name, "qpt:", 4)) continue;
        const std::string path = std::string(item->d_name) + "/";
        auto openNode = [&](const char* field) {
            return unique_fd(openat(dirfd(dir.get()), (path + field).c_str(), O_RDONLY | O_CLOEXEC));
        };
        auto name = openNode("name");
        if (name.get() < 0) continue;
        char buffer[256];
        const ssize_t n = TEMP_FAILURE_RETRY(read(name.get(), buffer, sizeof(buffer) - 1));
        if (n <= 0) continue;
        buffer[n] = 0;
        buffer[strcspn(buffer, " \r\n\t")] = 0;
        Rail rail;
        rail.name = buffer;
        rail.power = openNode("power_uw");
        rail.energy = openNode("energy_uj");
        if (rail.name.empty() || rail.power.get() < 0 || rail.energy.get() < 0) continue;
        if (path == "qpt:0/") handle->root = rail.name;
        handle->rails.push_back(std::move(rail));
    }
    if (handle->rails.empty()) return nullptr;
    std::reverse(handle->rails.begin(), handle->rails.end());
    for (const auto& rail : handle->rails) handle->names.push_back(rail.name.c_str());
    {
        std::lock_guard lock(rootLock);
        if (rootName.empty() && !handle->root.empty()) rootName = handle->root;
    }
    return handle.release();
}

void sysfs_destroy(sysfs_handler* handle) {
    delete handle;
}

const char* get_root_name() {
    std::lock_guard lock(rootLock);
    return rootName.empty() ? nullptr : rootName.c_str();
}

const char** sysfs_get_available_qpt_names(sysfs_handler* handle, int* count) {
    if (!count) return nullptr;
    *count = handle ? static_cast<int>(handle->names.size()) : 0;
    return handle ? handle->names.data() : nullptr;
}

int sysfs_for_each(sysfs_handler* handle, int (*callback)(const char*, void*), void* cookie) {
    if (!handle || !callback) return -1;
    for (const auto& rail : handle->rails) callback(rail.name.c_str(), cookie);
    return 0;
}

unsigned long sysfs_power_uw_get(sysfs_handler* handle, const char* name) {
    const auto* rail = handle ? handle->find(name) : nullptr;
    return rail ? readNumber(rail->power.get()) : kError;
}

unsigned long sysfs_energy_uj_get(sysfs_handler* handle, const char* name) {
    const auto* rail = handle ? handle->find(name) : nullptr;
    return rail ? readNumber(rail->energy.get()) : kError;
}

}  // extern "C"

struct telemetry_handler {
    std::unique_ptr<sysfs_handler> sysfs;
    std::vector<std::string> filter;
    int capacity;
    std::mutex mutex;
    std::condition_variable wake;
    bool stopping = false;
    std::thread worker;

    void sample() {
        std::unique_lock lock(mutex);
        while (!wake.wait_for(lock, std::chrono::seconds(interval.load()), [this] { return stopping; })) {
            for (auto it = sysfs->rails.rbegin(); it != sysfs->rails.rend(); ++it) {
                auto& rail = *it;
                lock.unlock();
                const auto power = readNumber(rail.power.get());
                const auto energy = readNumber(rail.energy.get());
                lock.lock();
                if (stopping) return;
                if (power == kError || energy == kError) continue;
                rail.append({power, energy});
            }
        }
    }

    bool matches(const char* pattern, const std::string& name) const {
        if (!pattern || name == pattern) return true;
        if (!filter.empty() && std::find(filter.begin(), filter.end(), name) == filter.end()) {
            return false;
        }
        regex_t regex;
        if (regcomp(&regex, pattern, REG_NOSUB)) return false;
        const bool match = regexec(&regex, name.c_str(), 0, nullptr, 0) == 0;
        regfree(&regex);
        return match;
    }

    unsigned long delta(const char* pattern, int count) const {
        if (count < 0 || count >= capacity) return kError;
        unsigned long total = 0;
        for (const auto& rail : sysfs->rails) {
            if (!rail.used || !matches(pattern, rail.name)) continue;
            const auto depth = std::min(rail.used - 1, static_cast<size_t>(count));
            for (size_t i = 0; i < depth; ++i) {
                const auto newer = rail.latest(i).energy;
                const auto older = rail.latest(i + 1).energy;
                if (newer < older) break;
                total += newer - older;
            }
        }
        return total;
    }

    int percent(const char* name, int count, bool average) const {
        if (!name || count <= 0 || count >= capacity) return -1;
        const char* root = sysfs->root.empty() ? nullptr : sysfs->root.c_str();
        unsigned long part = delta(name, count);
        unsigned long whole = delta(root, count);
        if (average) {
            part /= count;
            whole /= count;
        }
        if (part > whole) return -1;
        if (!whole) return 0;
        return static_cast<int>((static_cast<__uint128_t>(part) * 10000) / whole);
    }

    ~telemetry_handler() {
        {
            std::lock_guard lock(mutex);
            stopping = true;
        }
        wake.notify_one();
        if (worker.joinable()) worker.join();
    }
};

extern "C" {

telemetry_handler* telemetry_create(int capacity, int mode, unsigned int flags, const char* name) {
    if (capacity <= 0 || capacity > kMaxSamples) return nullptr;
    auto handle = std::make_unique<telemetry_handler>();
    handle->sysfs.reset(sysfs_create(mode, flags, name));
    if (!handle->sysfs) return nullptr;
    handle->capacity = capacity;
    for (auto& rail : handle->sysfs->rails) rail.samples.resize(capacity);
    handle->worker = std::thread(&telemetry_handler::sample, handle.get());
    return handle.release();
}

void telemetry_destroy(telemetry_handler* handle) {
    delete handle;
}

void set_sampling_rate(unsigned int seconds) {
    if (seconds >= 1 && seconds <= 300) interval = seconds;
}

void set_filter_qpt_names(telemetry_handler* handle, int count, const char** names) {
    if (!handle || !names || count < 1) return;
    std::lock_guard lock(handle->mutex);
    handle->filter.clear();
    for (int i = 0; i < count; ++i) {
        if (names[i]) handle->filter.emplace_back(names[i]);
    }
}

const char** get_available_qpt_names(telemetry_handler* handle, int* count) {
    return sysfs_get_available_qpt_names(handle ? handle->sysfs.get() : nullptr, count);
}

unsigned long get_raw_average_power_uw(telemetry_handler* handle, const char* name, int count) {
    if (!handle || count > handle->capacity) return kError;
    if (count <= 0) return 0;
    std::lock_guard lock(handle->mutex);
    unsigned long total = 0;
    size_t divisor = 0;
    const auto& rails = handle->sysfs->rails;
    for (auto it = rails.rbegin(); it != rails.rend(); ++it) {
        const auto& rail = *it;
        if (!handle->matches(name, rail.name)) continue;
        divisor = count;
        // Unfilled slots shorten the averaging window during startup.
        for (size_t i = 0; i < divisor; ++i) {
            if (i < rail.used) total += rail.latest(i).power;
            else --divisor;
        }
    }
    return divisor ? total / divisor : 0;
}

unsigned long get_delta_energy_uj(telemetry_handler* handle, const char* name, int count) {
    if (!handle) return kError;
    std::lock_guard lock(handle->mutex);
    return handle->delta(name, count);
}

unsigned long get_average_power_uw(telemetry_handler* handle, const char* name, int count) {
    if (count <= 0) return kError;
    const auto energy = get_delta_energy_uj(handle, name, count);
    return energy == kError ? kError : energy / count;
}

unsigned long get_total_energy_uj(telemetry_handler* handle, const char* name) {
    if (!handle) return kError;
    std::lock_guard lock(handle->mutex);
    unsigned long total = 0;
    for (const auto& rail : handle->sysfs->rails) {
        if (rail.used && handle->matches(name, rail.name)) total += rail.latest(0).energy;
    }
    return total;
}

int get_percent_average_power(telemetry_handler* handle, const char* name, int count) {
    if (!handle) return -1;
    std::lock_guard lock(handle->mutex);
    return handle->percent(name, count, true);
}

int get_percent_delta_energy(telemetry_handler* handle, const char* name, int count) {
    if (!handle) return -1;
    std::lock_guard lock(handle->mutex);
    return handle->percent(name, count, false);
}

void dump_telemetry_data(telemetry_handler* handle) {
    if (!handle) return;
    std::lock_guard lock(handle->mutex);
    for (const auto& rail : handle->sysfs->rails) {
        for (size_t i = 0; i < rail.used; ++i) {
            const auto& sample = rail.latest(i);
            ALOGD("%s[%zu] power_uw=%lu energy_uj=%lu", rail.name.c_str(), i, sample.power,
                  sample.energy);
        }
    }
}

}  // extern "C"
