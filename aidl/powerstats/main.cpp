// SPDX-License-Identifier: Apache-2.0

#include <aidl/android/hardware/power/stats/BnPowerStats.h>
#include <android-base/chrono_utils.h>
#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/parseint.h>
#include <android-base/strings.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

namespace {
using namespace aidl::android::hardware::power::stats;
using android::base::ReadFileToString;
using android::base::Trim;
using ndk::ScopedAStatus;
using std::string;
using std::vector;

constexpr char kPowercap[] = "/sys/class/powercap/";

int64_t readEnergy(const string& path) {
    string value;
    int64_t energy;
    if (!ReadFileToString(path, &value) || !android::base::ParseInt(Trim(value), &energy)) {
        return -1;
    }
    return energy;
}

template <typename T>
ScopedAStatus selectResults(const vector<int32_t>& ids, const vector<T>& samples, vector<T>* out) {
    if (ids.empty()) {
        *out = samples;
        return ScopedAStatus::ok();
    }
    for (int32_t id : ids) {
        if (id < 0 || static_cast<size_t>(id) >= samples.size()) {
            return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
        }
    }
    out->clear();
    out->reserve(ids.size());
    for (int32_t id : ids) out->push_back(samples[id]);
    return ScopedAStatus::ok();
}

class PowerStats final : public BnPowerStats {
  public:
    PowerStats() {
        vector<int> indices;
        std::error_code error;
        std::filesystem::directory_iterator it(kPowercap, error);
        for (; !error && it != std::filesystem::directory_iterator(); it.increment(error)) {
            const string node = it->path().filename();
            int index;
            if (android::base::StartsWith(node, "qpt:0:") &&
                android::base::ParseInt(node.substr(6), &index, 0)) {
                indices.push_back(index);
            }
        }
        if (error) LOG(ERROR) << "Cannot enumerate powercap: " << error.message();

        std::sort(indices.begin(), indices.end());
        int cpuOrdinal = 0;
        int otherOrdinal = 0;
        for (int index : indices) {
            const string path = string(kPowercap) + "qpt:0:" + std::to_string(index);
            string name;
            if (!ReadFileToString(path + "/name", &name)) continue;
            name = Trim(name);
            const bool cpu = android::base::StartsWith(name, "cpu-");
            const string subsystem = cpu             ? "CPU"
                                     : name == "gpu" ? "GPU"
                                     : name == "nsp" ? "NSP"
                                                     : "OTHER";
            EnergyConsumer consumer;
            consumer.id = consumers_.size();
            consumer.ordinal = cpu ? cpuOrdinal++ : otherOrdinal++;
            consumer.type = cpu ? EnergyConsumerType::CPU_CLUSTER : EnergyConsumerType::OTHER;
            consumer.name = name;
            consumers_.push_back(consumer);
            addChannel(path, name, subsystem);
        }
#ifdef LENOVO_SOC_METER
        // The aggregate meter must not count again as an energy consumer.
        const string path = string(kPowercap) + "qpt:0";
        string name;
        if (ReadFileToString(path + "/name", &name)) addChannel(path, Trim(name), "SOC");
#endif
    }

    ScopedAStatus getPowerEntityInfo(vector<PowerEntity>* out) override {
        out->clear();
        return ScopedAStatus::ok();
    }

    ScopedAStatus getStateResidency(const vector<int32_t>&,
                                    vector<StateResidencyResult>* out) override {
        out->clear();
        return ScopedAStatus::ok();
    }

    ScopedAStatus getEnergyConsumerInfo(vector<EnergyConsumer>* out) override {
        *out = consumers_;
        return ScopedAStatus::ok();
    }

    ScopedAStatus getEnergyConsumed(const vector<int32_t>& ids,
                                    vector<EnergyConsumerResult>* out) override {
        return selectResults(ids, sample<EnergyConsumerResult>(consumers_.size()), out);
    }

    ScopedAStatus getEnergyMeterInfo(vector<Channel>* out) override {
        *out = channels_;
        return ScopedAStatus::ok();
    }

    ScopedAStatus readEnergyMeter(const vector<int32_t>& ids,
                                  vector<EnergyMeasurement>* out) override {
        return selectResults(ids, sample<EnergyMeasurement>(channels_.size()), out);
    }

  private:
    void addChannel(const string& path, const string& name, const string& subsystem) {
        Channel channel;
        channel.id = channels_.size();
        channel.name = name;
        channel.subsystem = subsystem;
        channels_.push_back(channel);
        paths_.push_back(path + "/energy_uj");
    }

    template <typename T>
    vector<T> sample(size_t count) const {
        vector<T> samples(count);
        for (size_t i = 0; i < count; ++i) {
            auto& result = samples[i];
            result.id = i;
            result.timestampMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     android::base::boot_clock::now().time_since_epoch())
                                     .count();
            if constexpr (std::is_same_v<T, EnergyMeasurement>)
                result.durationMs = result.timestampMs;
            result.energyUWs = readEnergy(paths_[i]);
        }
        return samples;
    }

    vector<EnergyConsumer> consumers_;
    vector<Channel> channels_;
    vector<string> paths_;
};
}  // namespace

int main() {
    ABinderProcess_setThreadPoolMaxThreadCount(0);
    auto service = ndk::SharedRefBase::make<PowerStats>();
    const string instance = string(IPowerStats::descriptor) + "/default";
    CHECK_EQ(AServiceManager_addService(service->asBinder().get(), instance.c_str()), STATUS_OK);
    ABinderProcess_joinThreadPool();
    return EXIT_FAILURE;
}
