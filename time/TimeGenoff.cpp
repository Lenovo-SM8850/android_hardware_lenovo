// SPDX-License-Identifier: Apache-2.0

#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <ctime>

// Public C entry points consumed by vendor time clients.
struct time_genoff_info {
    uint32_t base;
    void* value;
    uint32_t unit;
    uint32_t operation;
};

namespace {
enum Unit : uint32_t { Milliseconds = 1, Seconds, Julian };
enum Operation : uint32_t { Set, Get, IsSet, Disable, Enable };

struct Packet {
    uint32_t base;
    uint32_t unit;
    uint32_t operation;
    uint32_t reserved;
    uint64_t millis;
    int32_t result;
    uint32_t padding;
};

static_assert(sizeof(time_genoff_info) == 24);
static_assert(offsetof(time_genoff_info, value) == 8);
static_assert(offsetof(time_genoff_info, operation) == 20);
static_assert(sizeof(Packet) == 32 && offsetof(Packet, result) == 24);

bool transact(Packet& packet) {
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    const timeval timeout{10, 0};
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    constexpr char name[] = "\0time_genoff";
    memcpy(address.sun_path, name, sizeof(name) - 1);
    constexpr socklen_t length = offsetof(sockaddr_un, sun_path) + sizeof(name) - 1;

    const bool ok = setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0 &&
                    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) == 0 &&
                    connect(fd, reinterpret_cast<const sockaddr*>(&address), length) == 0 &&
                    TEMP_FAILURE_RETRY(send(fd, &packet, sizeof(packet), MSG_NOSIGNAL)) ==
                            static_cast<ssize_t>(sizeof(packet)) &&
                    TEMP_FAILURE_RETRY(recv(fd, &packet, offsetof(Packet, padding), MSG_WAITALL)) ==
                            static_cast<ssize_t>(offsetof(Packet, padding));
    close(fd);
    return ok;
}

int request(time_genoff_info& info) {
    const uint32_t op = info.operation;
    Packet packet{info.base, Milliseconds, op, 0, 0, -1, 0};
    if (op == Set) {
        if (info.unit == Julian) {
            const time_t epoch = mktime(static_cast<tm*>(info.value));
            if (epoch < 0) return -EINVAL;
            packet.millis = static_cast<uint64_t>(epoch);
        } else {
            memcpy(&packet.millis, info.value, sizeof(packet.millis));
        }
        if (info.unit != Milliseconds &&
            __builtin_mul_overflow(packet.millis, 1000, &packet.millis)) {
            return -EINVAL;
        }
    }
    if (!transact(packet)) return -EINVAL;
    if ((op == Get || op == Set) && packet.result != 0) return -EINVAL;
    if (op == Set) return 0;
    if (op == Get) {
        if (info.unit == Julian) {
            const time_t epoch = packet.millis / 1000;
            return gmtime_r(&epoch, static_cast<tm*>(info.value)) ? 0 : -EINVAL;
        }
        if (info.unit == Seconds) packet.millis /= 1000;
    }
    memcpy(info.value, &packet.millis, sizeof(packet.millis));
    return 0;
}
}  // namespace

extern "C" int time_genoff_operation(time_genoff_info* info) {
    if (!info || !info->value || info->base > 18 || info->operation > IsSet ||
        info->unit < Milliseconds || info->unit > Julian) {
        return -EINVAL;
    }
    return request(*info);
}

extern "C" int time_control_operations(time_genoff_info* info) {
    if (!info || !info->value || (info->operation != Disable && info->operation != Enable)) {
        return -EINVAL;
    }
    return request(*info);
}

extern "C" unsigned long long time_get_from_timetick() {
    uint64_t ticks;
    asm volatile("mrs %0, cntvct_el0" : "=r"(ticks));
    // 19.2 MHz counter. The low field counts 49152 subdivisions of each 1.25 ms period.
    return ((ticks / 24000) << 16) | ((ticks % 24000) * 256 / 125);
}
