// SPDX-License-Identifier: Apache-2.0

package vendor.lenovo.hardware.pen;

// Extension of the Lineage accessories service. Only a confirmed pairing or a
// reconnect to a bonded pen may request a connection.
@VintfStability
interface IPen {
    void update(String address, String name, int level, boolean connect);
}
