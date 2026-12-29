// SPDX-License-Identifier: Apache-2.0

#define LOG_TAG "DVGraphicBufferMapper"

#include <android/binder_manager.h>
#include <android/hardware/graphics/mapper/IMapper.h>
#include <cutils/native_handle.h>
#include <dlfcn.h>
#include <log/log.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace dolbyvision {
namespace {

constexpr AIMapper_MetadataType kCustomContentMetadata{"QTI", 10029};
constexpr AIMapper_MetadataType kVideoTimestampInfo{"QTI", 10019};

struct CustomContentMetadata {
    uint64_t size;
    uint8_t metadataPayload[42 * 1024];
};

struct VideoTimestampInfo {
    uint32_t enable;
    uint32_t frameNumber;
    int64_t frameTimestampUs;
};

static_assert(sizeof(CustomContentMetadata) == 43016);
static_assert(offsetof(CustomContentMetadata, metadataPayload) == 8);
static_assert(sizeof(VideoTimestampInfo) == 16);
static_assert(offsetof(VideoTimestampInfo, frameTimestampUs) == 8);

const AIMapper* loadMapper() {
    // Keep the HAL loaded for the lifetime of the process.
    void* library = AServiceManager_openDeclaredPassthroughHal("mapper", "qti", RTLD_NOW);
    if (!library) {
        ALOGE("Failed to open mapper/qti");
        return nullptr;
    }

    auto load = reinterpret_cast<decltype(&AIMapper_loadIMapper)>(
            dlsym(library, "AIMapper_loadIMapper"));
    if (!load) {
        ALOGE("Failed to resolve AIMapper_loadIMapper: %s", dlerror());
        return nullptr;
    }

    AIMapper* mapper = nullptr;
    const auto error = load(&mapper);
    if (error != AIMAPPER_ERROR_NONE || !mapper || mapper->version < AIMAPPER_VERSION_5) {
        ALOGE("Failed to load AIMapper v5, error %d", static_cast<int>(error));
        return nullptr;
    }

    return mapper;
}

}  // namespace

class __attribute__((visibility("default"))) DVGraphicBufferMapper {
  public:
    using Metadata = std::optional<std::vector<uint8_t>>;

    DVGraphicBufferMapper();

    int32_t setDolbyVisionMetadata(buffer_handle_t handle, Metadata& metadata);
    int32_t getDolbyVisionMetadata(buffer_handle_t handle, Metadata* metadata, bool& hasHeader);
    int32_t getVideoTimestamp(buffer_handle_t handle, uint64_t& timestamp);
    int32_t importBufferNoValidate(const native_handle_t* rawHandle, buffer_handle_t* outHandle);
    void freeBuffer(buffer_handle_t handle);
    bool getSupportedQtiCustomMetadataFlag();

  private:
    const AIMapper* mMapper;
};

static_assert(sizeof(DVGraphicBufferMapper) == 8);
static_assert(alignof(DVGraphicBufferMapper) == 8);
static_assert(sizeof(DVGraphicBufferMapper::Metadata) == 32);

DVGraphicBufferMapper::DVGraphicBufferMapper() {
    static const AIMapper* const mapper = loadMapper();
    mMapper = mapper;
}

int32_t DVGraphicBufferMapper::setDolbyVisionMetadata(buffer_handle_t handle, Metadata& metadata) {
    if (!mMapper) {
        return -EPIPE;
    }
    if (!metadata) {
        return -EBADMSG;
    }

    auto& data = *metadata;
    if (data.size() < sizeof(CustomContentMetadata)) {
        data.resize(sizeof(CustomContentMetadata));
    }

    const auto error = mMapper->v5.setMetadata(handle, kCustomContentMetadata, data.data(),
                                               data.size());
    if (error != AIMAPPER_ERROR_NONE) {
        ALOGE("Failed to set Dolby Vision metadata: %d", static_cast<int>(error));
        return -EBADMSG;
    }
    return 0;
}

int32_t DVGraphicBufferMapper::getDolbyVisionMetadata(buffer_handle_t handle, Metadata* metadata,
                                                     bool& hasHeader) {
    if (!mMapper) {
        return -EPIPE;
    }
    if (!metadata) {
        return -EBADMSG;
    }

    auto& data = metadata->emplace(sizeof(CustomContentMetadata));
    const int32_t size = mMapper->v5.getMetadata(handle, kCustomContentMetadata, data.data(),
                                                 data.size());
    if (size != static_cast<int32_t>(sizeof(CustomContentMetadata))) {
        return -EBADMSG;
    }

    hasHeader = true;
    return 0;
}

int32_t DVGraphicBufferMapper::getVideoTimestamp(buffer_handle_t handle, uint64_t& timestamp) {
    if (!mMapper) {
        return -EPIPE;
    }

    timestamp = 0;
    VideoTimestampInfo info{};
    const int32_t size = mMapper->v5.getMetadata(handle, kVideoTimestampInfo, &info, sizeof(info));
    if (size != static_cast<int32_t>(sizeof(info))) {
        return -EBADMSG;
    }

    if (info.enable) {
        timestamp = static_cast<uint64_t>(info.frameTimestampUs);
    }
    return 0;
}

int32_t DVGraphicBufferMapper::importBufferNoValidate(const native_handle_t* rawHandle,
                                                    buffer_handle_t* outHandle) {
    if (!mMapper) {
        return -EPIPE;
    }

    return static_cast<int32_t>(mMapper->v5.importBuffer(rawHandle, outHandle));
}

void DVGraphicBufferMapper::freeBuffer(buffer_handle_t handle) {
    if (!mMapper) {
        return;
    }

    const auto error = mMapper->v5.freeBuffer(handle);
    if (error != AIMAPPER_ERROR_NONE) {
        ALOGW("Failed to free buffer: %d", static_cast<int>(error));
    }
}

bool DVGraphicBufferMapper::getSupportedQtiCustomMetadataFlag() {
    return mMapper != nullptr;
}

}  // namespace dolbyvision
