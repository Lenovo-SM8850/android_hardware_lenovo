// Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
// SPDX-License-Identifier: BSD-3-Clause-Clear

// get_domain_from_name() of src/fastrpc_apps_user.c, unchanged: the stock
// FastRPC providers do not export it.

#define FARF_ERROR 1
#include <string.h>
#include <stdlib.h>
#include "HAP_farf.h"
#include "verify.h"
#include "fastrpc_common.h"
#include "fastrpc_internal.h"

int get_domain_from_name(const char *uri, uint32_t type) {
  int domain = DEFAULT_DOMAIN_ID;
  char *session_uri = NULL;
  int session_id = 0;

  if (uri && type == DOMAIN_NAME_STAND_ALONE) {
    if (!strncmp(uri, ADSP_DOMAIN_NAME, strlen(ADSP_DOMAIN_NAME))) {
      domain = ADSP_DOMAIN_ID;
    } else if (!strncmp(uri, MDSP_DOMAIN_NAME,
                            strlen(MDSP_DOMAIN_NAME))) {
      domain = MDSP_DOMAIN_ID;
    } else if (!strncmp(uri, SDSP_DOMAIN_NAME,
                            strlen(SDSP_DOMAIN_NAME))) {
      domain = SDSP_DOMAIN_ID;
    } else if (!strncmp(uri, CDSP1_DOMAIN_NAME,
                            strlen(CDSP1_DOMAIN_NAME))) {
      domain = CDSP1_DOMAIN_ID;
    } else if (!strncmp(uri, CDSP_DOMAIN_NAME,
                            strlen(CDSP_DOMAIN_NAME))) {
      domain = CDSP_DOMAIN_ID;
    } else if (!strncmp(uri, GDSP0_DOMAIN_NAME,
                            strlen(GDSP0_DOMAIN_NAME))) {
      domain = GDSP0_DOMAIN_ID;
    } else if (!strncmp(uri, GDSP1_DOMAIN_NAME,
                            strlen(GDSP1_DOMAIN_NAME))) {
      domain = GDSP1_DOMAIN_ID;
    } else {
      domain = INVALID_DOMAIN_ID;
      FARF(ERROR, "Invalid domain name: %s\n", uri);
      return domain;
    }
  }
  if (uri && type == DOMAIN_NAME_IN_URI) {
    if (strstr(uri, ADSP_DOMAIN)) {
      domain = ADSP_DOMAIN_ID;
    } else if (strstr(uri, MDSP_DOMAIN)) {
      domain = MDSP_DOMAIN_ID;
    } else if (strstr(uri, SDSP_DOMAIN)) {
      domain = SDSP_DOMAIN_ID;
    } else if (strstr(uri, CDSP1_DOMAIN)) {
      domain = CDSP1_DOMAIN_ID;
    } else if (strstr(uri, CDSP_DOMAIN)) {
      domain = CDSP_DOMAIN_ID;
    } else if (strstr(uri, GDSP0_DOMAIN)) {
      domain = GDSP0_DOMAIN_ID;
    } else if (strstr(uri, GDSP1_DOMAIN)) {
      domain = GDSP1_DOMAIN_ID;
    } else {
      domain = INVALID_DOMAIN_ID;
      FARF(ERROR, "Invalid domain name: %s\n", uri);
      goto bail;
    }
    if (NULL != (session_uri = strstr(uri, FASTRPC_SESSION_URI))) {
      session_uri = session_uri + strlen(FASTRPC_SESSION_URI);
      // Get Session ID from URI
      session_id = strtol(session_uri, NULL, 10);
      if (session_id < NUM_SESSIONS) {
        domain = GET_EFFECTIVE_DOMAIN_ID(domain, session_id);
      } else {
        domain = INVALID_DOMAIN_ID;
        FARF(ERROR, "Invalid domain name: %s\n", uri);
      }
    }
  }
bail:
  VERIFY_IPRINTF("%s: %d\n", __func__, domain);
  return domain;
}
