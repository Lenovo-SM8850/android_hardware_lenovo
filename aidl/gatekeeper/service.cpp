// SPDX-License-Identifier: Apache-2.0

namespace aidl::android::hardware::gatekeeper {
int initAidlService(char** argv);
}

int main(int /*argc*/, char** argv) {
    return aidl::android::hardware::gatekeeper::initAidlService(argv);
}
