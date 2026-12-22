// SPDX-License-Identifier: GPL-3.0-or-later
// Android only: Filament's EGL platform needs the JavaVM. The Kotlin side loads this library
// with System.loadLibrary("aiocad_core") before anything else, so JNI_OnLoad runs here.
#include <jni.h>

namespace filament {
// Declared in Filament's private utils/VirtualMachineEnv.h (not shipped in the prebuilt package);
// the definition lives in libutils.a of the same release.
class VirtualMachineEnv {
 public:
  static jint JNI_OnLoad(JavaVM* vm) noexcept;
};
}  // namespace filament

extern "C" JNIEXPORT jint JNI_OnLoad(JavaVM* vm, void*) {
  filament::VirtualMachineEnv::JNI_OnLoad(vm);
  return JNI_VERSION_1_6;
}
