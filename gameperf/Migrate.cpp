// SPDX-License-Identifier: Apache-2.0
#include "Migrate.h"
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <vector>

namespace gameperf {
namespace {
bool endsWith(const std::string& text, const std::string& suffix) {
    return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}
bool newer(const struct stat& a, const struct stat& b) {
    return a.st_mtim.tv_sec != b.st_mtim.tv_sec ? a.st_mtim.tv_sec > b.st_mtim.tv_sec
                                                : a.st_mtim.tv_nsec > b.st_mtim.tv_nsec;
}
bool ensureDirectory(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) == 0) return S_ISDIR(st.st_mode);
    if (errno != ENOENT) return false;
    const auto slash = path.rfind('/');
    if (slash != std::string::npos && slash > 0 && !ensureDirectory(path.substr(0, slash))) return false;
    return mkdir(path.c_str(), 0700) == 0 || errno == EEXIST;
}
std::vector<std::string> entries(const std::string& directory, bool* ok) {
    std::vector<std::string> names;
    DIR* dir = opendir(directory.c_str());
    *ok = dir != nullptr;
    if (!dir) return names;
    while (true) {
        errno = 0;
        const dirent* entry = readdir(dir);
        if (!entry) {
            if (errno != 0) *ok = false;
            break;
        }
        const std::string name = entry->d_name;
        if (name != "." && name != "..") names.push_back(name);
    }
    closedir(dir);
    std::sort(names.begin(), names.end());
    return names;
}
void move(const std::string& source, const std::string& target, const struct stat& legacy, bool archive,
          const Relabel& relabel, MigrateResult& result) {
    struct stat current;
    const bool exists = lstat(target.c_str(), &current) == 0;
    if (exists ? !S_ISREG(current.st_mode) : errno != ENOENT) {
        ++result.failed;
        return;
    }
    if (exists && (archive || !newer(legacy, current))) {
        if (unlink(source.c_str()) == 0) ++result.superseded; else ++result.failed;
        return;
    }
    if (!relabel(source)) {
        ++result.failed;
    } else if (rename(source.c_str(), target.c_str()) == 0) {
        if (exists) ++result.replaced; else ++result.moved;
    } else {
        ++result.failed;
    }
}
void walk(const std::string& from, const std::string& to, bool top, const Relabel& relabel, MigrateResult& result) {
    bool listed = false;
    for (const auto& name : entries(from, &listed)) {
        const std::string source = from + "/" + name, target = to + "/" + name;
        struct stat st;
        if (lstat(source.c_str(), &st) != 0) { ++result.failed; continue; }
        if (S_ISDIR(st.st_mode)) {
            walk(source, target, false, relabel, result);
            rmdir(source.c_str());
        } else if (S_ISREG(st.st_mode)) {
            result.found = true;
            if ((top && (name == "threads" || name == "threads.tmp")) || endsWith(name, ".tmp")) {
                if (unlink(source.c_str()) == 0) ++result.dropped; else ++result.failed;
            } else if (!ensureDirectory(to)) {
                ++result.failed;
            } else {
                move(source, target, st, top && name == "builtins.xml", relabel, result);
            }
        } else {
            ++result.skipped;
        }
    }
    if (!listed) ++result.failed;
}
} // namespace

MigrateResult migrateLegacyData(const std::string& from, const std::string& to, const Relabel& relabel) {
    MigrateResult result;
    struct stat st;
    if (lstat(from.c_str(), &st) != 0) {
        if (errno != ENOENT) ++result.failed;
        return result;
    }
    if (!S_ISDIR(st.st_mode)) {
        ++result.skipped;
        return result;
    }
    walk(from, to, true, relabel, result);
    return result;
}
} // namespace gameperf
