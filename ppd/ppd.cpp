// SPDX-License-Identifier: Apache-2.0

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>

#include <aidl/vendor/qti/hardware/display/color/IDisplayColor.h>
#include <android/binder_manager.h>
#include <android/log.h>
#include <cutils/sockets.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

using aidl::vendor::qti::hardware::display::color::IDisplayColor;
using aidl::vendor::qti::hardware::display::color::Result;
using aidl::vendor::qti::hardware::display::color::SprModeInfo;

constexpr char kPostprocInfo[] = "postproc_info: %s\n";
constexpr char kPostprocError[] = "postproc_error: %s\n";
constexpr char kDisplayColorInfo[] = "displayColor_info: %s\n";
constexpr char kDisplayColorError[] = "displayColor_error: %s\n";
constexpr char kSocketName[] = "pps";

bool sendDppsCommand(const char* command) {
    char reply[64] = {};
    bool success;
    const int fd = socket_local_client(kSocketName, ANDROID_SOCKET_NAMESPACE_RESERVED, SOCK_STREAM);
    if (fd < 0) {
        __android_log_print(ANDROID_LOG_ERROR, nullptr, "Connecting to socket failed: %s\n",
                            strerror(errno));
        // The command reports success on connect failure or a zero-byte write.
        success = true;
    } else {
        const int written = write(fd, command, strlen(command));
        if (written <= 0) {
            __android_log_print(ANDROID_LOG_ERROR, nullptr,
                                "%s: Failed to send data over socket %s\n", strerror(errno),
                                kSocketName);
            success = written == 0;
        } else {
            success = read(fd, reply, sizeof(reply) - 1) >= 0;
            if (!success) {
                __android_log_print(ANDROID_LOG_ERROR, nullptr,
                                    "%s: Failed to get data over socket %s\n", strerror(errno),
                                    kSocketName);
            }
        }
        close(fd);
    }

    printf(kPostprocInfo, "Response from sendDPPSCommand: ");
    printf(kPostprocInfo, reply);
    return success;
}

std::shared_ptr<IDisplayColor> getDisplayColor() {
    constexpr char kDefaultInstanceSuffix[] = "/default";
    std::string instance;
    instance.append(IDisplayColor::descriptor, strlen(IDisplayColor::descriptor));
    instance.append(kDefaultInstanceSuffix, sizeof(kDefaultInstanceSuffix) - 1);
    if (!AServiceManager_isDeclared(instance.c_str())) {
        printf(kDisplayColorError, "color hal service is not declared");
        return {};
    }

    const ndk::SpAIBinder binder(AServiceManager_waitForService(instance.c_str()));
    auto displayColor = binder.get() ? IDisplayColor::fromBinder(binder) : nullptr;
    if (!displayColor) {
        printf(kDisplayColorError, "color hal service doesn't exist");
    }
    return displayColor;
}

class DisplayColorTester {
  public:
    bool run() {
        if (!init()) {
            printf(kDisplayColorError, "init failed.\n");
            return false;
        }

        const bool readInitialMode = getMode();
        printf(kDisplayColorInfo, readInitialMode ? "getSPRMode API Success \n"
                                                 : "getSPRMode API Failed \n");
        if (!setMode() || !getMode() || mSetMode.mode_id != mReadMode.mode_id) {
            printf(kDisplayColorInfo, "Verify setSPRMode and getSPRMode, data check: FAILED \n");
            return false;
        }

        printf(kDisplayColorInfo, "Verify setSPRMode and getSPRMode, data check: PASSED \n");
        if (!deInit()) {
            printf(kDisplayColorError, "deinit failed.\n");
            return false;
        }
        return true;
    }

  private:
    bool init() {
        mDisplayColor = getDisplayColor();
        if (!mDisplayColor) {
            printf(kDisplayColorError, "cannot access display color hal!");
            return false;
        }

        const auto status = mDisplayColor->init(0, &mContext);
        const bool success = status.isOk();
        if (success) {
            printf(kDisplayColorInfo, "Result from init aidl api : OK ");
        } else {
            printf(kDisplayColorError, "Result from init aidl api : Not OK");
        }
        return success;
    }

    bool deInit() {
        Result result = Result::PERMISSION_DENIED;
        const auto status = mDisplayColor->deInit(mContext, 0, &result);
        const bool success = status.isOk() && result == Result::OK;
        if (success) {
            printf(kDisplayColorInfo, "Result from deInit aidl api : OK ");
        } else {
            printf(kDisplayColorError, "Result from deInit aidl api : Not OK");
        }
        return success;
    }

    bool setMode() {
        mSetMode.mode_id = 0;
        if (!mDisplayColor) {
            printf(kDisplayColorError, "Invalid intf or command is null");
            return false;
        }

        Result result = Result::PERMISSION_DENIED;
        const auto status = mDisplayColor->setSPRMode(mContext, mDisplayId, mSetMode, &result);
        if (!status.isOk() || result != Result::OK) {
            printf(kDisplayColorError, "Result from setSPRMode aidl api : Not OK");
            return false;
        }

        const std::string modeId = std::to_string(mSetMode.mode_id);
        printf(kDisplayColorInfo, "Result from setSPRMode aidl api : OK ");
        printf(kDisplayColorInfo, "Mode id set is : ");
        printf(kDisplayColorInfo, modeId.c_str());
        return true;
    }

    bool getMode() {
        if (!mDisplayColor) {
            printf(kDisplayColorError, "Invalid intf or command is null");
            return false;
        }

        Result result = Result::PERMISSION_DENIED;
        const auto status = mDisplayColor->getSPRMode(mContext, mDisplayId, &mReadMode, &result);
        if (!status.isOk() || result != Result::OK) {
            printf(kDisplayColorError, "Result from getSPRMode aidl api : Not OK");
            return false;
        }

        const std::string modeId = std::to_string(mReadMode.mode_id);
        printf(kDisplayColorInfo, "Result from getSPRMode aidl api : OK ");
        printf(kDisplayColorInfo, "Response from getSPRMode aidl api :");
        printf(kDisplayColorInfo, modeId.c_str());
        return true;
    }

    int32_t mContext = 0;
    int32_t mDisplayId = 0;
    SprModeInfo mSetMode;
    SprModeInfo mReadMode;
    std::shared_ptr<IDisplayColor> mDisplayColor;
};

}  // namespace

int main(int argc, char** argv) {
    if (argc <= 1) {
        printf(kPostprocError, "ppd needs a string argument.\n");
        return 0;
    }
    if (argc != 2) {
        printf(kPostprocError, "ppd needs only one string argument.\n");
        return 0;
    }

    const char* command = argv[1];
    if (!command) {
        printf(kPostprocError, "Invalid Command.\n");
        return 0;
    }

    bool success;
    if (strcmp(command, "IDisplayColorTest") == 0) {
        auto tester = std::make_unique<DisplayColorTester>();
        printf(kPostprocInfo, "displayColorTester Initiated");
        success = tester->run();
        printf(kPostprocInfo, success ? "Command Success \n" : "Command Failed \n");
    } else {
        success = sendDppsCommand(command);
        printf(kPostprocInfo, success ? "Command Success \n" : "Command Failed \n");
    }
    return 0;
}
