// SPDX-License-Identifier: Apache-2.0

#pragma once

namespace lenovo::lightring {

enum class RingOwner { NOTIFICATION, EFFECT, STANDARD };

// A notification light interrupts an effect, except the black one that keeps the ring off.
// STANDARD leaves the choice to the priority of the standard lights.
constexpr RingOwner ringOwner(bool hasEffect, bool effectIsBlack, bool notification) {
    if (hasEffect && (effectIsBlack || !notification)) return RingOwner::EFFECT;
    return notification ? RingOwner::NOTIFICATION : RingOwner::STANDARD;
}

static_assert(ringOwner(true, true, true) == RingOwner::EFFECT);
static_assert(ringOwner(true, true, false) == RingOwner::EFFECT);
static_assert(ringOwner(true, false, true) == RingOwner::NOTIFICATION);
static_assert(ringOwner(true, false, false) == RingOwner::EFFECT);
static_assert(ringOwner(false, false, true) == RingOwner::NOTIFICATION);
static_assert(ringOwner(false, false, false) == RingOwner::STANDARD);

}  // namespace lenovo::lightring
