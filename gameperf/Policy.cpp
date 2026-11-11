// SPDX-License-Identifier: Apache-2.0
#include "Policy.h"
#include <tinyxml2.h>
#include <algorithm>
#include <cmath>
#include <optional>
#include <sstream>
#include <set>
#include <stdexcept>

namespace gameperf {
namespace {
const std::array<std::string, 3> kNames = {"Gold", "Prime", "Gpu"};
const std::array<int, 3> kMin = {0x40800000, 0x40800200, 0x42804000};
const std::array<int, 3> kMax = {0x40804000, 0x40804200, 0x42808000};
std::string attr(const tinyxml2::XMLElement* e, const char* key) {
    const char* s = e ? e->Attribute(key) : nullptr;
    if (!s) throw std::runtime_error(std::string("Missing attribute ") + key);
    return s;
}
int integer(const std::string& s) {
    size_t end;
    const int n = std::stoi(s, &end, 0);
    if (end != s.size()) throw std::runtime_error("Invalid integer: " + s);
    return n;
}
std::string value(const tinyxml2::XMLElement* e) {
    if (!e || !e->GetText()) throw std::runtime_error("Missing element text");
    std::istringstream in(e->GetText());
    std::string s; in >> s; return s;
}
int resource(const std::string& name) {
    for (int i = 0; i < 3; ++i) if (kNames[i] == name) return i;
    return -1;
}
Band frequencies(const tinyxml2::XMLElement* parent, double temperature = 0) {
    Band band{temperature, {}};
    for (auto item = parent->FirstChildElement("item"); item; item = item->NextSiblingElement("item")) {
        if (attr(item, "type") != "freq") continue;
        const int r = resource(attr(item, "name"));
        if (r < 0) continue;
        const auto pair = value(item);
        const auto split = pair.find('_');
        if (split == std::string::npos) throw std::runtime_error("Invalid frequency pair");
        band.bounds[r] = {integer(pair.substr(0, split)), integer(pair.substr(split + 1))};
    }
    return band;
}
bool baseSupported(const std::string& mode) {
    return mode == "Balance" || mode == "Savage" || mode == "PowerSave";
}
std::string gppName(const std::string& base, int flags) {
    switch (flags & kGppMask) {
        case kGppSr: return "SR_" + base;
        case kGppFi: return "FI_" + base;
        case kGppMask: return "SR_FI_" + base;
        default: return base;
    }
}
bool supported(const std::string& name) {
    if (baseSupported(name)) return true;
    for (const auto* base : {"Balance", "Savage", "PowerSave"})
        for (int flags : {kGppSr, kGppFi, kGppMask})
            if (name == gppName(base, flags)) return true;
    return false;
}
bool parsed(const std::string& name) { return supported(name) || name == "chaoshen"; }
// IDs are authoritative even when a carried row has a mismatched label.
std::string modeName(const tinyxml2::XMLElement* mode) {
    const int id = mode->IntAttribute("id");
    if (id == 0) {
        const std::string name = attr(mode, "name");
        return name == "Godlike" ? "chaoshen" : name;
    }
    std::string base;
    switch (id & ~kGppMask) {
        case 1: base = "Balance"; break;
        case 2: base = "Savage"; break;
        case 4: base = "PowerSave"; break;
        case 16: return id == 16 ? "chaoshen" : "";
        default: return "";
    }
    return gppName(base, id);
}
// These resources map to carried cgroup and KGSL nodes on both targets.
constexpr int kUclamp = 0x40CAC000;
constexpr int kGpuDefault = 0x42800000;
constexpr int kGoldCores = 0x41000000;
constexpr int kPrimeCores = 0x41000200;

std::string optionValue(const tinyxml2::XMLElement* e) {
    if (!e->GetText()) throw std::runtime_error("Missing element text");
    const std::string text = e->GetText();
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) throw std::runtime_error("Missing element text");
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

int64_t nameHash(const std::string& name) {
    uint32_t hash = 0;
    for (unsigned char c : name) hash = hash * 31 + c;
    return hash & 0x80000000U ? static_cast<int64_t>(hash) - 0x100000000LL : hash;
}

void threadOptions(const tinyxml2::XMLElement* parent, Mode& mode,
                   std::vector<std::string>& diagnostics, const std::string& context) {
    auto attempt = [&](const tinyxml2::XMLElement* e, const auto& parse) {
        try { parse(); }
        catch (const std::exception& error) {
            diagnostics.push_back(context + "/" + e->Name() + ": " + error.what());
        }
    };
    for (auto e = parent->FirstChildElement(); e; e = e->NextSiblingElement()) {
        const std::string kind = e->Name();
        if (kind == "BindCore") {
            for (auto tid = e->FirstChildElement(); tid; tid = tid->NextSiblingElement()) attempt(tid, [&] {
                if (std::string(tid->Name()) != "tid") throw std::runtime_error("Unknown affinity entry");
                const auto name = attr(tid, "name");
                if (name.empty() || name.size() > 15) throw std::runtime_error("Invalid thread name");
                const auto mask = Policy::mask(optionValue(tid));
                auto prior = std::find_if(mode.bindCore.begin(), mode.bindCore.end(), [&](const auto& rule) { return rule.name == name; });
                if (prior == mode.bindCore.end()) mode.bindCore.push_back({name, mask});
                else prior->mask = mask;
            });
        } else if (kind == "ThreadScheduler") attempt(e, [&] {
            const auto name = attr(e, "name");
            const int priority = integer(attr(e, "priority")), enabled = integer(optionValue(e));
            if (name.empty() || name.size() > 15 || priority < 90 || priority > 99 ||
                (enabled != 0 && enabled != 1)) throw std::runtime_error("Invalid FIFO rule");
            mode.schedulers.push_back({name, std::clamp(priority, 1, 99), enabled == 1});
        });
        else if (kind == "FpsAdjustLevel" || kind == "JankAdjustLevel") attempt(e, [&] {
            std::istringstream input(optionValue(e));
            std::array<int, 3> deltas{};
            std::string part;
            for (int& delta : deltas) {
                if (!std::getline(input, part, ',')) throw std::runtime_error("Invalid adjustment levels");
                delta = integer(part);
                if (delta < 0) throw std::runtime_error("Invalid adjustment level");
            }
            if (input.peek() != EOF || part.empty() || optionValue(e).back() == ',')
                throw std::runtime_error("Invalid adjustment levels");
            (kind == "FpsAdjustLevel" ? mode.fpsAdjust : mode.jankAdjust) = deltas;
        });
        else if (kind == "JankAdjustTime") attempt(e, [&] {
            mode.jankAdjustTime = integer(optionValue(e));
        });
        else if (kind == "FpsAdjustTime") attempt(e, [&] {
            mode.boostLengthMs = integer(optionValue(e));
        });
        else if (kind == "DelayTime") attempt(e, [&] {
            const int delay = integer(optionValue(e));
            if (delay < 0) throw std::runtime_error("Invalid delay");
            mode.delayMs = delay;
        });
    }
}
} // namespace

uint64_t Policy::mask(const std::string& text) {
    const auto start = text.compare(0, 2, "0x") == 0 || text.compare(0, 2, "0X") == 0 ? 2 : 0;
    if (text.size() <= static_cast<size_t>(start) || text.size() - start > 16 ||
        text.find_first_not_of("0123456789abcdefABCDEF", start) != std::string::npos)
        throw std::runtime_error("Invalid hexadecimal CPU mask");
    const auto bits = std::stoull(text.substr(start), nullptr, 16);
    if (!bits) throw std::runtime_error("Empty CPU mask");
    return bits;
}

bool allowedCase(int code) { return code == 0 || code == 100 || code == 200 || code == 300 || code == 400; }

bool Policy::load(const std::string& stock, const std::string& overrides, std::string* error) {
    *this = Policy{};
    try {
        tinyxml2::XMLDocument doc, ov;
        if (doc.LoadFile(stock.c_str()) != tinyxml2::XML_SUCCESS ||
            ov.LoadFile(overrides.c_str()) != tinyxml2::XML_SUCCESS)
            throw std::runtime_error("Cannot read policy XML");
        auto root = doc.FirstChildElement("GameOptPolicy");
        if (!root) throw std::runtime_error("Missing GameOptPolicy");
        version = attr(root, "version");
        auto env = root->FirstChildElement("PreEnv");
        if (!env) throw std::runtime_error("Missing PreEnv");
        for (auto kind = env->FirstChildElement(); kind; kind = kind->NextSiblingElement()) {
            for (auto c = kind->FirstChildElement("cluster"); c; c = c->NextSiblingElement("cluster")) {
                int r = resource(attr(c, "name"));
                if (r < 0) continue;
                if (integer(attr(c, "min")) != kMin[r] || integer(attr(c, "max")) != kMax[r])
                    throw std::runtime_error("Unexpected frequency resource opcode");
                std::istringstream frequencies(c->GetText() ? c->GetText() : "");
                int f;
                while (frequencies >> f) {
                    if (f <= 0) throw std::runtime_error("Invalid declared OPP");
                    mDeclared[r].push_back(f);
                }
            }
        }
        for (const auto& table : mDeclared) if (table.empty()) throw std::runtime_error("Missing OPP table");
        auto config = ov.FirstChildElement("gameperf");
        if (!config || attr(config, "version") != "1") throw std::runtime_error("Unsupported overlay");
        auto safety = config->FirstChildElement("safety");
        overlay.sensor = attr(safety, "sensor");
        overlay.hysteresis = std::stod(attr(safety, "hysteresisC"));
        overlay.sampleMs = integer(attr(safety, "sampleMs"));
        if (safety->Attribute("skinTarget")) overlay.skinTargetMilliC = integer(attr(safety, "skinTarget"));
        if (!std::isfinite(overlay.hysteresis) || overlay.hysteresis < 0 || overlay.hysteresis > 5 ||
            overlay.sampleMs < 100 || overlay.sampleMs > 1000 || overlay.sensor.empty())
            throw std::runtime_error("Invalid safety settings");
        for (auto c = safety->FirstChildElement("resource"); c; c = c->NextSiblingElement("resource")) {
            const int r = resource(attr(c, "name"));
            if (r < 0) throw std::runtime_error("Unknown safety resource");
            overlay.ceilings[r] = integer(attr(c, "ceiling"));
            overlay.oppPaths[r] = attr(c, "opps");
        }
        for (int r = 0; r < 3; ++r) if (overlay.ceilings[r] <= 0 || overlay.oppPaths[r].empty())
            throw std::runtime_error("Missing hard ceiling/OPP path");
        for (auto m = config->FirstChildElement("mode"); m; m = m->NextSiblingElement("mode")) {
            const auto name = attr(m, "profile");
            if (!baseSupported(name)) throw std::runtime_error("Unsupported mode mapping");
            overlay.modes[integer(attr(m, "id"))] = name;
        }
        for (auto a = config->FirstChildElement("alias"); a; a = a->NextSiblingElement("alias")) {
            Alias alias{attr(a, "profile"), true};
            if (a->Attribute("threadPlacement")) {
                const auto flag = attr(a, "threadPlacement");
                if (flag != "true" && flag != "false") throw std::runtime_error("Invalid alias flag");
                alias.threadPlacement = flag == "true";
            }
            if (!overlay.aliases.emplace(attr(a, "pkg"), alias).second)
                throw std::runtime_error("Duplicate alias");
        }
        if (auto base = root->FirstChildElement("BaseInfo")) {
            for (auto game = base->FirstChildElement("Game"); game; game = game->NextSiblingElement("Game")) {
                auto& list = sceneLists[attr(game, "name")];
                for (auto lists = game->FirstChildElement("SceneList"); lists; lists = lists->NextSiblingElement("SceneList")) {
                    for (auto entry = lists->FirstChildElement("scene"); entry; entry = entry->NextSiblingElement("scene")) {
                        const int id = integer(value(entry));
                        if (id < 0 || id > 100000) throw std::runtime_error("Invalid scene metadata");
                        list.push_back(id);
                    }
                }
            }
        }
        auto policies = root->FirstChildElement("GamePolicy");
        if (!policies) throw std::runtime_error("Missing GamePolicy");
        for (auto game = policies->FirstChildElement("Game"); game; game = game->NextSiblingElement("Game")) {
            // A broken entry only costs that game its own profile. It runs on the default one.
            try {
            std::map<std::string, Mode> modes;
            Mode defaults;
            threadOptions(game, defaults, diagnostics, attr(game, "pkg"));
            for (auto opt = game->FirstChildElement("SceneOpt"); opt; opt = opt->NextSiblingElement("SceneOpt")) {
                for (auto row = opt->FirstChildElement("Scene"); row; row = row->NextSiblingElement("Scene")) {
                    const int id = integer(attr(row, "id")), time = integer(attr(row, "time"));
                    if (id < 0 || id > 100000 || time <= 0) throw std::runtime_error("Invalid scene row");
                    if (!defaults.scenes.emplace(id, Scene{time, frequencies(row)}).second)
                        throw std::runtime_error("Duplicate scene row");
                }
            }
            auto sensor = game->FirstChildElement("ThermalTempType");
            if (sensor && integer(value(sensor)) != 11) throw std::runtime_error("Unsupported sensor type");
            for (auto m = game->FirstChildElement("Mode"); m; m = m->NextSiblingElement("Mode")) {
                const std::string name = modeName(m);
                if (!parsed(name)) continue;
                const auto stockName = attr(m, "name");
                if (stockName != name && stockName != "Godlike")
                    diagnostics.push_back(attr(game, "pkg") + "/" + name + ": Stock table calls this mode " + stockName);
                const bool maximum = name == "chaoshen";
                if (maximum && modes.count(name)) continue;
                try {
                auto ms = m->FirstChildElement("ThermalTempType");
                if (ms && integer(value(ms)) != 11) throw std::runtime_error("Unsupported mode sensor");
                Mode mode;
                mode.scenes = defaults.scenes;
                mode.delayMs = defaults.delayMs;
                const auto context = attr(game, "pkg") + "/" + name;
                threadOptions(m, mode, diagnostics, context);
                mode.skinTargetMilliC = overlay.skinTargetMilliC;
                if (!mode.fpsAdjust) mode.fpsAdjust = defaults.fpsAdjust;
                if (!mode.jankAdjust) mode.jankAdjust = defaults.jankAdjust;
                if (mode.jankAdjustTime <= 0) mode.jankAdjustTime = defaults.jankAdjustTime;
                if (mode.bindCore.empty()) mode.bindCore = defaults.bindCore;
                // The source map iterates by signed string hash, with insertion order
                // for collisions. This matters when broad names overlap specific ones.
                std::stable_sort(mode.bindCore.begin(), mode.bindCore.end(), [](const auto& a, const auto& b) {
                    return nameHash(a.name) < nameHash(b.name);
                });
                for (auto hints = m->FirstChildElement("PerfHint"); hints; hints = hints->NextSiblingElement("PerfHint")) {
                    for (auto opcode = hints->FirstChildElement(); opcode; opcode = opcode->NextSiblingElement()) {
                        const std::string id = opcode->Attribute("id") ? opcode->Attribute("id") : "missing";
                        try {
                            if (std::string(opcode->Name()) != "opcode") throw std::runtime_error("Unknown hint entry");
                            const int op = integer(id);
                            if (op != kUclamp && op != kGpuDefault && op != kGoldCores && op != kPrimeCores)
                                throw std::runtime_error("Unmapped resource");
                            if (integer(attr(opcode, "time")) != 0) throw std::runtime_error("Nonzero duration");
                            const int n = integer(optionValue(opcode));
                            const int max = op == kUclamp ? 100 : op == kGpuDefault ?
                                    static_cast<int>(mDeclared[2].size()) - 1 : INT32_MAX;
                            if (n < 0 || n > max) throw std::runtime_error("Value out of range");
                            mode.perfHints.push_back({op, n});
                        } catch (const std::exception& e) {
                            diagnostics.push_back(context + "/PerfHint " + id + ": " + e.what());
                        }
                    }
                }
                auto scene = m->FirstChildElement("ThermalSceneCode");
                if (!scene) scene = game->FirstChildElement("ThermalSceneCode");
                mode.thermalCase = scene ? integer(value(scene)) : 0;
                if (!allowedCase(mode.thermalCase)) {
                    diagnostics.push_back(attr(game, "pkg") + "/" + name + ": Rejected thermal case " + std::to_string(mode.thermalCase));
                    mode.thermalCase = 0;
                }
                auto policy = m->FirstChildElement("Policy");
                if (policy) for (auto t = policy->FirstChildElement("TempLevel"); t; t = t->NextSiblingElement("TempLevel")) {
                    Band b = frequencies(t, std::stod(attr(t, "temp")));
                    if (!std::isfinite(b.temperature) || (!mode.bands.empty() && b.temperature < mode.bands.back().temperature))
                        throw std::runtime_error("Invalid temperature bands");
                    mode.bands.push_back(b);
                }
                modes.emplace(name, std::move(mode));
                } catch (const std::exception& e) {
                    // The maximum mode is only a tuning base; its errors never fail the policy.
                    if (!maximum) throw;
                    diagnostics.push_back(attr(game, "pkg") + "/chaoshen: " + e.what());
                }
            }
            if (!modes.count("Balance")) throw std::runtime_error("Game missing Balance");
            std::istringstream packages(attr(game, "pkg"));
            std::string pkg;
            Source source;
            if (const char* label = game->Attribute("name")) source.name = label;
            // Normalize and validate the whole row first: a rejected duplicate must not leave
            // the packages before it published without a source.
            while (std::getline(packages, pkg, ',')) {
                const auto first = pkg.find_first_not_of(" \t\r\n");
                if (first == std::string::npos) continue;
                pkg = pkg.substr(first, pkg.find_last_not_of(" \t\r\n") - first + 1);
                if (games.count(pkg) ||
                    std::find(source.packages.begin(), source.packages.end(), pkg) != source.packages.end())
                    throw std::runtime_error("Duplicate package: " + pkg);
                if (source.key.empty()) source.key = pkg;
                source.packages.push_back(pkg);
            }
            for (const auto& name : source.packages) games.emplace(name, modes);
            if (!source.key.empty()) {
                if (source.key == "default") source.name.clear();
                sources.push_back(std::move(source));
            }
            } catch (const std::exception& e) {
                const char* pkg = game->Attribute("pkg");
                diagnostics.push_back(std::string(pkg ? pkg : "missing") + ": Skipped: " + e.what());
            }
        }
        if (!games.count("default")) throw std::runtime_error("Missing default game");
        for (const auto& [alias, target] : overlay.aliases) {
            for (auto& source : sources) {
                if (std::find(source.packages.begin(), source.packages.end(), target.profile) == source.packages.end()) continue;
                if (std::find(source.packages.begin(), source.packages.end(), alias) == source.packages.end())
                    source.packages.push_back(alias);
                break;
            }
        }
        std::string aliasDiagnostics;
        aliasesValid(&aliasDiagnostics);
        if (!aliasDiagnostics.empty()) diagnostics.push_back(aliasDiagnostics);
        return true;
    } catch (const std::exception& e) { *error = e.what(); return false; }
}

bool Policy::aliasesValid(std::string* error) const {
    bool valid = true;
    for (const auto& [pkg, alias] : overlay.aliases) {
        if (games.count(pkg)) {
            *error += "Shadowed alias " + pkg + " -> " + alias.profile + ": Own stock entry takes precedence; ";
        }
        if (!games.count(alias.profile)) {
            *error += "Dangling alias " + pkg + " -> " + alias.profile + "; "; valid = false;
        }
        if (overlay.aliases.count(alias.profile)) {
            *error += "Chained alias " + pkg + " -> " + alias.profile + "; "; valid = false;
        }
    }
    return valid;
}

void Policy::resolve(const Opps& actual, const std::array<int, 2>& coreCounts, uint64_t present) {
    if (mResolved) return;
    mUnresolved = std::make_shared<Policy>(*this);
    mUnresolved->resetArchiveRegistry();
    mResolved = true;
    mCores = coreCounts;
    mPresent = present;
    Opps tables = actual;
    for (int r = 0; r < 3; ++r) {
        auto& table = tables[r];
        table.erase(std::remove_if(table.begin(), table.end(), [](int f) { return f <= 0; }), table.end());
        std::sort(table.begin(), table.end());
        table.erase(std::unique(table.begin(), table.end()), table.end());
        if (r == 2) std::reverse(table.begin(), table.end());
    }
    mTables = tables;
    for (auto& [pkg, modes] : games) for (auto& [name, mode] : modes) {
        auto& hints = mode.perfHints;
        const auto context = pkg + "/" + name;
        hints.erase(std::remove_if(hints.begin(), hints.end(), [&](PerfHint& hint) {
            if (hint.opcode == kGoldCores || hint.opcode == kPrimeCores) {
                const int count = coreCounts[hint.opcode == kGoldCores ? 0 : 1];
                if (count > 0 && hint.value >= 0 && hint.value <= count) return false;
                diagnostics.push_back(context + "/PerfHint " +
                    (hint.opcode == kGoldCores ? "0x41000000" : "0x41000200") + ": Value out of topology range");
                return true;
            }
            if (hint.opcode != kGpuDefault) return false;
            const int wanted = std::min(mDeclared[2][hint.value], overlay.ceilings[2]);
            for (size_t i = 0; i < tables[2].size(); ++i) if (tables[2][i] <= wanted) {
                hint.value = i;
                return false;
            }
            diagnostics.push_back(context + "/PerfHint 0x42800000: No safe OPP");
            return true;
        }), hints.end());
    }
    for (auto& [pkg, modes] : games) for (auto& [name, mode] : modes) {
        const auto& sourceBands = mode.bands;
        auto adjusted = [&](const auto& deltas) {
            auto bands = sourceBands;
            if (deltas) for (auto& b : bands) for (int r = 0; r < 3; ++r) {
            const int last = static_cast<int>(mDeclared[r].size()) - 1;
            for (int* index : {&b.bounds[r].floor, &b.bounds[r].ceiling}) {
                // Omitted indices are never adjusted; normal safety caps still apply below.
                if (*index == -1) continue;
                const int64_t shifted = static_cast<int64_t>(*index) +
                        (r == 2 ? -static_cast<int64_t>((*deltas)[r]) : (*deltas)[r]);
                *index = std::clamp<int64_t>(shifted, 0, last);
            }
            }
            return bands;
        };
        mode.boostedBands = adjusted(mode.fpsAdjust);
        mode.jankBands = adjusted(mode.jankAdjust);
        std::vector<Band*> rows;
        for (auto* bands : {&mode.bands, &mode.boostedBands, &mode.jankBands})
            for (auto& b : *bands) rows.push_back(&b);
        for (auto& [id, scene] : mode.scenes) rows.push_back(&scene.frequencies);
        for (auto row : rows) {
            auto& b = *row;
            for (int r = 0; r < 3; ++r) {
                auto& bound = b.bounds[r];
                const auto& declared = mDeclared[r];
                const auto& table = tables[r];
                if (table.empty()) {
                    diagnostics.push_back(pkg + "/" + name + "/" + kNames[r] + ": Missing OPP table");
                    bound = {}; b.units[r] = {}; continue;
                }
                const int last = static_cast<int>(declared.size()) - 1;
                const Bounds original = bound;
                // -1 omits a request. All other indices are independently bounded;
                // a bad floor must never discard an otherwise valid ceiling.
                if (bound.floor != -1) bound.floor = std::clamp(bound.floor, 0, last);
                if (bound.ceiling != -1) bound.ceiling = std::clamp(bound.ceiling, 0, last);
                if (bound.floor != original.floor || bound.ceiling != original.ceiling) {
                    diagnostics.push_back(pkg + "/" + name + "/" + kNames[r] + " temp=" + std::to_string(b.temperature) +
                        ": Clamped indices " + std::to_string(original.floor) + "_" + std::to_string(original.ceiling) +
                        " -> " + std::to_string(bound.floor) + "_" + std::to_string(bound.ceiling));
                }
                // Both bounds are expressed as frequencies until the last conversion. Never
                // round a request upward or let a floor exceed the hard/effective ceiling.
                auto roundDown = [&](int wanted) {
                    int found = -1;
                    for (int f : table) if (f <= wanted) found = std::max(found, f);
                    return found;
                };
                int ceiling = roundDown(std::min(bound.ceiling < 0 ? overlay.ceilings[r] : declared[bound.ceiling], overlay.ceilings[r]));
                int floor = bound.floor < 0 ? -1 : roundDown(std::min(declared[bound.floor], ceiling));
                if (ceiling < 0 || (bound.floor >= 0 && floor < 0)) {
                    diagnostics.push_back(pkg + "/" + name + "/" + kNames[r] + ": No safe OPP");
                    bound = {}; b.units[r] = {}; continue;
                }
                b.units[r] = {floor, ceiling};
                if (r == 2) {
                    bound.floor = floor < 0 ? -1 : std::find(table.begin(), table.end(), floor) - table.begin();
                    bound.ceiling = std::find(table.begin(), table.end(), ceiling) - table.begin();
                } else {
                    bound.floor = floor < 0 ? -1 : floor / 1000;
                    bound.ceiling = ceiling / 1000;
                }
            }
        }
    }
}

Selection Policy::select(const std::string& pkg, int mode, int gpp, bool userProfile) const {
    if (auto runtime = archiveRuntime()) return runtime->select(pkg, mode, gpp, userProfile);
    std::string profile = pkg;
    bool threads = true;
    auto alias = overlay.aliases.find(pkg);
    if (!games.count(pkg) && alias != overlay.aliases.end() && games.count(alias->second.profile) &&
        !overlay.aliases.count(alias->second.profile)) {
        profile = alias->second.profile; threads = alias->second.threadPlacement;
    }
    if (!games.count(profile)) profile = "default";
    const auto& modes = games.at(profile);
    auto mapped = overlay.modes.find(mode);
    std::string name = mapped == overlay.modes.end() ? "Balance" : mapped->second;
    auto selected = userProfile ? modes.end() : modes.find(gppName(name, gpp));
    if (selected == modes.end()) selected = modes.find(name);
    if (selected == modes.end()) selected = modes.find("Balance");
    return {&selected->second, profile, threads, selected->first};
}

std::vector<int> Policy::ladder(int r) const {
    std::vector<int> result;
    for (int f : mTables[r]) if (f <= overlay.ceilings[r]) result.push_back(f);
    if (r == 2) std::reverse(result.begin(), result.end());
    return result;
}

int Policy::positiveCount(const Mode& mode) {
    return std::count_if(mode.bands.begin(), mode.bands.end(), [](const Band& band) { return band.temperature > 0; });
}

size_t Policy::linearBand(const Mode& mode, double temperature, int previous, double hysteresis) {
    if (mode.bands.empty()) return 0;
    size_t selected = 0;
    for (size_t i = 1; i < mode.bands.size(); ++i) if (temperature >= mode.bands[i].temperature) selected = i;
    const size_t prior = previous >= 0 && static_cast<size_t>(previous) < mode.bands.size() ? previous : 0;
    if (prior == selected + 1 && temperature >= mode.bands[prior].temperature - hysteresis) return prior;
    return selected;
}

size_t Policy::band(const Mode& mode, double temperature, int previous, double hysteresis) {
    if (mode.hysteresisDeciC >= 0) hysteresis = mode.hysteresisDeciC / 10.0;
    else if (mode.inheritedHysteresis >= 0) hysteresis = mode.inheritedHysteresis;
    if (mode.linearBands) return linearBand(mode, temperature, previous, hysteresis);
    if (mode.bands.empty()) return 0;
    const size_t positive = positiveCount(mode);
    const size_t prior = previous >= 0 && static_cast<size_t>(previous) < mode.bands.size() ? previous : 0;
    // Match the positive-count branches and adjacent-level cooling guard. The
    // thresholds remain in their original positions; a zero anchor is not removed.
    if (positive == 1) return 0;
    if (positive != 3 && positive != 4) return prior;
    size_t selected = 0;
    for (size_t i = 1; i < positive; ++i) if (temperature >= mode.bands[i].temperature) selected = i;
    if (prior == selected + 1 && temperature >= mode.bands[prior].temperature - hysteresis) return prior;
    return selected;
}

Decision Policy::evaluate(const Mode& mode, std::optional<double> temperature,
                          int64_t sampleAgeMs, int previous, double hysteresis) {
    if (!temperature || !std::isfinite(*temperature) || *temperature < -20 || *temperature > 125 ||
        sampleAgeMs < 0 || sampleAgeMs > 1500) return {};
    Decision decision;
    decision.thermalCase = mode.thermalCase;
    if (!mode.bands.empty()) {
        decision.band = band(mode, *temperature, previous, hysteresis);
    }
    decision.resources = resources(mode, decision.band);
    return decision;
}

std::vector<int> Policy::resources(const Band& band) {
    std::vector<int> args;
    for (int r = 0; r < 3; ++r) {
        if (band.bounds[r].floor >= 0) { args.push_back(kMin[r]); args.push_back(band.bounds[r].floor); }
        if (band.bounds[r].ceiling >= 0) { args.push_back(kMax[r]); args.push_back(band.bounds[r].ceiling); }
    }
    return args;
}

std::vector<int> Policy::resources(const Mode& mode, int band, bool boosted, bool jank) {
    const auto& bands = boosted ? mode.boostedBands : jank ? mode.jankBands : mode.bands;
    auto args = band >= 0 && static_cast<size_t>(band) < bands.size() ? resources(bands[band]) : std::vector<int>{};
    for (const auto& hint : mode.perfHints) { args.push_back(hint.opcode); args.push_back(hint.value); }
    return args;
}

bool Policy::fpsEnabled(const Mode& mode, const std::string& profile, std::optional<int> scene) {
    return mode.fpsAdjust && mode.boostLengthMs > 0 && sceneEnabled(profile, scene);
}

bool Policy::jankEnabled(const Mode& mode, const std::string& profile, std::optional<int> scene) {
    return mode.jankAdjust && mode.jankAdjustTime > 0 && sceneEnabled(profile, scene);
}

bool Policy::sceneEnabled(const std::string& profile, std::optional<int> scene) {
    if (profile == "com.tencent.tmgp.pubgmhd" || profile == "com.tencent.tmgp.projectg")
        return scene && *scene >= 103 && *scene != 110 && *scene != 111;
    if (profile == "com.tencent.tmgp.sgame" || profile == "com.tencent.tmgp.sgamece")
        return scene == 7;
    return true;
}

bool SceneController::report(int64_t now, int scene, const Mode& mode) {
    if (scene < 0 || scene > 100000) return false;
    const bool changed = mScene != scene;
    cancel();
    mScene = scene;
    const auto row = mode.scenes.find(scene);
    if (row != mode.scenes.end()) {
        mRow = &row->second;
        mDeadline = now + mRow->timeMs;
    }
    return changed;
}

std::vector<int> SceneController::resources(int64_t now, const Mode& mode, int band, bool boosted, bool jank) const {
    if (!active(now)) return Policy::resources(mode, band, boosted, jank);
    auto args = Policy::resources(mRow->frequencies);
    for (const auto& hint : mode.perfHints) { args.push_back(hint.opcode); args.push_back(hint.value); }
    return args;
}

void FpsController::reset(int64_t now) {
    mStart = now; invalidate();
}

bool validDropWindow(int lower, int upper) {
    return lower >= 100 && lower <= 985 && upper >= 110 && upper <= 995 && lower % 5 == 0 && upper % 5 == 0 && upper - lower >= 10;
}

bool FpsController::sample(int64_t now, float fps, bool enabled, int boostMs, int /*sensitivity*/, int lowerPermille, int upperPermille) {
    const bool chosen = validDropWindow(lowerPermille, upperPermille);
    const double lower = chosen ? lowerPermille / 1000.0 : 0.60;
    const double keep = chosen ? upperPermille / 1000.0 : 0.965;
    if (!enabled || boostMs <= 0 || now - mStart < 3000 || !std::isfinite(fps) || fps < 0) return false;
    const auto last = (mHead + mCount + mSamples.size() - 1) % mSamples.size();
    if (mCount && now - mSamples[last].time < 400) return false;
    const float previous = mCount ? mSamples[last].fps : 0;
    // Retain the last five admitted samples, including rejected low/outlier values.
    if (mCount == mSamples.size()) { mHead = (mHead + 1) % mSamples.size(); --mCount; }
    mSamples[(mHead + mCount) % mSamples.size()] = {now, fps}; ++mCount;
    float total = 0;
    for (float value : history()) total += value;
    const double mean = total / 5.0f;
    // Rejected low/outlier samples remain in the time window.
    if (fps < 10 || previous - fps > previous * 0.8 || active(now) ||
        fps <= lower * mean || fps >= keep * mean) return false;
    mBoostUntil = now + boostMs;
    return true;
}

std::array<float, 5> FpsController::history() const {
    std::array<float, 5> result{};
    const auto count = std::min(result.size(), mCount);
    for (size_t i = 0; i < count; ++i)
        result[result.size() - count + i] = mSamples[(mHead + mCount - count + i) % mSamples.size()].fps;
    return result;
}

int coreCount(const std::string& relatedCpus) {
    std::istringstream input(relatedCpus);
    std::set<int> cpus;
    int cpu;
    while (input >> cpu) {
        if (cpu < 0 || cpu >= 64 || !cpus.insert(cpu).second) return 0;
    }
    return input.eof() ? static_cast<int>(cpus.size()) : 0;
}

uint64_t cpuMask(const std::string& relatedCpus) {
    std::istringstream input(relatedCpus);
    uint64_t mask = 0;
    int cpu;
    while (input >> cpu) {
        if (cpu < 0 || cpu >= 64 || (mask >> cpu & 1)) return 0;
        mask |= 1ULL << cpu;
    }
    return input.eof() ? mask : 0;
}
} // namespace gameperf
