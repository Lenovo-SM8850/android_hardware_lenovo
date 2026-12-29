// SPDX-License-Identifier: Apache-2.0

package io.github.miner7222.halo

enum class RingOutput {
    /** Hold a black effect, which also hides the notification and battery lights. */
    MUTED,
    EFFECT,
    /** Leave the ring to the notification and battery lights. */
    RELEASED,
}

fun ringOutput(ownerInFront: Boolean, ringEnabled: Boolean, interactive: Boolean, powerSave: Boolean) =
    when {
        !ownerInFront -> RingOutput.RELEASED
        !ringEnabled -> RingOutput.MUTED
        interactive && !powerSave -> RingOutput.EFFECT
        else -> RingOutput.RELEASED
    }
