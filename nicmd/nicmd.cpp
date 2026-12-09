// SPDX-License-Identifier: Apache-2.0

#include "NetDeviceManager.h"

#include <dlfcn.h>
#include <pthread.h>
#include <signal.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>

extern "C" int ds_change_user_cap(int32_t uid, int32_t gid, uint64_t mask);

namespace Nicm {

enum log_level : int32_t {
    LOG_VERBOSE = 0,
    LOG_NORMAL = 1,
    LOG_EVENT = 2,
    LOG_STATUS = 3,
    LOG_ERROR = 4,
};

enum log_type : int32_t {
    LOG_INTERNAL = 2,
    LOG_ALL = 4,
};

class LogMgr {
  public:
    static LogMgr* getInstance();
    static void setProcessName(std::string name);
    void doLog(log_level level, const char* file, unsigned line, const char* format, ...);
    void setLogLevel(log_level level);
    void enableLog(log_type type);
    void disableLog(log_type type);
};

class ConfigurationManager {
  public:
    static ConfigurationManager* getInstance();
    static void cleanup();
    int32_t getKfcMode() const;
    int32_t getUplinkPriority() const;
};

class ModuleMgr {
  public:
    static ModuleMgr* getInstance();
    bool enableModule(std::string name);
};

class CommandQueue {
  public:
    static CommandQueue* getInstance();
    static void release();
    void cleanup();
};

class NicmRecovery {
  public:
    static NicmRecovery* getInstance();
    int init();
    void deinit();
};

}  // namespace Nicm

namespace {

using namespace Nicm;
using namespace std::string_literals;

[[gnu::used]] std::string ipWrapper = "/system/bin/ip-wrapper-1.0"s;
NetDeviceManager* deviceManager;
std::condition_variable mainThreadReady;
std::atomic<bool> stopRequested{false};
volatile sig_atomic_t logLevel = LOG_NORMAL;

void handleInterrupt(int signalNumber) {
    LogMgr::getInstance()->doLog(LOG_EVENT, __FILE_NAME__, __LINE__, "Signal received: %d", signalNumber);
    if (signalNumber == SIGINT && deviceManager != nullptr) {
        stopRequested.store(true, std::memory_order_relaxed);
        mainThreadReady.notify_one();
        return;
    }
    LogMgr::getInstance()->doLog(LOG_NORMAL, __FILE_NAME__, __LINE__,
                                 "SIGINT not received or Nicmd Uninitalized!");
}

void toggleVerboseLogging(int) {
    const auto previousLevel = logLevel;
    auto* log = LogMgr::getInstance();
    if (previousLevel != LOG_VERBOSE) {
        log->setLogLevel(LOG_VERBOSE);
        logLevel = LOG_VERBOSE;
        LogMgr::getInstance()->doLog(LOG_EVENT, __FILE_NAME__, __LINE__, "Start verbose logging");
    } else {
        log->setLogLevel(LOG_NORMAL);
        logLevel = LOG_NORMAL;
        LogMgr::getInstance()->doLog(LOG_EVENT, __FILE_NAME__, __LINE__, "Stop verbose logging");
    }
}

void initializeDeviceManager() {
    deviceManager = new NetDeviceManager;
    auto* config = ConfigurationManager::getInstance();
    if (config != nullptr) {
        if (config->getKfcMode() != 0) {
            ModuleMgr::getInstance()->enableModule("TC"s);
        }
        if (config->getUplinkPriority() != 0) {
            ModuleMgr::getInstance()->enableModule("ULPrio"s);
        }
    }
    ModuleMgr::getInstance()->enableModule("ModemProxy"s);
    deviceManager->initialize();
}

struct MainThread {
    std::mutex mutex;

    ~MainThread() { delete deviceManager; }

    void blockMainThread() {
        LogMgr::getInstance()->doLog(LOG_NORMAL, __FILE_NAME__, __LINE__, "%s Started", __func__);
        std::unique_lock lock(mutex);
        while (!stopRequested.load(std::memory_order_relaxed)) {
            mainThreadReady.wait(lock);
        }
        deviceManager->cleanup();
        LogMgr::getInstance()->doLog(LOG_NORMAL, __FILE_NAME__, __LINE__, "%s Ended", __func__);
    }

    void run() {
        sigset_t mask{};
        sigset_t oldMask{};
        sigemptyset(&mask);
        sigaddset(&mask, SIGINT);
        if (pthread_sigmask(SIG_BLOCK, &mask, &oldMask) != 0) {
            LogMgr::getInstance()->doLog(LOG_STATUS, __FILE_NAME__, __LINE__, "Setting sigmask to block failed");
            std::exit(1);
        }
        initializeDeviceManager();
        if (pthread_sigmask(SIG_SETMASK, &oldMask, nullptr) != 0) {
            LogMgr::getInstance()->doLog(LOG_STATUS, __FILE_NAME__, __LINE__,
                                         "Setting sigmask back to old sigset failed");
            std::exit(1);
        }
        signal(SIGINT, handleInterrupt);
        signal(SIGUSR1, toggleVerboseLogging);
        blockMainThread();
    }
};

static_assert(sizeof(MainThread) == 0x28);

void checkForInternalLogging() {
    void* handle = dlopen("libnicm_check.so", RTLD_NOW);
    if (handle == nullptr) {
        return;
    }
    using CheckInternal = int (*)(const char*);
    auto check = reinterpret_cast<CheckInternal>(dlsym(handle, "checkInternal"));
    if (check != nullptr && check("1.0.1") == 0) {
        LogMgr::getInstance()->enableLog(LOG_INTERNAL);
    }
    dlclose(handle);
}

}  // namespace

int main(int, char** argv) {
    const auto nameLength = std::strlen(argv[0]);
    if (nameLength > std::string{}.max_size()) {
        throw std::length_error("basic_string");
    }
    LogMgr::setProcessName(std::string(argv[0], nameLength));
    auto* queue = CommandQueue::getInstance();
    if (queue == nullptr) {
        LogMgr::getInstance()->doLog(LOG_ERROR, __FILE_NAME__, __LINE__, "Failed to initialize command queue");
        return -1;
    }
    if (ds_change_user_cap(1001, 1001, 0x1000003000ULL) != 0) {
        LogMgr::getInstance()->doLog(LOG_ERROR, __FILE_NAME__, __LINE__,
                                     "%s(): failed to change UID and capabilities!", __func__);
    }
    LogMgr::getInstance()->setLogLevel(LOG_NORMAL);
    checkForInternalLogging();
    LogMgr::getInstance()->doLog(LOG_STATUS, __FILE_NAME__, __LINE__, "Nicmd Starting...");

    NicmRecovery* recovery = nullptr;
    MainThread* mainThread = nullptr;
    if (ConfigurationManager::getInstance() == nullptr) {
        LogMgr::getInstance()->doLog(LOG_ERROR, __FILE_NAME__, __LINE__,
                                     "Failed to initialize ConfigurationManager");
    } else {
        recovery = NicmRecovery::getInstance();
        if (recovery == nullptr) {
            LogMgr::getInstance()->doLog(LOG_ERROR, __FILE_NAME__, __LINE__,
                                         "Failed to initialize NicmRecovery");
        } else {
            if (recovery->init() != 0) {
                LogMgr::getInstance()->doLog(LOG_ERROR, __FILE_NAME__, __LINE__,
                                             "%s(): Failed to init nicmRecovery", __func__);
                recovery->deinit();
                // Deinit destroys the provider's singleton.
                recovery = nullptr;
            }
            mainThread = new MainThread;
            mainThread->run();
        }
        ConfigurationManager::cleanup();
    }
    queue->cleanup();
    CommandQueue::release();
    if (recovery != nullptr) {
        recovery->deinit();
    }
    delete mainThread;
    LogMgr::getInstance()->doLog(LOG_STATUS, __FILE_NAME__, __LINE__, "Nicmd Exiting...");
    LogMgr::getInstance()->disableLog(LOG_ALL);
    return 0;
}
