// SPDX-License-Identifier: Apache-2.0
#include "Tests.h"
#include "Migrate.h"
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace gameperf;
namespace fs = std::filesystem;
namespace {
void require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
void put(const fs::path& path, const std::string& bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << bytes;
}
std::string get(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}
bool empty(const fs::path& path) { return fs::directory_iterator(path) == fs::directory_iterator(); }
void touch(const fs::path& path, long seconds) {
    const timespec times[2] = {{seconds, 0}, {seconds, 0}};
    require(utimensat(AT_FDCWD, path.c_str(), times, 0) == 0, "Cannot set the modification time");
}
struct Case {
    fs::path from, to;
    std::string stuck;
    std::vector<std::string> calls;
    MigrateResult run() {
        return migrateLegacyData(from.string(), to.string(), [this](const std::string& path) {
            calls.push_back(path);
            return path != stuck;
        });
    }
};
Case makeCase(const fs::path& base, const char* name) {
    Case c;
    c.from = base / name / "old";
    c.to = base / name / "new";
    return c;
}
const std::vector<std::pair<std::string, std::string>> kData = {
    {"tuning/u0.xml", "<tuning/>"},
    {"tuning/u0-sensitivity.xml", "<sensitivity/>"},
    {"graphics/graphics.xml", "<graphics/>"},
    {"builtins.xml", "<builtins/>"},
    {"records/u0/1_a.rec", std::string("rec\0one", 7)},
    {"records/u0/2_b.rec.partial", "partial"},
};
void fill(const fs::path& root) {
    for (const auto& [name, bytes] : kData) put(root / name, bytes);
}
} // namespace

void migrateTests(const char* tempDir) {
    const auto base = fs::path(tempDir) / "migrate";
    fs::remove_all(base);

    {
        auto c = makeCase(base, "none");
        auto r = c.run();
        require(!r.found && r.complete() && r.moved == 0 && r.skipped == 0, "Missing old root reported");
        require(!fs::exists(c.to), "Missing old root created the new root");
        put(c.to / "tuning/u0.xml", "kept");
        r = c.run();
        require(!r.found && get(c.to / "tuning/u0.xml") == "kept" && c.calls.empty(), "New root touched");
        put(base / "plain" / "old", "file");
        r = migrateLegacyData((base / "plain" / "old").string(), c.to.string(), [](const std::string&) { return true; });
        require(!r.found && r.skipped == 1 && fs::is_regular_file(base / "plain" / "old"), "Plain file not skipped");
    }

    {
        auto c = makeCase(base, "full");
        fill(c.from);
        for (const char* d : {"tuning", "graphics", "records"}) fs::create_directories(c.to / d);
        const auto r = c.run();
        require(r.found && r.moved == 6 && r.replaced == 0 && r.superseded == 0 && r.dropped == 0 &&
                r.skipped == 0 && r.failed == 0 && r.complete(), "Full move counts differ");
        for (const auto& [name, bytes] : kData) {
            require(get(c.to / name) == bytes, "Moved bytes differ");
            require(!fs::exists(c.from / name), "Source remains");
        }
        require(fs::is_directory(c.from) && empty(c.from), "Old root not left empty");
        require(c.calls.size() == 6, "Relabel not called once per file");
        for (const auto& [name, bytes] : kData) {
            bool seen = false;
            for (const auto& call : c.calls) seen = seen || call == (c.from / name).string();
            require(seen, "Relabel missed a source path");
        }
        const auto again = c.run();
        require(!again.found && again.moved == 0 && again.complete(), "Run after success found files");
    }

    {
        auto c = makeCase(base, "drop");
        put(c.from / "threads", "journal");
        put(c.from / "threads.tmp", "journal");
        put(c.from / "builtins.xml.tmp", "partial");
        const auto r = c.run();
        require(r.found && r.dropped == 3 && r.moved == 0 && r.failed == 0 && r.complete(), "Drop counts differ");
        require(empty(c.from) && !fs::exists(c.to), "Dropped files remain or reached the new root");
        require(c.calls.empty(), "Dropped file relabeled");
    }

    {
        auto c = makeCase(base, "retry");
        fill(c.from);
        c.stuck = (c.from / "records/u0/1_a.rec").string();
        auto r = c.run();
        require(r.found && r.moved == 5 && r.failed == 1 && !r.complete(), "Failed relabel counts differ");
        require(get(c.stuck) == kData[4].second && !fs::exists(c.to / "records/u0/1_a.rec"), "Failed file moved");
        c.stuck.clear();
        r = c.run();
        require(r.found && r.moved == 1 && r.failed == 0 && r.complete(), "Retry counts differ");
        require(get(c.to / "records/u0/1_a.rec") == kData[4].second, "Retried bytes differ");
        require(fs::is_directory(c.from) && empty(c.from), "Old root not emptied");
    }

    {
        auto c = makeCase(base, "target-stat-error");
        const auto source = c.from / "u0.xml";
        put(source, "legacy bytes");
        fs::create_directories(c.to);
        const auto length = c.to.native().size();
        require(length < PATH_MAX, "Test directory path is too long");
        // The directory fits in a path, but appending the file name exceeds PATH_MAX.
        c.to += std::string(PATH_MAX - 1 - length, '/');
        struct stat st;
        require(lstat(c.to.c_str(), &st) == 0 && S_ISDIR(st.st_mode), "Target directory inaccessible");
        const auto target = c.to.string() + "/u0.xml";
        require(lstat(target.c_str(), &st) != 0 && errno == ENAMETOOLONG, "Target stat did not fail with ENAMETOOLONG");
        const auto r = c.run();
        require(r.found && r.failed == 1 && r.moved == 0 && !r.complete(), "Target stat error counts differ");
        require(get(source) == "legacy bytes" && c.calls.empty(), "Source changed after target stat error");
    }

    {
        auto c = makeCase(base, "link");
        const auto outside = base / "link" / "outside.txt";
        put(outside, "outside");
        fs::create_directories(c.from);
        fs::create_symlink(outside, c.from / "link");
        const auto r = c.run();
        require(!r.found && r.skipped == 1 && r.moved == 0 && r.complete(), "Symlink counts differ");
        require(fs::is_symlink(c.from / "link") && get(outside) == "outside", "Symlink or target changed");
        require(c.calls.empty() && !fs::exists(c.to), "Symlink handled");
    }

    {
        auto c = makeCase(base, "newer");
        fill(c.from);
        put(c.to / "tuning/u0.xml", "new bytes");
        touch(c.from / "tuning/u0.xml", 2000000);
        touch(c.to / "tuning/u0.xml", 1000000);
        const auto r = c.run();
        require(r.found && r.replaced == 1 && r.moved == 5 && r.superseded == 0 && r.complete(),
                "Newer legacy counts differ");
        require(get(c.to / "tuning/u0.xml") == kData[0].second, "Newer legacy file not kept");
        require(!fs::exists(c.from / "tuning/u0.xml") && empty(c.from), "Replaced source remains");
        require(c.calls.size() == 6, "Newer legacy file not relabeled");
    }

    {
        auto c = makeCase(base, "older");
        fill(c.from);
        put(c.to / "tuning/u0.xml", "new bytes");
        touch(c.from / "tuning/u0.xml", 1000000);
        touch(c.to / "tuning/u0.xml", 2000000);
        const auto r = c.run();
        require(r.found && r.superseded == 1 && r.moved == 5 && r.replaced == 0 && r.complete(),
                "Older legacy counts differ");
        require(get(c.to / "tuning/u0.xml") == "new bytes", "New file changed");
        require(!fs::exists(c.from / "tuning/u0.xml") && empty(c.from), "Superseded source remains");
        require(c.calls.size() == 5, "Superseded file relabeled");
    }

    {
        auto c = makeCase(base, "archive");
        fill(c.from);
        put(c.to / "builtins.xml", "new archive");
        touch(c.from / "builtins.xml", 2000000);
        touch(c.to / "builtins.xml", 1000000);
        const auto r = c.run();
        require(r.found && r.superseded == 1 && r.moved == 5 && r.replaced == 0 && r.complete(),
                "Legacy archive counts differ");
        require(get(c.to / "builtins.xml") == "new archive", "New archive changed");
        require(!fs::exists(c.from / "builtins.xml") && empty(c.from), "Legacy archive remains");
    }
}
