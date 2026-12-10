// SPDX-License-Identifier: Apache-2.0

#include <android/binder_process.h>
#include <dlfcn.h>
#include <hidl/HidlTransportSupport.h>
#include <signal.h>
#include <unistd.h>

#include <cstddef>
#include <memory>
#include <string>

class IImsService {
public:
    virtual ~IImsService() = default;
    virtual void initialize(IImsService* mainService) = 0;
    virtual void startService() = 0;
};

class LocalLogBuffer {
public:
    void setBufferSize(size_t size);
    void startService();
    void setName(std::string name);
    void swapQueues();
    void captureLogDump(std::string reason);
};

class ImsLog {
public:
    static ImsLog* getInstance();
    bool isDebuggableBuild();
    static void printLog(int level, const char* file, int line, const char* fmt, ...);
};

std::shared_ptr<IImsService> getImsMainInstance();
LocalLogBuffer* getLogBuffInst();

namespace {

using InitImsServiceFn = IImsService* (*)();

std::shared_ptr<IImsService> gImsMain;

const char* signalName(int sig) {
    switch (sig) {
        case SIGINT:
            return "SIGINT";
        case SIGQUIT:
            return "SIGQUIT";
        case SIGABRT:
            return "SIGABRT";
        case SIGBUS:
            return "SIGBUS";
        case SIGSEGV:
            return "SIGSEGV";
        default:
            return "UNKNOWN";
    }
}

void handleSignal(int sig) {
    const char* name = signalName(sig);
    ImsLog::printLog(2, __FILE__, __LINE__, "imsdaemon received signal %s (%d)", name, sig);
    if (auto* logBuf = getLogBuffInst()) {
        logBuf->swapQueues();
        logBuf->captureLogDump(std::string(name));
    }
    signal(sig, SIG_DFL);
    raise(sig);
}

void installSignalHandlers() {
    constexpr int kSignals[] = {SIGBUS, SIGABRT, SIGSEGV, SIGINT, SIGQUIT};
    struct sigaction sa {};
    sa.sa_handler = handleSignal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESETHAND;

    for (const int sig : kSignals) {
        if (sigaction(sig, &sa, nullptr) != 0) {
            ImsLog::printLog(2, __FILE__, __LINE__, "sigaction failed for signal %d", sig);
        }
    }
}

}  // namespace

int main() {
    gImsMain = getImsMainInstance();
    ImsLog::printLog(1, __FILE__, __LINE__, "%s:Started ===", "IMS Daemon Main");

    android::hardware::configureRpcThreadpool(1, false);
    ABinderProcess_setThreadPoolMaxThreadCount(1);
    ABinderProcess_startThreadPool();

    if (auto* logBuf = getLogBuffInst()) {
        logBuf->setBufferSize(1500);
        logBuf->startService();
        logBuf->setName("Main");
    }

    if (auto* imsLog = ImsLog::getInstance(); imsLog && !imsLog->isDebuggableBuild()) {
        installSignalHandlers();
    }

    if (gImsMain) {
        gImsMain->initialize(nullptr);
        gImsMain->startService();
    }

    void* handle = dlopen("lib-imsservice.so", RTLD_LAZY);
    if (handle == nullptr) {
        const char* err = dlerror();
        if (err != nullptr) {
            ImsLog::printLog(2, __FILE__, __LINE__, "dlopen lib-imsservice.so failed: %s", err);
        }
    } else {
        auto initFn = reinterpret_cast<InitImsServiceFn>(dlsym(handle, "initImsService"));
        if (initFn != nullptr) {
            if (auto* service = initFn()) {
                service->initialize(gImsMain.get());
                service->startService();
            } else {
                ImsLog::printLog(2, __FILE__, __LINE__, "initImsService returned null");
            }
        }
    }

    ABinderProcess_joinThreadPool();
    return 0;
}
