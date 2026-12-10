// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

struct hw_device_t;

// Match the type names used by cross-DSO CFI at the module boundary.
struct hw_auth_token_t {
    uint8_t version;
    std::array<uint8_t, 8> challenge;
    std::array<uint8_t, 8> userId;
    std::array<uint8_t, 8> authenticatorId;
    std::array<uint8_t, 4> authenticatorType;
    std::array<uint8_t, 8> timestamp;
    std::array<uint8_t, 32> mac;
};

enum class GoodixEvent : int32_t {
    Error = -1,
    Acquired = 1,
    Enrolled = 3,
    Removed = 4,
    Authenticated = 5,
    Enumerated = 6,
    ChallengeGenerated = 7,
    ChallengeRevoked = 8,
    AuthenticatorIdRetrieved = 9,
    AuthenticatorIdInvalidated = 10,
};

struct fingerprint_msg {
    struct Enrollment {
        int32_t id;
        int32_t remaining;
    };
    struct Authentication {
        int32_t id;
        hw_auth_token_t hat;
    };

    GoodixEvent type;
    union {
        int32_t code;
        int64_t value;
        Enrollment enrollment;
        Authentication authentication;
        std::array<int32_t, 5> ids;
        std::byte storage[88];
    } payload;
};

using GoodixNotify = void (*)(const fingerprint_msg*);

struct fingerprint_device {
    std::byte commonPrefix[0x70];
    int (*close)(hw_device_t*);
    GoodixNotify notify;
    int (*setNotify)(fingerprint_device*, GoodixNotify);
    int (*preEnroll)(fingerprint_device*);
    int (*postEnroll)(fingerprint_device*, uint64_t);
    int (*enroll)(fingerprint_device*, const hw_auth_token_t*);
    int (*getAuthenticatorId)(fingerprint_device*);
    int (*invalidateAuthenticatorId)(fingerprint_device*, uint64_t);
    int (*cancel)(fingerprint_device*);
    int (*enumerate)(fingerprint_device*);
    int (*remove)(fingerprint_device*, uint32_t*, uint32_t);
    int (*setActiveGroup)(fingerprint_device*, uint32_t, const char*);
    int (*authenticate)(fingerprint_device*, uint64_t);
    int (*resetLockout)(fingerprint_device*, const hw_auth_token_t*);
    int (*detectInteraction)(fingerprint_device*);
    std::byte reserved[0x18];
    int (*getSensorType)(fingerprint_device*);
    std::byte tail[0x20];
};

static_assert(sizeof(hw_auth_token_t) == 69);
static_assert(offsetof(hw_auth_token_t, version) == 0);
static_assert(offsetof(hw_auth_token_t, challenge) == 1);
static_assert(offsetof(hw_auth_token_t, userId) == 9);
static_assert(offsetof(hw_auth_token_t, authenticatorId) == 17);
static_assert(offsetof(hw_auth_token_t, authenticatorType) == 25);
static_assert(offsetof(hw_auth_token_t, timestamp) == 29);
static_assert(offsetof(hw_auth_token_t, mac) == 37);

static_assert(sizeof(fingerprint_msg) == 0x60);
static_assert(offsetof(fingerprint_msg, type) == 0x00);
static_assert(offsetof(fingerprint_msg, payload) == 0x08);
static_assert(offsetof(fingerprint_msg, payload.code) == 0x08);
static_assert(offsetof(fingerprint_msg, payload.value) == 0x08);
static_assert(offsetof(fingerprint_msg, payload.enrollment.id) == 0x08);
static_assert(offsetof(fingerprint_msg, payload.enrollment.remaining) == 0x0c);
static_assert(offsetof(fingerprint_msg, payload.authentication.id) == 0x08);
static_assert(offsetof(fingerprint_msg, payload.authentication.hat) == 0x0c);
static_assert(offsetof(fingerprint_msg, payload.ids) == 0x08);

static_assert(sizeof(fingerprint_device) == 0x128);
static_assert(offsetof(fingerprint_device, commonPrefix) == 0x00);
static_assert(offsetof(fingerprint_device, close) == 0x70);
static_assert(offsetof(fingerprint_device, notify) == 0x78);
static_assert(offsetof(fingerprint_device, setNotify) == 0x80);
static_assert(offsetof(fingerprint_device, preEnroll) == 0x88);
static_assert(offsetof(fingerprint_device, postEnroll) == 0x90);
static_assert(offsetof(fingerprint_device, enroll) == 0x98);
static_assert(offsetof(fingerprint_device, getAuthenticatorId) == 0xa0);
static_assert(offsetof(fingerprint_device, invalidateAuthenticatorId) == 0xa8);
static_assert(offsetof(fingerprint_device, cancel) == 0xb0);
static_assert(offsetof(fingerprint_device, enumerate) == 0xb8);
static_assert(offsetof(fingerprint_device, remove) == 0xc0);
static_assert(offsetof(fingerprint_device, setActiveGroup) == 0xc8);
static_assert(offsetof(fingerprint_device, authenticate) == 0xd0);
static_assert(offsetof(fingerprint_device, resetLockout) == 0xd8);
static_assert(offsetof(fingerprint_device, detectInteraction) == 0xe0);
static_assert(offsetof(fingerprint_device, reserved) == 0xe8);
static_assert(offsetof(fingerprint_device, getSensorType) == 0x100);
static_assert(offsetof(fingerprint_device, tail) == 0x108);
