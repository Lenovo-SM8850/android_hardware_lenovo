// SPDX-License-Identifier: Apache-2.0

#include <android/log.h>
#include <cutils/properties.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum {
    MAX_SUBSYSTEMS = 16,
    SELECTOR_SIZE = 30,
    NAME_SIZE = 32,
    PATH_SIZE = 255,
};

static const char kTag[] = "ssr_setup";
static const char kRemoteprocRoot[] = "/sys/class/remoteproc";
static const char kRestartLevel[] = "persist.vendor.ssr.restart_level";
static const char kAllEnable[] = "ALL_ENABLE";
static const char kAllDisable[] = "ALL_DISABLE";
static const char kUnset[] = "N/A";

struct subsystem {
    char name[SELECTOR_SIZE];
    char d_name[PATH_SIZE];
};

static struct {
    int count;
    struct subsystem entries[MAX_SUBSYSTEMS];
} subsystems;

static char selectors[MAX_SUBSYSTEMS][SELECTOR_SIZE];

_Static_assert(sizeof(struct subsystem) == 285, "subsystem row size");
_Static_assert(offsetof(struct subsystem, d_name) == 30, "directory name offset");
_Static_assert(sizeof(subsystems) == 0x11d4, "subsystem map size");
_Static_assert(sizeof(selectors) == 480, "selector table size");

extern char *get_soc_name(const char *name);

int populate_subsys_map(void) {
    DIR *dir = opendir(kRemoteprocRoot);
    if (dir == NULL) {
        __android_log_print(ANDROID_LOG_ERROR, kTag, "Failed to open ssr root dir: %s",
                            strerror(errno));
        return 1;
    }

    size_t index = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_name[0] == '.') {
            continue;
        }
        if (index == MAX_SUBSYSTEMS) {
            __android_log_print(ANDROID_LOG_ERROR, kTag,
                                "Too many subsystems found. Bailing out");
            return 1;
        }

        char path[PATH_SIZE];
        snprintf(path, sizeof(path), "%s/%s/name", kRemoteprocRoot, entry->d_name);
        const int fd = open(path, O_RDONLY);
        if (fd < 0) {
            __android_log_print(ANDROID_LOG_ERROR, kTag, "Failed to open %s: %s", path,
                                strerror(errno));
            closedir(dir);
            return 1;
        }

        char name[NAME_SIZE] = {0};
        if (read(fd, name, sizeof(name) - 1) < 0) {
            __android_log_print(ANDROID_LOG_ERROR, kTag, "Failed to read %s: %s", path,
                                strerror(errno));
            close(fd);
            closedir(dir);
            return 1;
        }
        const int length = (int)strlen(name);
        if (length == 0) {
            __android_log_print(ANDROID_LOG_ERROR, kTag, "Read 0 length string from : %s", path);
            close(fd);
            closedir(dir);
            return 1;
        }
        if (name[length - 1] == '\n') {
            name[length - 1] = '\0';
        }
        close(fd);

        const char *esoc = strstr(name, "esoc");
        if (esoc != NULL) {
            char *soc_name = get_soc_name(esoc);
            if (soc_name == NULL) {
                __android_log_print(ANDROID_LOG_ERROR, kTag, "Failed to get esoc name");
                closedir(dir);
                return 1;
            }
            strlcpy(name, soc_name, sizeof(name));
            free(soc_name);
        }

        const size_t resolved_length = strlen(name);
        if (resolved_length != 0 && name[resolved_length - 1] == '\n') {
            name[resolved_length - 1] = '\0';
        }
        strlcpy(subsystems.entries[index].name, name, sizeof(subsystems.entries[index].name));
        strlcpy(subsystems.entries[index].d_name, entry->d_name,
                sizeof(subsystems.entries[index].d_name));
        ++subsystems.count;
        ++index;
    }

    closedir(dir);
    return 0;
}

int setup_ssr(int selector_count) {
    const bool enable_all = strncmp(selectors[0], kAllEnable, sizeof(kAllEnable) - 1) == 0;
    const bool disable_all = strncmp(selectors[0], kAllDisable, sizeof(kAllDisable) - 1) == 0;
    char selected_names[MAX_SUBSYSTEMS][SELECTOR_SIZE] = {0};
    size_t selected_count = 0;

    for (int i = 0; i < selector_count; ++i) {
        const size_t initial_count = selected_count;
        for (int j = 0; j < subsystems.count; ++j) {
            const struct subsystem *subsystem = &subsystems.entries[j];
            if (strstr(subsystem->name, selectors[i]) != NULL || enable_all) {
                strlcpy(selected_names[selected_count], subsystem->d_name, SELECTOR_SIZE);
                ++selected_count;
                if (!enable_all) {
                    break;
                }
            }
        }
        if (enable_all) {
            break;
        }
        if (!disable_all && selected_count == initial_count) {
            __android_log_print(ANDROID_LOG_ERROR, kTag, "No subsys found with name %s",
                                selectors[i]);
        }
    }

    if (!disable_all && selected_count == 0) {
        __android_log_print(ANDROID_LOG_ERROR, kTag,
                            "Argument list does not match any know subsystem");
        return 1;
    }

    DIR *dir = opendir(kRemoteprocRoot);
    if (dir == NULL) {
        __android_log_print(ANDROID_LOG_ERROR, kTag, "Failed to open SSR root dir: %s",
                            strerror(errno));
        return 1;
    }

    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_name[0] == '.') {
            continue;
        }

        bool selected = false;
        for (size_t i = 0; i < selected_count; ++i) {
            if (strncmp(selected_names[i], entry->d_name, SELECTOR_SIZE) == 0) {
                selected = true;
                break;
            }
        }

        char path[PATH_SIZE];
        snprintf(path, sizeof(path), "%s/%s/recovery", kRemoteprocRoot, entry->d_name);
        const int fd = open(path, O_WRONLY);
        if (fd < 0) {
            __android_log_print(ANDROID_LOG_ERROR, kTag, "Failed to open %s : %s, continuing", path,
                                strerror(errno));
            continue;
        }

        ssize_t written;
        if (selected) {
            __android_log_print(ANDROID_LOG_INFO, kTag, "Enabling SSR for %s", entry->d_name);
            written = write(fd, "enabled", sizeof("enabled") - 1);
        } else {
            __android_log_print(ANDROID_LOG_INFO, kTag, "Disabling ssr for %s", entry->d_name);
            written = write(fd, "disabled", sizeof("disabled") - 1);
        }
        if (written < 0) {
            __android_log_print(ANDROID_LOG_ERROR, kTag, "Failed to write to ssr node: %s",
                                strerror(errno));
            close(fd);
            closedir(dir);
            return 1;
        }
        close(fd);
    }

    closedir(dir);
    return 0;
}

int main(int argc, char **argv) {
    if (argc > MAX_SUBSYSTEMS + 1) {
        __android_log_print(ANDROID_LOG_ERROR, kTag,
                            "Invalid arguments: Too many subsys names provided");
        return 1;
    }

    const bool use_property = argc < 2;
    if (use_property) {
        __android_log_print(ANDROID_LOG_INFO, kTag,
                            "Using persist.vendor.ssr.restart_level for ssr_setup");
    }
    if (populate_subsys_map() != 0) {
        __android_log_print(ANDROID_LOG_ERROR, kTag, "Failed to get subsys list");
        return 1;
    }

    int selector_count = 0;
    if (use_property) {
        char property[PROPERTY_VALUE_MAX] = {0};
        property_get(kRestartLevel, property, kUnset);
        if (strncmp(property, kUnset, sizeof(kUnset)) == 0 ||
            strncmp(property, kAllDisable, sizeof(kAllDisable)) == 0) {
            __android_log_print(ANDROID_LOG_INFO, kTag, "Disabling SSR for all modules");
            strlcpy(selectors[0], kAllDisable, SELECTOR_SIZE);
            selector_count = 1;
        } else if (strncmp(property, kAllEnable, sizeof(kAllEnable)) == 0) {
            __android_log_print(ANDROID_LOG_INFO, kTag, "Enabling SSR for all modules");
            strlcpy(selectors[0], kAllEnable, SELECTOR_SIZE);
            selector_count = 1;
        } else {
            char *save = NULL;
            char *name = strtok_r(property, " ", &save);
            while (name != NULL && selector_count < MAX_SUBSYSTEMS) {
                snprintf(selectors[selector_count], SELECTOR_SIZE, "remoteproc-%s", name);
                ++selector_count;
                name = strtok_r(NULL, " ", &save);
            }
            if (selector_count == MAX_SUBSYSTEMS) {
                __android_log_print(ANDROID_LOG_WARN, kTag,
                                    "Too many subsystems.List has been truncated");
            }
        }
    } else if (strncmp(argv[1], "--dump", 6) == 0) {
        __android_log_print(ANDROID_LOG_INFO, kTag, "Supported subsystems:");
        for (int i = 0; i < subsystems.count; ++i) {
            __android_log_print(ANDROID_LOG_INFO, kTag, "%d : %s", i + 1, subsystems.entries[i].name);
        }
        return 0;
    } else {
        selector_count = argc - 1;
        for (int i = 0; i < selector_count; ++i) {
            snprintf(selectors[i], SELECTOR_SIZE, "remoteproc-%s", argv[i + 1]);
        }
    }

    setup_ssr(selector_count);
    return 0;
}
