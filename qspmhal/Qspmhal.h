// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <aidl/vendor/qti/qspmhal/BnQspmhal.h>

namespace aidl::vendor::qti::qspmhal {

class Qspmhal : public BnQspmhal {
public:
    ~Qspmhal() override;

    ndk::ScopedAStatus getGpuProf(int64_t pid, ProfData* result) override;
    ndk::ScopedAStatus getCpuProf(const std::string& name, ProfData* result) override;
    ndk::ScopedAStatus setAppInfoH(int64_t pid, const std::string& packageName,
                                  const std::string& packageVersion) override;
    ndk::ScopedAStatus setAppProfile(const ParcelableMemory& memory, int64_t size,
                                    const std::string& name, Command command) override;
};

static_assert(sizeof(BnQspmhal) == 0x50 && sizeof(Qspmhal) == 0x50);
static_assert(alignof(BnQspmhal) == 8 && alignof(Qspmhal) == 8);

}
