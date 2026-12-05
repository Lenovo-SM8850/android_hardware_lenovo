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

#if defined(USE_ADSP) && !defined(USE_CDSP) && !defined(USE_SSC)
#define DSP_NAME "adsp"
#define LISTENER_NAME "libadsp_default_listener.so"
#define DOMAIN_TYPE 2
#define LISTENER_RETRY_MS 25
#elif defined(USE_CDSP) && !defined(USE_ADSP) && !defined(USE_SSC)
#define DSP_NAME "cdsp"
#define LISTENER_NAME "libcdsp_default_listener.so"
#define DOMAIN_TYPE 1
#define LISTENER_RETRY_MS 100
#elif defined(USE_SSC) && !defined(USE_ADSP) && !defined(USE_CDSP)
#define LISTENER_NAME "libadsp_default_listener.so"
#define DOMAIN_TYPE 2
#define LISTENER_RETRY_MS 25
#else
#error "Define exactly one of USE_ADSP, USE_CDSP or USE_SSC"
#endif

#if defined(USE_SSC)
#define LOG_INFO(...) __android_log_print(ANDROID_LOG_INFO, "sscrpcd", __VA_ARGS__)
#define LOG_ERROR(...) __android_log_print(ANDROID_LOG_ERROR, "sscrpcd", __VA_ARGS__)
#else
extern const char *__progname;

#define LOG_DEBUG(...) __android_log_print(ANDROID_LOG_DEBUG, __progname, __VA_ARGS__)
#define LOG_ERROR(...) __android_log_print(ANDROID_LOG_ERROR, __progname, __VA_ARGS__)
#endif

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

#if defined(USE_SSC)
enum {
    DSPRPC_CONTROL_WAKELOCK = 3,
    WAKELOCK_UNSUPPORTED = 0x6c,
};

// Wake-lock request 3 carries one 4-byte enable field.
struct remote_rpc_control_wakelock {
    uint32_t enable;
};

_Static_assert(sizeof(struct remote_rpc_control_wakelock) == 4, "wake-lock request size");
_Static_assert(offsetof(struct remote_rpc_control_wakelock, enable) == 0, "wake-lock enable offset");

typedef int (*remote_handle_control_t)(uint32_t request, void *data, uint32_t size);

static int request_fastrpc_wakelock(void *listener) {
    struct remote_rpc_control_wakelock request = {.enable = 1};
    remote_handle_control_t control =
            (remote_handle_control_t)dlsym(listener, "remote_handle_control");
    if (control == NULL) {
        LOG_ERROR("unable to find remote_handle_control, %s", dlerror());
        return 1;
    }

    int status = control(DSPRPC_CONTROL_WAKELOCK, &request, sizeof(request));
    if (status == WAKELOCK_UNSUPPORTED) {
        LOG_ERROR("fastrpc wakelock request is not supported");
        return 0;
    }
    if (status != 0) {
        LOG_ERROR("failed to enable fastrpc wake-lock control, %x", (unsigned int)status);
    }
    return status;
}

static void probe_ssc_domains(void) {
    void *listener = dlopen(LISTENER_NAME, RTLD_NOW);
    if (listener == NULL) {
        LOG_ERROR("fail to open %s due to %s", LISTENER_NAME, dlerror());
        return;
    }

    remote_system_request_t request_domains =
            (remote_system_request_t)dlsym(listener, "remote_system_request");
    DIR *fastrpc_dir;
    if (request_domains == NULL || (fastrpc_dir = opendir("/sys/kernel/fastrpc")) == NULL) {
        LOG_ERROR("no remote_system_request symbol, error %s", dlerror());
        if (dlclose(listener) != 0) {
            LOG_ERROR("dlclose failed");
        }
        return;
    }
    closedir(fastrpc_dir);

    const char *probe_error;
    struct system_req_payload request = {0};
    for (;;) {
        if (request_domains(&request) == AEE_EUNSUPPORTED) {
            LOG_ERROR("Failed to get domains num");
            break;
        }

        const int32_t count = request.count;
        if (count == 0) {
            LOG_ERROR("No domains available to attach. Retry query after 25 ms...");
            usleep(DOMAIN_RETRY_MS * 1000);
            continue;
        }

        request.domains = calloc((size_t)count, sizeof(*request.domains));
        if (request.domains == NULL) {
            probe_error = "Failed to allocate memory for domains";
            goto report_probe_failure;
        }
        request.cap = count;
        request.flags |= DOMAIN_TYPE;
        while (request_domains(&request) == 0) {
            if (request.domains[0].type == DOMAIN_TYPE && request.domains[0].up != 0) {
                free(request.domains);
                goto close_probe;
            }
            memset(request.domains, 0, (size_t)count * sizeof(*request.domains));
            LOG_ERROR("Domain type %d is not up, retry query after 25ms...", DOMAIN_TYPE);
            usleep(DOMAIN_RETRY_MS * 1000);
        }

        LOG_ERROR("Failed to get domains info");
        request.count = 0;
        free(request.domains);
    }

close_probe:
    if (dlclose(listener) == 0) {
        return;
    }
    probe_error = "dlclose failed";
report_probe_failure:
    LOG_ERROR("%s", probe_error);
}

int main(int argc, char *argv[]) {
    probe_ssc_domains();

    // Keep HIDL loaded for all listener attempts.
    if (dlopen("libhidlbase.so", RTLD_NOW) == NULL) {
        LOG_ERROR("libhidlbase dlopen failed");
        return 0;
    }

    LOG_INFO("sscrpcd daemon starting for %s", argv[1]);
    for (;;) {
        void *listener = dlopen(LISTENER_NAME, RTLD_NOW);
        if (listener == NULL) {
            LOG_ERROR("fail to open %s due to %s", LISTENER_NAME, dlerror());
        } else {
            dsp_default_listener_start_t listener_start =
                    (dsp_default_listener_start_t)dlsym(listener, "adsp_default_listener_start");
            if (listener_start != NULL) {
                int status = request_fastrpc_wakelock(listener);
                if (status != 0) {
                    LOG_ERROR("request_fastrpc_wakelock failed with, %x", (unsigned int)status);
                }
                listener_start(argc, argv);
                LOG_ERROR("listener_start exit");
            }
            if (dlclose(listener) != 0) {
                LOG_ERROR("dlclose failed");
            }
        }
        usleep(LISTENER_RETRY_MS * 1000);
    }
}
#else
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
#endif
