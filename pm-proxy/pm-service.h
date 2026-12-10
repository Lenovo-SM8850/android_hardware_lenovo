// SPDX-License-Identifier: Apache-2.0

#pragma once

enum pm_event {
    PM_EVENT_GOING_OFFLINE = 0,
    PM_EVENT_OFFLINE = 1,
    PM_EVENT_GOING_ONLINE = 2,
    PM_EVENT_ONLINE = 3,
};

_Static_assert(sizeof(enum pm_event) == 4, "Peripheral event size");
_Static_assert(sizeof(void *) == 8, "Peripheral handle size");

int pm_client_register(void (*callback)(void *, enum pm_event), void *cookie,
                       const char *device, const char *client, enum pm_event *state,
                       void **handle);
int pm_client_connect(void *handle);
int pm_client_event_acknowledge(void *handle, enum pm_event event);
