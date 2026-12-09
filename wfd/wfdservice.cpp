// SPDX-License-Identifier: Apache-2.0

#include <android/log.h>
#include <binder/IPCThreadState.h>
#include <binder/ProcessState.h>
#include <execinfo.h>
#include <minijail.h>
#include <signal.h>
#include <stdlib.h>

class WiFiDisplayService {
public:
    static void publishService();
};

static void crashHandler(int) {
    void* frames[30] = {};
    const int count = backtrace(frames, 30);
    char** symbols = nullptr;
    if (count != 0) {
        symbols = backtrace_symbols(frames, count);
        if (symbols == nullptr) {
            __android_log_print(ANDROID_LOG_ERROR, nullptr, "Error: backtrace_symbols failed");
            exit(1);
        }

        __android_log_print(ANDROID_LOG_ERROR, nullptr,
                            "######################### CRASH BACKTRACE START #########################");
        for (int i = 0; i != count; ++i) {
            __android_log_print(ANDROID_LOG_ERROR, nullptr, "DEBUG:        #%i        %s", i,
                                symbols[i]);
        }
        __android_log_print(ANDROID_LOG_ERROR, nullptr,
                            "######################### CRASH BACKTRACE END #########################");
    }
    free(symbols);
    exit(1);
}

int main(int, char**) {
    signal(SIGILL, crashHandler);
    signal(SIGABRT, crashHandler);
    signal(SIGFPE, crashHandler);
    signal(SIGSEGV, crashHandler);
    signal(SIGPIPE, crashHandler);

    __android_log_print(ANDROID_LOG_ERROR, nullptr, "Entered main routine of WiFiDisplayService");
    __android_log_print(ANDROID_LOG_ERROR, nullptr, "WiFiDisplayService (64-bit) starting...");
    android::SetUpMinijail("/system_ext/etc/seccomp_policy/wfdservice64.policy", "");

    WiFiDisplayService::publishService();
    const auto process = android::ProcessState::self();
    if (process != nullptr) {
        process->startThreadPool();
    } else {
        __android_log_print(ANDROID_LOG_ERROR, nullptr, "startThreadPool Failed");
    }
    android::IPCThreadState::self()->joinThreadPool(true);
    __android_log_print(ANDROID_LOG_ERROR, nullptr, "Exiting main routine of WiFiDisplayService");
    return 0;
}
