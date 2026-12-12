// SPDX-License-Identifier: Apache-2.0

namespace qc2audio::Platform::IonInfo {

enum class SecureDomain : unsigned int;

unsigned int AlignmentFor(SecureDomain) {
    return 4096;
}

}  // namespace qc2audio::Platform::IonInfo
