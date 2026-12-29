// SPDX-License-Identifier: Apache-2.0

package io.github.miner7222.halo

fun testRingPolicy() {
    for (bits in 0 until 16) {
        val owner = bits and 1 != 0
        val enabled = bits and 2 != 0
        val interactive = bits and 4 != 0
        val saver = bits and 8 != 0
        val expected = if (!owner) RingOutput.RELEASED
            else if (!enabled) RingOutput.MUTED
            else if (bits == 7) RingOutput.EFFECT
            else RingOutput.RELEASED
        check(ringOutput(owner, enabled, interactive, saver) == expected) { "Wrong ring output for $bits" }
    }
}
