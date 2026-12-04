// Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
// SPDX-License-Identifier: BSD-3-Clause-Clear

#include <dirent.h>
#include <dlfcn.h>
#include <log/log.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if defined(USE_ADSP) && !defined(USE_CDSP)
#define DSP_NAME "adsp"
#define LISTENER_NAME "libadsp_default_listener.so"
#define DOMAIN_TYPE 2
#define LISTENER_RETRY_MS 25
#elif defined(USE_CDSP) && !defined(USE_ADSP)
#define DSP_NAME "cdsp"
#define LISTENER_NAME "libcdsp_default_listener.so"
#define DOMAIN_TYPE 1
#define LISTENER_RETRY_MS 100
#else
#error "Define exactly one of USE_ADSP or USE_CDSP"
#endif

extern const char *__progname;

#define LOG_DEBUG(...) __android_log_print(ANDROID_LOG_DEBUG, __progname, __VA_ARGS__)
#define LOG_ERROR(...) __android_log_print(ANDROID_LOG_ERROR, __progname, __VA_ARGS__)

enum {
    AEE_ENOMEMORY = 2,
    AEE_EUNABLETOLOAD = 6,
    AEE_EUNSUPPORTED = 0x14,
    AEE_ECONNREFUSED = 0x72,
    DOMAIN_RETRY_MS = 25,
};

// Each domain record spans 0x60 bytes with type and up at offsets 0x28 and 0x2c.
struct fastrpc_domain {
    unsigned char unknown_prefix[0x28];
    uint32_t type;
    uint32_t up;
    unsigned char unknown_suffix[0x30];
};

// The request spans 32 bytes with fields at offsets 0x08, 0x10, 0x14 and 0x18.
struct system_req_payload {
    unsigned char unknown_prefix[0x08];
    struct fastrpc_domain *domains;
    int32_t cap;
    int32_t count;
    uint64_t flags;
};

_Static_assert(sizeof(struct fastrpc_domain) == 0x60, "domain size");
_Static_assert(offsetof(struct fastrpc_domain, type) == 0x28, "domain type offset");
_Static_assert(offsetof(struct fastrpc_domain, up) == 0x2c, "domain up offset");
_Static_assert(sizeof(struct system_req_payload) == 32, "request size");
_Static_assert(offsetof(struct system_req_payload, domains) == 0x08, "request domains offset");
_Static_assert(offsetof(struct system_req_payload, cap) == 0x10, "request capacity offset");
_Static_assert(offsetof(struct system_req_payload, count) == 0x14, "request count offset");
_Static_assert(offsetof(struct system_req_payload, flags) == 0x18, "request flags offset");

typedef int (*remote_system_request_t)(struct system_req_payload *request);
typedef int (*dsp_default_listener_start_t)(int argc, char *argv[]);

int main(int argc, char *argv[]) {
    int status = 0;
    const char *load_error = "Failed to load";

    LOG_ERROR(DSP_NAME " daemon starting");
    void *hidl = dlopen("libhidlbase.so", RTLD_NOW);
    if (hidl == NULL) {
        goto out;
    }

    LOG_DEBUG("Loading %s for the domain query", LISTENER_NAME);
    void *listener = dlopen(LISTENER_NAME, RTLD_NOW);
    if (listener == NULL) {
        goto load_failed;
    }
    LOG_DEBUG("Loaded %s for the domain query", LISTENER_NAME);

    remote_system_request_t request_domains =
            (remote_system_request_t)dlsym(listener, "remote_system_request");
    const char *probe_close_error;
    DIR *fastrpc_dir;
    if (request_domains == NULL || (fastrpc_dir = opendir("/sys/kernel/fastrpc")) == NULL) {
        LOG_ERROR("FastRPC domain query unavailable: %s", dlerror());
        probe_close_error = "Listener close failed after skipping the domain query";
        goto close_probe;
    }
    closedir(fastrpc_dir);

    struct system_req_payload request = {0};
    for (;;) {
        if (request_domains(&request) == AEE_EUNSUPPORTED) {
            LOG_ERROR("Failed to query the FastRPC domain count");
            probe_close_error = "Listener close failed after the unsupported domain query";
            break;
        }

        const int32_t count = request.count;
        const char *retry_reason = "No domains available to attach";
        if (count != 0) {
            LOG_DEBUG("Allocating FastRPC domain records");
            request.domains = calloc((size_t)count, sizeof(*request.domains));
            if (request.domains == NULL) {
                status = AEE_ENOMEMORY;
                LOG_ERROR("FastRPC domain allocation failed (0x%x)", (unsigned int)status);
                goto close_listener;
            }
            LOG_DEBUG("Allocated FastRPC domain records");

            request.cap = count;
            request.flags |= DOMAIN_TYPE;
            while (request_domains(&request) == 0 && request.domains != NULL) {
                if (request.domains[0].type == DOMAIN_TYPE && request.domains[0].up != 0) {
                    free(request.domains);
                    probe_close_error = "Listener close failed after the domain became ready";
                    goto close_probe;
                }
                memset(request.domains, 0, (size_t)count * sizeof(*request.domains));
                LOG_ERROR("Domain type %d is not up. Retrying after %d ms",
                          DOMAIN_TYPE, DOMAIN_RETRY_MS);
                usleep(DOMAIN_RETRY_MS * 1000);
            }

            request.cap = 0;
            request.count = 0;
            if (request.domains != NULL) {
                free(request.domains);
                request.domains = NULL;
            }
            retry_reason = "Failed to query FastRPC domain records";
        }
        LOG_ERROR("%s. Retrying after %d ms", retry_reason, DOMAIN_RETRY_MS);
        usleep(DOMAIN_RETRY_MS * 1000);
    }

close_probe:
    if (dlclose(listener) != 0) {
        LOG_ERROR("%s", probe_close_error);
    }

    LOG_DEBUG("Reopening %s for the listener", LISTENER_NAME);
    listener = dlopen(LISTENER_NAME, RTLD_NOW);
    if (listener == NULL) {
        load_error = "Failed to reopen";
        goto load_failed;
    }
    LOG_DEBUG("Reopened %s for the listener", LISTENER_NAME);

    for (;;) {
        dsp_default_listener_start_t listener_start =
                (dsp_default_listener_start_t)dlsym(listener, "adsp_default_listener_start");
        if (listener_start == NULL) {
            LOG_ERROR(DSP_NAME " daemon error %s", dlerror());
        } else {
            LOG_DEBUG("Calling the " DSP_NAME " listener");
            // The listener returns this when the FastRPC driver is disabled.
            if (listener_start(argc, argv) == AEE_ECONNREFUSED) {
                break;
            }
        }
        LOG_ERROR(DSP_NAME " daemon will restart after %d ms", LISTENER_RETRY_MS);
        usleep(LISTENER_RETRY_MS * 1000);
    }

    LOG_ERROR("fastRPC device driver is disabled, daemon exiting...");
    status = AEE_ECONNREFUSED;

close_listener:
    if (dlclose(listener) != 0) {
        LOG_ERROR("Listener close failed");
    }
    goto close_hidl;

load_failed:
    status = AEE_EUNABLETOLOAD;
    LOG_ERROR("%s %s (0x%x)", load_error, LISTENER_NAME, (unsigned int)status);

close_hidl:
    if (dlclose(hidl) != 0) {
        LOG_ERROR("libhidlbase close failed");
    }

out:
    LOG_ERROR(DSP_NAME " daemon exiting %x", (unsigned int)status);
    return status;
}
