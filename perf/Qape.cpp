// SPDX-License-Identifier: Apache-2.0

#include <libxml/parser.h>
#include <libxml/tree.h>
#include <sys/inotify.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

struct PolicyStruct {
    int type;
    char** values;
    int count;
};

static_assert(sizeof(PolicyStruct) == 24);
static_assert(offsetof(PolicyStruct, values) == 8);
static_assert(offsetof(PolicyStruct, count) == 16);

namespace {

constexpr char kDirectory[] = "/data/vendor/perfd/";
constexpr char kFile[] = "policy_file.xml";
constexpr PolicyStruct kEmptyPolicy{1, nullptr, 0};
constexpr int kLaunch[] = {
        0x40c00000, 1,        0x40804000, 0xfff,    0x40804100, 0xfff,
        0x40804200, 0xfff,    0x40800000, 0xfff,    0x40800100, 0xfff,
        0x40800200, 0xfff,    0x41848000, 0x104410, 0x41844000, 0x104410,
        0x40400000, 1,        0x42c10000, 1,        0x43488000, 0x30d400,
        0x43458000, 0x193138, 0x4281c000, 0x7d0,
};
constexpr int kScroll[] = {
        0x4303c000, 0xa6428, 0x40800000, 0x3e8,   0x40800100, 0x3e8,
        0x40800200, 0x3e8,   0x40c00000, 2,       0x43458000, 0xd2f00,
        0x40c74000, 0xff,    0x40408000, 0x63,    0x41000000, 3,
};

template <size_t N>
int copyResources(const int (&resources)[N], int*& out) {
    out = static_cast<int*>(malloc(sizeof(resources)));
    if (!out) return -1;
    memcpy(out, resources, sizeof(resources));
    return N;
}

void release(PolicyStruct& policy) {
    for (int i = 0; i < policy.count; ++i) free(policy.values[i]);
    delete[] policy.values;
    policy.values = nullptr;
    policy.count = 0;
}

bool named(xmlNodePtr node, const char* name) {
    return node && node->type == XML_ELEMENT_NODE &&
           xmlStrEqual(node->name, reinterpret_cast<const xmlChar*>(name));
}

using Callback = void (*)(int);

class PolicyWatcher {
  public:
    ~PolicyWatcher() {
        stopped_ = true;
        if (worker_.joinable()) worker_.join();
    }

    void watch(const char* directory, Callback callback) {
        if (!directory || !callback) return;
        std::lock_guard lock(mutex_);
        if (worker_.joinable()) {
            callback_ = callback;
            return;
        }
        const int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        if (fd < 0) return;
        if (inotify_add_watch(fd, directory, IN_CLOSE_WRITE | IN_DELETE) < 0) {
            close(fd);
            return;
        }
        callback_ = callback;
        worker_ = std::thread([this, fd] {
            alignas(inotify_event) char buffer[4096];
            while (!stopped_) {
                const ssize_t n = read(fd, buffer, sizeof(buffer));
                if (n < 0 && errno == EINTR) continue;
                if (n < 0 && errno != EAGAIN) break;
                if (n <= 0) {
                    sleep(1);
                    continue;
                }
                for (ssize_t pos = 0; pos < n;) {
                    const auto* event = reinterpret_cast<const inotify_event*>(buffer + pos);
                    if ((event->mask & (IN_CLOSE_WRITE | IN_DELETE)) && event->len &&
                        !strcmp(event->name, kFile)) {
                        callback_.load()(0);
                    }
                    pos += sizeof(*event) + event->len;
                }
            }
            close(fd);
        });
    }

  private:
    std::mutex mutex_;
    std::thread worker_;
    std::atomic<bool> stopped_{false};
    std::atomic<Callback> callback_{nullptr};
};

std::mutex policyMutex;
PolicyStruct policy = kEmptyPolicy;
PolicyWatcher watcher;

}  // namespace

extern "C" {

int oem_scenario_support(std::string, std::string) {
    return 1;
}

int oem_start_scenario(std::string, std::string scenario, int*& out) {
    if (scenario == "launch") return copyResources(kLaunch, out);
    if (scenario == "scroll") return copyResources(kScroll, out);
    return 0;
}

int oem_stop_scenario(std::string, std::string) {
    return 0;
}

PolicyStruct parsePolicyFile(const char* path) {
    if (!path) return kEmptyPolicy;
    std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc(
            xmlReadFile(path, nullptr, XML_PARSE_NONET), xmlFreeDoc);
    if (!doc) return kEmptyPolicy;
    auto* root = xmlDocGetRootElement(doc.get());
    if (!named(root, "QapePolicyConfigs")) return kEmptyPolicy;

    PolicyStruct result = kEmptyPolicy;
    std::vector<std::string> entries;
    for (auto* node = root->children; node; node = node->next) {
        if (named(node, "QapePolicyType")) {
            auto* value = xmlNodeGetContent(node);
            if (value) result.type = atoi(reinterpret_cast<const char*>(value));
            xmlFree(value);
        } else if (named(node, "QapePolicyPackages")) {
            for (auto* item = node->children; item; item = item->next) {
                if (!named(item, "Package")) continue;
                auto* name = xmlGetProp(item, BAD_CAST "Name");
                auto* hash = xmlGetProp(item, BAD_CAST "CertificateHash");
                std::string entry = "package_name=";
                if (name) entry += reinterpret_cast<const char*>(name);
                if (hash) {
                    entry += "&certificate_hash=";
                    entry += reinterpret_cast<const char*>(hash);
                }
                xmlFree(name);
                xmlFree(hash);
                entries.push_back(std::move(entry));
            }
        }
    }
    if (!entries.empty()) {
        result.values = new char*[entries.size()];
        for (const auto& entry : entries) {
            auto* value = strdup(entry.c_str());
            if (!value) {
                release(result);
                return kEmptyPolicy;
            }
            result.values[result.count++] = value;
        }
    }
    return result;
}

PolicyStruct* oem_get_policy(int mode) {
    std::lock_guard lock(policyMutex);
    if (mode == 0) {
        release(policy);
        policy = parsePolicyFile("/data/vendor/perfd/policy_file.xml");
    }
    return &policy;
}

void oem_free_policy(PolicyStruct* value) {
    if (!value) return;
    std::lock_guard lock(policyMutex);
    release(*value);
}

void oem_monitor_policy_file(const char* directory, Callback callback) {
    watcher.watch(directory, callback);
}

void oem_register_policy_update_callback(Callback callback) {
    watcher.watch(kDirectory, callback);
}

}  // extern "C"
