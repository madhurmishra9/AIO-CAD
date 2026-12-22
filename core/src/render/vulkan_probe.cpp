// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/vulkan_probe.h"

#include <cstdint>
#include <cstring>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif !defined(__APPLE__)
#include <dlfcn.h>
#endif

namespace aiocad::render {

#if defined(__APPLE__)

const VulkanProbe& probeVulkan() {
  static const VulkanProbe p{false, "Apple platforms render with Metal"};
  return p;
}

#else

namespace {

// The few Vulkan declarations the probe needs (stable ABI since Vulkan 1.0).
#if defined(_WIN32)
#define AC_VKAPI __stdcall
#else
#define AC_VKAPI
#endif
using VkResult = int32_t;
constexpr VkResult kVkSuccess = 0;
constexpr VkResult kVkIncomplete = 5;
constexpr uint32_t kVkApi11 = (1u << 22) | (1u << 12);
struct VkInstanceT;
struct VkPhysicalDeviceT;
using VkInstance = VkInstanceT*;
using VkPhysicalDevice = VkPhysicalDeviceT*;
struct VkApplicationInfo {
  uint32_t sType = 0;  // VK_STRUCTURE_TYPE_APPLICATION_INFO
  const void* pNext = nullptr;
  const char* pApplicationName = nullptr;
  uint32_t applicationVersion = 0;
  const char* pEngineName = nullptr;
  uint32_t engineVersion = 0;
  uint32_t apiVersion = 0;
};
struct VkInstanceCreateInfo {
  uint32_t sType = 1;  // VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO
  const void* pNext = nullptr;
  uint32_t flags = 0;
  const VkApplicationInfo* pApplicationInfo = nullptr;
  uint32_t enabledLayerCount = 0;
  const char* const* ppEnabledLayerNames = nullptr;
  uint32_t enabledExtensionCount = 0;
  const char* const* ppEnabledExtensionNames = nullptr;
};
// VkPhysicalDeviceProperties is 824 bytes; only its first members are read:
// uint32 apiVersion, driverVersion, vendorID, deviceID, deviceType; char deviceName[256].
struct alignas(8) PropertiesBuffer {
  unsigned char bytes[4096];
};
using VoidFn = void(AC_VKAPI*)();
using PFN_GetInstanceProcAddr = VoidFn(AC_VKAPI*)(VkInstance, const char*);
using PFN_EnumerateInstanceVersion = VkResult(AC_VKAPI*)(uint32_t*);
using PFN_CreateInstance = VkResult(AC_VKAPI*)(const VkInstanceCreateInfo*, const void*, VkInstance*);
using PFN_DestroyInstance = void(AC_VKAPI*)(VkInstance, const void*);
using PFN_EnumeratePhysicalDevices = VkResult(AC_VKAPI*)(VkInstance, uint32_t*, VkPhysicalDevice*);
using PFN_GetPhysicalDeviceProperties = void(AC_VKAPI*)(VkPhysicalDevice, PropertiesBuffer*);

struct Loader {
#if defined(_WIN32)
  HMODULE lib = LoadLibraryA("vulkan-1.dll");
  ~Loader() {
    if (lib) FreeLibrary(lib);
  }
  void* sym(const char* name) const { return lib ? reinterpret_cast<void*>(GetProcAddress(lib, name)) : nullptr; }
#else
#if defined(__ANDROID__)
  void* lib = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
#else
  void* lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
#endif
  ~Loader() {
    if (lib) dlclose(lib);
  }
  void* sym(const char* name) const { return lib ? dlsym(lib, name) : nullptr; }
#endif
};

VulkanProbe run() {
  Loader loader;
  if (!loader.lib) return {false, "no Vulkan loader installed"};
  auto getProc = reinterpret_cast<PFN_GetInstanceProcAddr>(loader.sym("vkGetInstanceProcAddr"));
  if (!getProc) return {false, "Vulkan loader has no vkGetInstanceProcAddr"};
  auto version = reinterpret_cast<PFN_EnumerateInstanceVersion>(getProc(nullptr, "vkEnumerateInstanceVersion"));
  auto create = reinterpret_cast<PFN_CreateInstance>(getProc(nullptr, "vkCreateInstance"));
  uint32_t instanceVersion = 0;
  if (!version || !create || version(&instanceVersion) != kVkSuccess || instanceVersion < kVkApi11) {
    return {false, "Vulkan loader older than 1.1"};
  }
  VkApplicationInfo app;
  app.apiVersion = kVkApi11;
  VkInstanceCreateInfo info;
  info.pApplicationInfo = &app;
  VkInstance instance = nullptr;
  if (create(&info, nullptr, &instance) != kVkSuccess || !instance) return {false, "no Vulkan driver (instance)"};
  VulkanProbe result{false, "no Vulkan 1.1 device"};
  auto destroy = reinterpret_cast<PFN_DestroyInstance>(getProc(instance, "vkDestroyInstance"));
  auto enumerate = reinterpret_cast<PFN_EnumeratePhysicalDevices>(getProc(instance, "vkEnumeratePhysicalDevices"));
  auto props = reinterpret_cast<PFN_GetPhysicalDeviceProperties>(getProc(instance, "vkGetPhysicalDeviceProperties"));
  uint32_t n = 0;
  if (enumerate && props && enumerate(instance, &n, nullptr) == kVkSuccess && n > 0) {
    std::vector<VkPhysicalDevice> devices(n);
    const VkResult listed = enumerate(instance, &n, devices.data());
    if (listed == kVkSuccess || listed == kVkIncomplete) {
      for (uint32_t k = 0; k < n && !result.usable; ++k) {
        auto* buf = new PropertiesBuffer{};
        props(devices[k], buf);
        uint32_t api = 0;
        std::memcpy(&api, buf->bytes, sizeof api);
        char name[257] = {0};
        std::memcpy(name, buf->bytes + 5 * sizeof(uint32_t), 256);
        delete buf;
        if (api >= kVkApi11) result = {true, name};
      }
    }
  }
  if (destroy) destroy(instance, nullptr);
  return result;
}

}  // namespace

const VulkanProbe& probeVulkan() {
  static const VulkanProbe p = run();
  return p;
}

#endif

}  // namespace aiocad::render
