// SPDX-License-Identifier: Apache-2.0

#include "mdm_detect.h"
#include "pm-service.h"

#include <android/log.h>
#include <cutils/properties.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

enum { MAX_CLIENTS = 2 };

static const char kLogTag[] = "PerMgrProxy";
// A registered callback can run while main is returning after a later registration failure.
static uint32_t client_cookies[MAX_CLIENTS];
static void *client_handles[MAX_CLIENTS];

static void pm_proxy_event_notifier(void *cookie, enum pm_event event) {
    const uint32_t slot = *(const uint32_t *)cookie;
    if (slot >= MAX_CLIENTS) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "Invalid client cookie received");
        return;
    }
    pm_client_event_acknowledge(client_handles[slot], event);
}

int main(int argc __attribute__((unused)), char **argv __attribute__((unused))) {
    struct dev_info info = {0};
    char baseband[PROPERTY_VALUE_MAX] = {0};
    enum pm_event state = PM_EVENT_GOING_OFFLINE;

    __android_log_print(ANDROID_LOG_ERROR, kLogTag, "Starting pm-proxy service");
    if (get_system_info(&info) != 0) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "Failed to get device configuration");
        return 1;
    }

    property_get("ro.baseband", baseband, "");
    if (info.num_modems == 0 &&
        !(baseband[0] == 'a' && baseband[1] == 'p' && baseband[2] == 'q')) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "No modem is available");
        return 1;
    }

    int slot = 0;
    for (int i = 0; i < info.num_modems; ++i) {
        const int32_t type = info.mdm_list[i].type;
        if (type != MDM_TYPE_EXTERNAL && type != MDM_TYPE_INTERNAL) {
            continue;
        }
        if (slot >= MAX_CLIENTS) {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                                "Already voted for max supported modems");
            continue;
        }

        const char *name = info.mdm_list[i].mdm_name;
        if (strncmp(name, "SDX50M", 6) == 0) {
            continue;
        }

        // Keep the fatal slot check at the registration boundary.
        const uint32_t index = (uint32_t)*(volatile const int *)&slot;
        client_cookies[index] = index;
        if (pm_client_register(pm_proxy_event_notifier, &client_cookies[index], name,
                               "PM-PROXY-THREAD", &state, &client_handles[index]) != 0) {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag, "pm_client_register_failed for %s", name);
            return 1;
        }
        __android_log_print(ANDROID_LOG_INFO, kLogTag, "Casting proxy vote for %s", name);
        if (pm_client_connect(client_handles[index]) != 0) {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag, "pm-proxy-thead vote fail for %s", name);
        } else {
            __android_log_print(ANDROID_LOG_INFO, kLogTag,
                                "pm-proxy-thread vote successful for %s", name);
        }
        ++slot;
    }

    for (;;) {
        sleep(500000);
    }
}
