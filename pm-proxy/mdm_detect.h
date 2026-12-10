// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <stddef.h>
#include <stdint.h>

enum {
    MDM_TYPE_EXTERNAL = 0,
    MDM_TYPE_INTERNAL = 1,
};

struct mdm_info {
    int32_t type;
    char mdm_name[32];
    char mdm_link[32];
    char device_path[255];
    char port[255];
    char ramdump_path[255];
    char esoc_name[32];
    char mdm_link_extra_data[32];
};

struct dev_info {
    int32_t num_modems;
    int32_t num_additional_subsystems;
    struct mdm_info mdm_list[4];
    struct mdm_info subsys_list[8];
};

_Static_assert(sizeof(struct dev_info) == 0x2a38, "Discovery buffer size");
_Static_assert(_Alignof(struct dev_info) == 4, "Discovery buffer alignment");
_Static_assert(offsetof(struct dev_info, num_modems) == 0x0, "Modem count offset");
_Static_assert(offsetof(struct dev_info, num_additional_subsystems) == 0x4,
               "Other subsystem count offset");
_Static_assert(offsetof(struct dev_info, mdm_list) == 0x8, "Modem array offset");
_Static_assert(offsetof(struct dev_info, subsys_list) == 0xe18, "Other subsystem array offset");
_Static_assert(sizeof(struct mdm_info) == 0x384, "Discovery record stride");
_Static_assert(offsetof(struct mdm_info, type) == 0x0, "Record type offset");
_Static_assert(offsetof(struct mdm_info, mdm_name) == 0x4, "Record name offset");
_Static_assert(sizeof(((struct mdm_info *)0)->mdm_name) == 32, "Record name size");

int get_system_info(struct dev_info *info);
