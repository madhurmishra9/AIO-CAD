// SPDX-License-Identifier: GPL-3.0-or-later
// JNI shim between the Kotlin plugin and the engine's C ABI (Android only).
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <jni.h>

#include <pthread.h>

#include <mutex>
#include <string>

#include "aiocad_core.h"

namespace {

struct Instance {
  ac_viewport* viewport = nullptr;
  ANativeWindow* window = nullptr;  // owned reference
  std::mutex mutex;
};

std::string gLastError;
std::mutex gErrorMutex;

// Frame notifications: the engine calls onFrame on its render thread; we forward to the static
// Kotlin method NativeBridge.onFrame(handle), which asks Flutter to redraw the texture.
JavaVM* gVm = nullptr;
jclass gBridgeClass = nullptr;  // global ref, looked up on a Java thread (app class loader)
jmethodID gOnFrame = nullptr;
pthread_key_t gDetachKey;
pthread_once_t gDetachOnce = PTHREAD_ONCE_INIT;

// ART aborts if a native thread exits while still attached: detach in a thread-exit destructor.
void detachThread(void*) {
  if (gVm) gVm->DetachCurrentThread();
}
void makeDetachKey() { pthread_key_create(&gDetachKey, detachThread); }

JNIEnv* renderThreadEnv() {
  JNIEnv* env = nullptr;
  if (gVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_OK) return env;
  if (gVm->AttachCurrentThread(&env, nullptr) != JNI_OK) return nullptr;
  pthread_once(&gDetachOnce, makeDetachKey);
  pthread_setspecific(gDetachKey, env);  // non-null value so the destructor runs
  return env;
}

void onFrame(void* user, uint64_t) {
  if (!gVm || !gBridgeClass || !gOnFrame) return;
  JNIEnv* env = renderThreadEnv();
  if (!env) return;
  env->CallStaticVoidMethod(gBridgeClass, gOnFrame, static_cast<jlong>(reinterpret_cast<intptr_t>(user)));
  if (env->ExceptionCheck()) env->ExceptionClear();
}

bool initFrameBridge(JNIEnv* env, jobject bridge) {
  if (gOnFrame) return true;
  env->GetJavaVM(&gVm);
  jclass cls = env->GetObjectClass(bridge);
  gOnFrame = env->GetStaticMethodID(cls, "onFrame", "(J)V");
  if (!gOnFrame) {
    env->ExceptionClear();
    return false;
  }
  gBridgeClass = static_cast<jclass>(env->NewGlobalRef(cls));
  env->DeleteLocalRef(cls);
  return true;
}

void setError(const char* msg) {
  std::lock_guard<std::mutex> lock(gErrorMutex);
  gLastError = msg ? msg : "";
}

Instance* from(jlong handle) { return reinterpret_cast<Instance*>(handle); }

}  // namespace

extern "C" {

JNIEXPORT jlong JNICALL Java_io_github_madhurmishra9_aiocad_viewport_NativeBridge_create(JNIEnv* env, jobject bridge, jobject surface,
                                                                               jint width, jint height) {
  if (!initFrameBridge(env, bridge)) {
    setError("NativeBridge.onFrame(long) not found");
    return 0;
  }
  ANativeWindow* window = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
  if (!window) {
    setError("no native window for surface");
    return 0;
  }
  auto* inst = new Instance();
  inst->window = window;
  ac_viewport_desc desc{};
  desc.backend = AC_BACKEND_DEFAULT;
  desc.native_window = window;
  desc.width = static_cast<uint32_t>(width);
  desc.height = static_cast<uint32_t>(height);
  desc.on_frame = onFrame;
  desc.user_data = inst;  // the handle Kotlin knows
  if (ac_viewport_create(&desc, &inst->viewport) != AC_OK) {
    setError(ac_last_error());
    ANativeWindow_release(window);
    delete inst;
    return 0;
  }
  ac_viewport_request_frame(inst->viewport);
  return reinterpret_cast<jlong>(inst);
}

JNIEXPORT jlong JNICALL Java_io_github_madhurmishra9_aiocad_viewport_NativeBridge_viewportPointer(JNIEnv*, jobject, jlong h) {
  return h ? reinterpret_cast<jlong>(from(h)->viewport) : 0;
}

JNIEXPORT jint JNICALL Java_io_github_madhurmishra9_aiocad_viewport_NativeBridge_backend(JNIEnv*, jobject, jlong h) {
  return h ? static_cast<jint>(ac_viewport_backend(from(h)->viewport)) : 0;
}

JNIEXPORT jboolean JNICALL Java_io_github_madhurmishra9_aiocad_viewport_NativeBridge_setSurface(JNIEnv* env, jobject, jlong h,
                                                                                    jobject surface, jint width,
                                                                                    jint height) {
  if (!h) return JNI_FALSE;
  Instance* inst = from(h);
  std::lock_guard<std::mutex> lock(inst->mutex);
  ANativeWindow* next = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
  // Blocks until the engine has dropped its swapchain on the old window.
  const int32_t rc = ac_viewport_set_native_window(inst->viewport, next, 0, static_cast<uint32_t>(width),
                                                   static_cast<uint32_t>(height));
  if (inst->window) ANativeWindow_release(inst->window);
  inst->window = next;
  if (rc != AC_OK) {
    setError(ac_last_error());
    return JNI_FALSE;
  }
  return JNI_TRUE;
}

JNIEXPORT void JNICALL Java_io_github_madhurmishra9_aiocad_viewport_NativeBridge_destroy(JNIEnv*, jobject, jlong h) {
  if (!h) return;
  Instance* inst = from(h);
  ac_viewport_destroy(inst->viewport);
  if (inst->window) ANativeWindow_release(inst->window);
  delete inst;
}

JNIEXPORT jstring JNICALL Java_io_github_madhurmishra9_aiocad_viewport_NativeBridge_lastError(JNIEnv* env, jobject) {
  std::lock_guard<std::mutex> lock(gErrorMutex);
  return env->NewStringUTF(gLastError.c_str());
}

}  // extern "C"
