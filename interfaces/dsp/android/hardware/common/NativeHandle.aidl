// SPDX-License-Identifier: Apache-2.0
// Parse-only declaration for the platform NativeHandle dependency.
package android.hardware.common;

@VintfStability
parcelable NativeHandle {
    ParcelFileDescriptor[] fds;
    int[] ints;
}
