// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "GoodixHal.h"

#include <algorithm>
#include <bit>
#include <optional>
#include <span>
#include <vector>

namespace aidl::android::hardware::biometrics::fingerprint {

struct HatFields {
    int64_t challenge;
    int64_t userId;
    int64_t authenticatorId;
    int32_t authenticatorType;
    int64_t timestamp;
};

template <class Number>
constexpr auto networkOrder(Number value) {
    auto bytes = std::bit_cast<std::array<uint8_t, sizeof(Number)>>(value);
    if constexpr (std::endian::native == std::endian::little) {
        std::ranges::reverse(bytes);
    }
    return bytes;
}

template <class Number>
constexpr Number readNetworkOrder(std::array<uint8_t, sizeof(Number)> bytes) {
    if constexpr (std::endian::native == std::endian::little) {
        std::ranges::reverse(bytes);
    }
    return std::bit_cast<Number>(bytes);
}

inline std::optional<hw_auth_token_t> encodeHat(const HatFields& hat, std::span<const uint8_t> mac) {
    hw_auth_token_t token{};
    if (mac.size() != token.mac.size()) {
        return std::nullopt;
    }
    token.challenge = std::bit_cast<decltype(token.challenge)>(hat.challenge);
    token.userId = std::bit_cast<decltype(token.userId)>(hat.userId);
    token.authenticatorId = std::bit_cast<decltype(token.authenticatorId)>(hat.authenticatorId);
    token.authenticatorType = networkOrder(hat.authenticatorType);
    token.timestamp = networkOrder(hat.timestamp);
    std::ranges::copy(mac, token.mac.begin());
    return token;
}

inline HatFields decodeHat(const hw_auth_token_t& token) {
    return {
        std::bit_cast<int64_t>(token.challenge),
        std::bit_cast<int64_t>(token.userId),
        std::bit_cast<int64_t>(token.authenticatorId),
        readNetworkOrder<int32_t>(token.authenticatorType),
        readNetworkOrder<int64_t>(token.timestamp),
    };
}

struct MappedCode {
    int8_t aidl;
    int32_t vendor;
};

constexpr MappedCode mapError(int32_t raw) {
    if (raw >= 1000) return {7, raw - 1000};
    if (raw >= 1 && raw <= 6) return {static_cast<int8_t>(raw), 0};
    return {2, 0};
}

constexpr MappedCode mapAcquired(int32_t raw) {
    if (raw >= 1000) return {7, raw - 1000};
    if (raw >= 0 && raw <= 5) return {static_cast<int8_t>(raw + 1), 0};
    return {3, 0};
}

inline std::vector<int32_t> enrollmentIds(const std::array<int32_t, 5>& ids) {
    return {ids.begin(), std::ranges::find(ids, 0)};
}

}  // namespace aidl::android::hardware::biometrics::fingerprint
