// JNI shim between the Kotlin plugin and the engine's C ABI (Android only).
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <jni.h>

#include <mutex>
#include <string>

#include "omnicad_core.h"

namespace {

struct Instance {
  oc_viewport* viewport = nullptr;
  ANativeWindow* window = nullptr;  // owned reference
  std::mutex mutex;
};

std::string gLastError;
std::mutex gErrorMutex;

void setError(const char* msg) {
  std::lock_guard<std::mutex> lock(gErrorMutex);
  gLastError = msg ? msg : "";
}

Instance* from(jlong handle) { return reinterpret_cast<Instance*>(handle); }

}  // namespace

extern "C" {

JNIEXPORT jlong JNICALL Java_dev_omnicad_omnicad_1viewport_NativeBridge_create(JNIEnv* env, jobject, jobject surface,
                                                                               jint width, jint height) {
  ANativeWindow* window = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
  if (!window) {
    setError("no native window for surface");
    return 0;
  }
  auto* inst = new Instance();
  inst->window = window;
  oc_viewport_desc desc{};
  desc.backend = OC_BACKEND_DEFAULT;
  desc.native_window = window;
  desc.width = static_cast<uint32_t>(width);
  desc.height = static_cast<uint32_t>(height);
  if (oc_viewport_create(&desc, &inst->viewport) != OC_OK) {
    setError(oc_last_error());
    ANativeWindow_release(window);
    delete inst;
    return 0;
  }
  oc_viewport_request_frame(inst->viewport);
  return reinterpret_cast<jlong>(inst);
}

JNIEXPORT jlong JNICALL Java_dev_omnicad_omnicad_1viewport_NativeBridge_viewportPointer(JNIEnv*, jobject, jlong h) {
  return h ? reinterpret_cast<jlong>(from(h)->viewport) : 0;
}

JNIEXPORT jint JNICALL Java_dev_omnicad_omnicad_1viewport_NativeBridge_backend(JNIEnv*, jobject, jlong h) {
  return h ? static_cast<jint>(oc_viewport_backend(from(h)->viewport)) : 0;
}

JNIEXPORT jboolean JNICALL Java_dev_omnicad_omnicad_1viewport_NativeBridge_setSurface(JNIEnv* env, jobject, jlong h,
                                                                                    jobject surface, jint width,
                                                                                    jint height) {
  if (!h) return JNI_FALSE;
  Instance* inst = from(h);
  std::lock_guard<std::mutex> lock(inst->mutex);
  ANativeWindow* next = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
  // Blocks until the engine has dropped its swapchain on the old window.
  const int32_t rc = oc_viewport_set_native_window(inst->viewport, next, 0, static_cast<uint32_t>(width),
                                                   static_cast<uint32_t>(height));
  if (inst->window) ANativeWindow_release(inst->window);
  inst->window = next;
  if (rc != OC_OK) {
    setError(oc_last_error());
    return JNI_FALSE;
  }
  return JNI_TRUE;
}

JNIEXPORT void JNICALL Java_dev_omnicad_omnicad_1viewport_NativeBridge_destroy(JNIEnv*, jobject, jlong h) {
  if (!h) return;
  Instance* inst = from(h);
  oc_viewport_destroy(inst->viewport);
  if (inst->window) ANativeWindow_release(inst->window);
  delete inst;
}

JNIEXPORT jstring JNICALL Java_dev_omnicad_omnicad_1viewport_NativeBridge_lastError(JNIEnv* env, jobject) {
  std::lock_guard<std::mutex> lock(gErrorMutex);
  return env->NewStringUTF(gLastError.c_str());
}

}  // extern "C"
