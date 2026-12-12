// SPDX-License-Identifier: Apache-2.0

#define LOG_TAG "QConfig"

#include <aidl/vendor/qti/hardware/qconfig/BnQConfig.h>
#include <aidl/vendor/qti/hardware/qconfig/IQConfigListener.h>
#include <android-base/file.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <json/json.h>
#include <log/log.h>

#include <algorithm>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace aidl::vendor::qti::hardware::qconfig {
namespace {

using ::ndk::ScopedAStatus;
using Listener = std::shared_ptr<IQConfigListener>;
using Listeners = std::vector<Listener>;
using Parameters = std::vector<QConfigUserParam>;

struct Module {
    std::map<std::string, std::string> values;
    std::map<std::string, std::vector<QConfigPresetParam>> presets;
    Listeners listeners;
};

bool sameBinder(const Listener& a, const Listener& b) {
    return a->asBinder().get() == b->asBinder().get();
}

void notify(const Listener& listener, const std::string& name, ChangedType type,
            const Parameters& params) {
    if (params.empty()) return;
    auto status = listener->onConfigChanged(name, type, params);
    if (!status.isOk()) ALOGW("Listener for %s failed: %d", name.c_str(), status.getStatus());
}

}  // namespace

class QConfig final : public BnQConfig {
  public:
    QConfig() {
        std::string json;
        if (!::android::base::ReadFileToString("/vendor/etc/qconfigpresets.json", &json)) return;
        Json::CharReaderBuilder builder;
        std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
        Json::Value root;
        std::string errors;
        if (!reader->parse(json.data(), json.data() + json.size(), &root, &errors) ||
            !root.isObject()) {
            ALOGE("Invalid presets: %s", errors.c_str());
            return;
        }
        for (const auto& name : root.getMemberNames()) {
            const auto& entry = root[name];
            if (!entry.isObject()) continue;
            auto& module = modules_[name];
            for (const auto& preset : entry["presets"]) {
                if (!preset.isObject() || !preset["id"].isConvertibleTo(Json::stringValue) ||
                    !preset["configs"].isObject()) continue;
                auto& params = module.presets[preset["id"].asString()];
                const auto& configs = preset["configs"];
                for (const auto& key : configs.getMemberNames()) {
                    if (!configs[key].isConvertibleTo(Json::stringValue)) continue;
                    QConfigPresetParam param;
                    param.key = key;
                    param.value = configs[key].asString();
                    params.push_back(std::move(param));
                }
            }
        }
    }

    ScopedAStatus addUserConfigListener(const std::vector<std::string>& names,
                                        const Listener& listener, Result* result) override {
        *result = Result::ERROR;
        if (!listener) return ScopedAStatus::ok();
        std::lock_guard lock(mutex_);
        *result = Result::UNCHANGED;
        for (const auto& name : names) {
            auto it = modules_.find(name);
            if (it == modules_.end()) continue;
            auto& listeners = it->second.listeners;
            if (std::none_of(listeners.begin(), listeners.end(),
                             [&](const auto& other) { return sameBinder(listener, other); })) {
                listeners.push_back(listener);
                *result = Result::OK;
            }
        }
        return ScopedAStatus::ok();
    }

    ScopedAStatus clearUserConfig(const std::string& name, const std::string& key,
                                  Result* result) override {
        Listeners listeners;
        {
            std::lock_guard lock(mutex_);
            auto it = modules_.find(name);
            if (it == modules_.end() || !it->second.values.erase(key)) {
                *result = Result::ERROR;
                return ScopedAStatus::ok();
            }
            listeners = it->second.listeners;
        }
        Parameters removed(1);
        removed.front().key = key;
        for (const auto& listener : listeners) notify(listener, name, ChangedType::REMOVE, removed);
        *result = Result::OK;
        return ScopedAStatus::ok();
    }

    ScopedAStatus getPresets(const std::string& name, const std::string& id,
                             std::vector<QConfigPresetParam>* presets, Result* result) override {
        std::lock_guard lock(mutex_);
        *result = Result::ERROR;
        auto module = modules_.find(name);
        if (module != modules_.end()) {
            const auto& entries = module->second.presets;
            auto it = entries.find(id);
            if (it != entries.end()) {
                *presets = it->second;
                *result = Result::OK;
            }
        }
        return ScopedAStatus::ok();
    }

    ScopedAStatus getUserConfigValue(const std::string& name, const std::string& key,
                                     QConfigPresetIdResult* result) override {
        std::lock_guard lock(mutex_);
        result->result = Result::ERROR;
        result->value.clear();
        auto module = modules_.find(name);
        if (module != modules_.end()) {
            const auto& values = module->second.values;
            auto it = values.find(key);
            if (it != values.end()) {
                result->result = Result::OK;
                result->value = it->second;
            }
        }
        return ScopedAStatus::ok();
    }

    ScopedAStatus removeUserConfigListener(const Listener& listener, Result* result) override {
        std::lock_guard lock(mutex_);
        *result = Result::ERROR;
        if (!listener) return ScopedAStatus::ok();
        for (auto& entry : modules_) {
            auto& listeners = entry.second.listeners;
            auto it = std::find_if(listeners.begin(), listeners.end(),
                                   [&](const auto& other) { return sameBinder(listener, other); });
            if (it != listeners.end()) {
                listeners.erase(it);
                *result = Result::OK;
            }
        }
        return ScopedAStatus::ok();
    }

    ScopedAStatus setUserConfigs(const std::string& name, const Parameters& params,
                                  Result* result) override {
        Parameters added, modified;
        Listeners listeners;
        {
            std::lock_guard lock(mutex_);
            auto& module = modules_[name];
            for (const auto& param : params) {
                auto [it, inserted] = module.values.try_emplace(param.key, param.value);
                if (inserted) {
                    added.push_back(param);
                } else if (it->second != param.value) {
                    it->second = param.value;
                    modified.push_back(param);
                }
            }
            listeners = module.listeners;
        }
        for (const auto& listener : listeners) {
            notify(listener, name, ChangedType::MODIFY, modified);
            notify(listener, name, ChangedType::ADD, added);
        }
        *result = Result::OK;
        return ScopedAStatus::ok();
    }

  private:
    std::mutex mutex_;
    std::map<std::string, Module> modules_;
};

}  // namespace aidl::vendor::qti::hardware::qconfig

int main() {
    using aidl::vendor::qti::hardware::qconfig::QConfig;
    ABinderProcess_setThreadPoolMaxThreadCount(10);
    const auto service = ndk::SharedRefBase::make<QConfig>();
    const std::string instance = std::string(QConfig::descriptor) + "/default";
    if (AServiceManager_addService(service->asBinder().get(), instance.c_str()) != STATUS_OK) {
        ALOGE("Failed to register %s", instance.c_str());
        return EXIT_FAILURE;
    }
    ABinderProcess_startThreadPool();
    ABinderProcess_joinThreadPool();
    return EXIT_FAILURE;
}
