// SPDX-License-Identifier: Apache-2.0

#include <cutils/properties.h>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

struct soc_info {
    int32_t family;
    int32_t id;
};

static_assert(sizeof(soc_info) == 8);

namespace {

constexpr int32_t kUnknown = -1;

// Variants report the SoC ID of their base model as family.
constexpr soc_info kSocs[] = {
        {475, 475}, {497, 497}, {498, 498}, {499, 499}, {515, 515}, {519, 519},
        {555, 555}, {557, 557}, {575, 575}, {576, 576}, {618, 618}, {618, 639},
        {660, 660}, {660, 661}, {660, 704}, {660, 743}, {685, 685}, {685, 727},
        {707, 707}, {707, 708}, {722, 722}, {722, 723}, {724, 724}, {724, 744},
};

int32_t readSocId() {
    char value[PROPERTY_VALUE_MAX] = {};
    if (property_get("ro.vendor.qti.soc_id", value, "0")) {
        char* end = nullptr;
        errno = 0;
        const long id = strtol(value, &end, 10);
        if (end != value && errno != ERANGE && id != 0) return static_cast<int32_t>(id);
    }

    int32_t id = kUnknown;
    FILE* file = fopen("/sys/devices/soc0/soc_id", "r");
    if (!file) return id;
    if (fscanf(file, "%d", &id) != 1) id = kUnknown;
    fclose(file);
    return id;
}

}  // namespace

extern "C" {

void map_soc_id_to_enum(soc_info* info, int32_t id) {
    *info = {kUnknown, kUnknown};
    for (const auto& soc : kSocs) {
        if (soc.id == id) {
            *info = soc;
            return;
        }
    }
}

void get_soc_info(soc_info* info) {
    map_soc_id_to_enum(info, readSocId());
}

}  // extern "C"
