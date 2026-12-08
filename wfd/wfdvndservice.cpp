// SPDX-License-Identifier: Apache-2.0

#include <android/log.h>
#include <binder/IPCThreadState.h>
#include <binder/ProcessState.h>
#include <minijail.h>
#include <utils/RefBase.h>

class BnHDCPFactoryImp : public virtual android::RefBase {
public:
    static android::sp<BnHDCPFactoryImp> startService();
};

int main(int, char**) {
    static constexpr char kLogTag[] = "wfdvnd-service";

    __android_log_print(ANDROID_LOG_WARN, kLogTag, "Setup minijail");
    android::SetUpMinijail("/vendor/etc/seccomp_policy/wfdvndservice.policy", "");

    __android_log_print(ANDROID_LOG_WARN, kLogTag, "Start wfdvndservice");
    android::ProcessState::initWithDriver("/dev/vndbinder");

    const auto factory = BnHDCPFactoryImp::startService();
    android::IPCThreadState::self()->joinThreadPool(true);
    __android_log_print(ANDROID_LOG_WARN, kLogTag, "WFD vnd service thread joined");

    return 0;
}
