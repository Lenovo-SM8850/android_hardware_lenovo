// Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
// SPDX-License-Identifier: BSD-3-Clause-Clear

#define FARF_HIGH 1
#define VERIFY_PRINT_ERROR
#define __FILENAME__ LISTENER_SOURCE

#include "adsp_default_listener.h"
#include "AEEStdErr.h"
#include "HAP_farf.h"
#include "adsp_default_listener1.h"
#include "fastrpc_common.h"
#include "remote.h"
#include "verify.h"
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

#define LISTENER_SOURCE "vendor/qcom/proprietary/adsprpc/src/adsp_default_listener.c"
#define DOMAIN_SOURCE "vendor/qcom/proprietary/adsprpc/inc/fastrpc_common.h"
#define LOG_AT(file, line, format, ...) \
  __android_log_print(ANDROID_LOG_ERROR, __progname, file ":" #line ":" format, ##__VA_ARGS__)
#define CHECK(line, condition, error) \
  do { \
    if (!(condition)) { \
      nErr = (error); \
      LOG_AT(LISTENER_SOURCE, line, ":Error: 0x%x: " #condition "\n", nErr); \
      goto bail; \
    } \
  } while (0)
#define CHECK_RPC(line, condition) \
  do { \
    if (!(condition)) { \
      LOG_AT(LISTENER_SOURCE, line, ":error: 0x%x: " #condition "\n", nErr); \
      goto bail; \
    } \
  } while (0)

#define MAX_DOMAIN_URI_SIZE 12
#define ROOTPD_NAME "rootpd"
#define ATTACH_GUESTOS "attachguestos"
#define CREATE_STATICPD "createstaticpd:"
#define POLL_TIMEOUT (10 * 1000)
#define EVENT_BUF_LEN (1024 * (sizeof(struct inotify_event) + 16))

// Both listener variants wait on ADSP when using the domainless API.
_Static_assert(DEFAULT_DOMAIN_ID == ADSP_DOMAIN_ID, "legacy device domain");

static const domain_t supported_domains[] = {{ADSP_DOMAIN_ID, ADSP_DOMAIN},
                                             {MDSP_DOMAIN_ID, MDSP_DOMAIN},
                                             {SDSP_DOMAIN_ID, SDSP_DOMAIN},
                                             {CDSP_DOMAIN_ID, CDSP_DOMAIN},
                                             {CDSP1_DOMAIN_ID, CDSP1_DOMAIN}};

static const domain_t *get_domain_uri(int domain_id) {
  for (size_t i = 0; i < sizeof(supported_domains) / sizeof(supported_domains[0]); i++) {
    if (supported_domains[i].id == domain_id)
      return &supported_domains[i];
  }
  return NULL;
}

// Keep the bounded callers on the same overlap-safe libc entry point.
__attribute__((noinline)) static void std_memmove(char *dst, const char *src, int len) {
  if (len > 0)
    __builtin_memmove(dst, src, (size_t)len);
}

static int std_strlcpy(char *dst, const char *src, int size) {
  int len = (int)__builtin_strlen(src);
  if (size > 0) {
    int count = len < size - 1 ? len : size - 1;
    std_memmove(dst, src, count);
    dst[count] = '\0';
  }
  return len;
}

static int std_strlcat(char *dst, const char *src, int size) {
  int used = 0;
  while (used < size && dst[used])
    used++;

  int room = size - used;
  int len = (int)__builtin_strlen(src);
  if (room > 0) {
    int count = len < room - 1 ? len : room - 1;
    std_memmove(dst + used, src, count);
    dst[used + count] = '\0';
  }
  return used + len;
}

static int std_strncmp(const char *a, const char *b, int count) {
  for (int i = 0; i < count; i++) {
    int diff = (unsigned char)a[i] - (unsigned char)b[i];
    if (diff || !a[i])
      return diff;
  }
  return 0;
}

static int std_strcmp(const char *a, const char *b) {
  return std_strncmp(a, b, INT32_MAX);
}

__attribute__((noinline)) static const char *std_strstr(const char *text, const char *pattern) {
  if (!*pattern)
    return text;

  for (; *text; text++) {
    size_t i = 0;
    while (pattern[i] && text[i] == pattern[i])
      i++;
    if (!pattern[i])
      return text;
  }
  return NULL;
}

static int get_legacy_domain_from_name(const char *name, int mode) {
  // Match CDSP1 before CDSP since both accepted spellings are prefixes.
  static const int order[] = {ADSP_DOMAIN_ID, MDSP_DOMAIN_ID, SDSP_DOMAIN_ID,
                              CDSP1_DOMAIN_ID, CDSP_DOMAIN_ID};
  if (!name)
    return ADSP_DOMAIN_ID;

  if (mode == DOMAIN_NAME_STAND_ALONE) {
    for (size_t i = 0; i < sizeof(order) / sizeof(order[0]); i++) {
      int id = order[i];
      const char *prefix = supported_domains[id].uri + sizeof("&_dom=") - 1;
      if (!std_strncmp(name, prefix, id == CDSP1_DOMAIN_ID ? 5 : 4))
        return id;
    }
    LOG_AT(DOMAIN_SOURCE, 46, "Invalid domain name: %s\n", name);
    return INVALID_DOMAIN_ID;
  }

  if (mode != DOMAIN_NAME_IN_URI)
    return ADSP_DOMAIN_ID;

  for (size_t i = 0; i < sizeof(order) / sizeof(order[0]); i++) {
    int id = order[i];
    if (!std_strstr(name, supported_domains[id].uri))
      continue;

    const char *session_name = std_strstr(name, "&_session=");
    if (!session_name)
      return id;

    int32_t session = (int32_t)strtol(session_name + sizeof("&_session=") - 1, NULL, 10);
    if (session > 5) {
      LOG_AT(DOMAIN_SOURCE, 74, "Invalid domain uri: %s\n", name);
      return INVALID_DOMAIN_ID;
    }
    return id + 4 * session;
  }

  LOG_AT(DOMAIN_SOURCE, 63, "Invalid domain uri: %s\n", name);
  return INVALID_DOMAIN_ID;
}

static bool fastrpc_dev_exists(const char *dev_name) {
  struct stat buffer = {0};
  int len = snprintf(NULL, 0, "/dev/%s", dev_name) + 1;
  char *path = malloc((size_t)len);
  if (!path)
    return false;

  snprintf(path, (size_t)len, "/dev/%s", dev_name);
  int status = stat(path, &buffer);
  free(path);
  return status == 0;
}

static int fastrpc_wait_for_secure_device(int domain) {
  static const char *const device_names[] = {
      "fastrpc-adsp-secure", "fastrpc-mdsp-secure",
      "fastrpc-sdsp-secure", "fastrpc-cdsp-secure",
  };
  int base = domain % 4;
  // Negative remainders use the legacy fallback name, including its /dev/ prefix.
  const char *dev_name = base < 0 ? "/dev/fastrpc-adsp" : device_names[base];
  if (fastrpc_dev_exists(dev_name))
    return 0;

  int inotify_fd = inotify_init();
  if (inotify_fd < 0) {
    LOG_AT(LISTENER_SOURCE, 127, "Error: inotify_init failed, invalid fd errno = %s\n",
           strerror(errno));
    return AEE_EINVALIDFD;
  }

  int watch_fd = inotify_add_watch(inotify_fd, "/dev/", IN_CREATE);
  if (watch_fd < 0) {
    close(inotify_fd);
    LOG_AT(LISTENER_SOURCE, 134, "Error: inotify_add_watch failed, invalid fd errno = %s\n",
           strerror(errno));
    return AEE_EINVALIDFD;
  }

  int err = 0;
  struct pollfd pfd = {.fd = inotify_fd, .events = POLLIN};
  if (fastrpc_dev_exists(dev_name))
    goto bail;

  while (1) {
    _Alignas(struct inotify_event) char buffer[EVENT_BUF_LEN] = {0};
    int ret = poll(&pfd, 1, POLL_TIMEOUT);
    if (ret < 0) {
      LOG_AT(LISTENER_SOURCE, 152, "Error: %s: polling for event failed errno(%s)\n",
             __func__, strerror(errno));
      err = AEE_EPOLL;
      break;
    }
    if (ret == 0) {
      LOG_AT(LISTENER_SOURCE, 157, "Error: %s: Poll timeout\n", __func__);
      err = AEE_EPOLL;
      break;
    }

    // Reads from inotify return whole events.
    ssize_t len = read(inotify_fd, buffer, sizeof(buffer));
    if (len < 0) {
      LOG_AT(LISTENER_SOURCE, 164, "Error: %s: read failed, errno = %s\n",
             __func__, strerror(errno));
      err = AEE_EEVENTREAD;
      break;
    }

    for (char *ptr = buffer; ptr < buffer + len;) {
      struct inotify_event *event = (struct inotify_event *)ptr;
      if (event->wd == watch_fd && (event->mask & IN_CREATE) &&
          std_strcmp(dev_name, event->name) == 0)
        goto bail;
      ptr += sizeof(*event) + event->len;
    }
  }
bail:
  inotify_rm_watch(inotify_fd, watch_fd);
  close(inotify_fd);
  return err;
}

int adsp_default_listener_start(int argc, char *argv[]) {
  struct pollfd pfd = {0};
  eventfd_t event = 0;
  remote_handle64 event_fd = INVALID_HANDLE;
  // Legacy opens write the low word of the same all-ones handle storage.
  remote_handle64 fd = INVALID_HANDLE;
  remote_handle64 listener_fd = INVALID_HANDLE;
  bool listener1_opened = false;
  int nErr = AEE_SUCCESS, domain_id = INVALID_DOMAIN_ID;
  char *name = NULL;
  char *adsp_default_listener1_URI_domain = NULL;
  int adsp_default_listener1_URI_domain_len =
      strlen(adsp_default_listener1_URI) + MAX_DOMAIN_URI_SIZE;
  const domain_t *dsp_domain = NULL;
  int namelen = 0;
  char *eventfd_domain = NULL;
  int eventfdlen = 0;

  if (argc > 2) {
    CHECK(219, INVALID_DOMAIN_ID != (domain_id = get_legacy_domain_from_name(argv[2], DOMAIN_NAME_STAND_ALONE)),
          AEE_EINVALIDDOMAIN);
    CHECK(220, NULL != (dsp_domain = get_domain_uri(domain_id)), AEE_EINVALIDDOMAIN);
    CHECK(221, AEE_SUCCESS == (nErr = fastrpc_wait_for_secure_device(domain_id)), AEE_ECONNREFUSED);

    // Reserve room for the PD name and the domain suffix.
    namelen = strlen(ITRANSPORT_PREFIX CREATE_STATICPD) + strlen(argv[1]) +
              strlen(ADSP_DOMAIN);
    CHECK(224, NULL != (name = (char *)malloc((namelen + 1) * sizeof(char))), AEE_ENOMEMORY);
    if (!std_strncmp(argv[1], ROOTPD_NAME, strlen(argv[1]))) {
      std_strlcpy(name, ITRANSPORT_PREFIX ATTACH_GUESTOS,
                  strlen(ITRANSPORT_PREFIX ATTACH_GUESTOS) + 1);
    } else {
      std_strlcpy(name, ITRANSPORT_PREFIX CREATE_STATICPD,
                  strlen(ITRANSPORT_PREFIX CREATE_STATICPD) + 1);
      std_strlcat(name, argv[1],
                  strlen(ITRANSPORT_PREFIX CREATE_STATICPD) + strlen(argv[1]) + 1);
    }
    std_strlcat(name, dsp_domain->uri, namelen + 1);
    CHECK_RPC(238, AEE_SUCCESS == (nErr = remote_handle64_open(name, &fd)));
    goto start_listener;
  } else if (argc > 1) {
    domain_id = get_legacy_domain_from_name(argv[1], DOMAIN_NAME_IN_URI);
    // A domain URI is passed through to the provider with its session suffix.
    if (domain_id != INVALID_DOMAIN_ID) {
      CHECK(250, AEE_SUCCESS == (nErr = fastrpc_wait_for_secure_device(domain_id)), AEE_ECONNREFUSED);
      CHECK_RPC(251, AEE_SUCCESS == (nErr = remote_handle64_open(argv[1], &fd)));
      goto start_listener;
    }

    namelen = strlen(ITRANSPORT_PREFIX CREATE_STATICPD) + strlen(argv[1]);
    CHECK(257, NULL != (name = (char *)malloc((namelen + 1) * sizeof(char))), AEE_ENOMEMORY);
    std_strlcpy(name, ITRANSPORT_PREFIX CREATE_STATICPD,
                strlen(ITRANSPORT_PREFIX CREATE_STATICPD) + 1);
    std_strlcat(name, argv[1], namelen + 1);
  } else {
    namelen = strlen(ITRANSPORT_PREFIX ATTACH_GUESTOS);
    CHECK(265, NULL != (name = (char *)malloc((namelen + 1) * sizeof(char))), AEE_ENOMEMORY);
    std_strlcpy(name, ITRANSPORT_PREFIX ATTACH_GUESTOS,
                strlen(ITRANSPORT_PREFIX ATTACH_GUESTOS) + 1);
  }

  CHECK(268, AEE_SUCCESS == (nErr = fastrpc_wait_for_secure_device(DEFAULT_DOMAIN_ID)),
        AEE_ECONNREFUSED);
  CHECK_RPC(271, AEE_SUCCESS == (nErr = remote_handle_open(name, (remote_handle*)&fd)));

start_listener:
  CHECK(273, !setenv("ADSP_LISTENER_MEM_CACHE_SIZE", "1048576", 0), AEE_ESETENV);

  if (domain_id != INVALID_DOMAIN_ID) {
    CHECK(279, NULL != (adsp_default_listener1_URI_domain = (char *)malloc((adsp_default_listener1_URI_domain_len) * sizeof(char))),
          AEE_ENOMEMORY);
    CHECK(280, NULL != (dsp_domain = get_domain_uri(domain_id)), AEE_EINVALIDDOMAIN);
    nErr = snprintf(adsp_default_listener1_URI_domain,
                    adsp_default_listener1_URI_domain_len, "%s%s",
                    adsp_default_listener1_URI, dsp_domain->uri);
    if (nErr < 0) {
      LOG_AT(LISTENER_SOURCE, 284, "ERROR: %s: %d returned from snprintf\n", __func__, nErr);
      nErr = AEE_EFAILED;
      goto bail;
    }

    nErr = adsp_default_listener1_open(adsp_default_listener1_URI_domain, &listener_fd);
    if (nErr == AEE_SUCCESS) {
      listener1_opened = true;
      CHECK_RPC(295, 0 == (nErr = adsp_default_listener1_register(listener_fd)));
      goto start_poll;
    }
    CHECK_RPC(301, nErr != AEE_ECONNRESET);
  }

  CHECK_RPC(305, 0 == (nErr = remote_handle_open("adsp_default_listener", (remote_handle*)&listener_fd)));
  CHECK_RPC(306, 0 == (nErr = adsp_default_listener_register()));

start_poll:
  if (domain_id != INVALID_DOMAIN_ID) {
    eventfdlen = strlen(ITRANSPORT_PREFIX "geteventfd") + MAX_DOMAIN_URI_SIZE;
    CHECK(312, NULL != (eventfd_domain = (char *)malloc((eventfdlen) * sizeof(char))),
          AEE_ENOMEMORY);
    nErr = snprintf(eventfd_domain, eventfdlen, "%s%s",
                    ITRANSPORT_PREFIX "geteventfd", dsp_domain->uri);
    if (nErr < 0) {
      LOG_AT(LISTENER_SOURCE, 315, "ERROR: %s: %d returned from snprintf\n", __func__, nErr);
      nErr = AEE_EFAILED;
      goto bail;
    }
    CHECK_RPC(321, 0 == (nErr = remote_handle64_open(eventfd_domain, &event_fd)));
    pfd.fd = (remote_handle)event_fd;
  } else {
    CHECK_RPC(324, 0 == (nErr = remote_handle_open(ITRANSPORT_PREFIX "geteventfd", (remote_handle*)&pfd.fd)));
  }
#line 327
  FARF(HIGH, "%s: %s Start UP DONE!\n", __func__, name);
  if (name != NULL) {
    free(name);
    name = NULL;
  }
  if (eventfd_domain != NULL) {
    free(eventfd_domain);
    eventfd_domain = NULL;
  }
  if (adsp_default_listener1_URI_domain != NULL) {
    free(adsp_default_listener1_URI_domain);
    adsp_default_listener1_URI_domain = NULL;
  }

  pfd.events = POLLIN;
  pfd.revents = 0;
  while (1) {
    CHECK(345, 0 < poll(&pfd, 1, -1), AEE_EPOLL);
    CHECK(346, 0 == eventfd_read(pfd.fd, &event), AEE_EEVENTREAD);
    if (event)
      break;
  }

bail:
  if (listener_fd != INVALID_HANDLE) {
    if (listener1_opened)
      adsp_default_listener1_close(listener_fd);
    else
      remote_handle_close((remote_handle)listener_fd);
  }
  if (nErr != AEE_SUCCESS) {
    if (fd != INVALID_HANDLE)
      remote_handle64_close(fd);
    if (name != NULL)
      free(name);
    if (eventfd_domain != NULL)
      free(eventfd_domain);
    if (adsp_default_listener1_URI_domain != NULL)
      free(adsp_default_listener1_URI_domain);
    LOG_AT(LISTENER_SOURCE, 375, "Error 0x%x: %s exiting\n", nErr, __func__);
  }
  return nErr;
}
