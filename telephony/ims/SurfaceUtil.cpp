// SPDX-License-Identifier: Apache-2.0

#include <android_runtime/android_view_Surface.h>
#include <gui/Surface.h>
#include <jni.h>

extern "C" JNIEXPORT jboolean JNICALL Java_com_qualcomm_ims_vt_ImsMedia_nativeHaveSameParent(
    JNIEnv* env, jclass, jobject first, jobject second) {
    if (!first || !second) return JNI_FALSE;

    auto a = android::android_view_Surface_getSurface(env, first);
    if (env->ExceptionCheck()) return JNI_FALSE;
    auto b = android::android_view_Surface_getSurface(env, second);
    if (env->ExceptionCheck()) return JNI_FALSE;
    return android::Surface::areSurfacesEquivalent(a, b);
}
