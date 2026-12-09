// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <functional>
#include <string>

namespace gameperf {
struct MigrateResult {
    bool found = false;
    int moved = 0, replaced = 0, superseded = 0, dropped = 0, skipped = 0, failed = 0;
    bool complete() const { return failed == 0; }
};
using Relabel = std::function<bool(const std::string& path)>;

MigrateResult migrateLegacyData(const std::string& from, const std::string& to, const Relabel& relabel);
} // namespace gameperf
