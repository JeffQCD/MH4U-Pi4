// The Vulkan driver as the renderer sees it on these boards, through the backend's own hook (gpu/backend/driver_hooks.h):
// the system's loader, with VK_EXT_robustness2 left out of the devices' extensions, and the depth clear's own functions
// (depth_clear.cpp).
//
// plume enables that extension for nullDescriptor wherever it is offered. On V3DV (the Raspberry Pi 4) nullDescriptor makes
// the compiler put a test for a null descriptor around every texture and buffer read of every shader: 1091 instructions
// instead of 662 in the lit shader most drawn in a hunt, 18.3 ms instead of 10.9 for a screen of it, the same pixels. The
// renderer never binds a null descriptor (a texture unit with no picture takes a dummy image), and plume has its own path
// for the devices without the extension. MH4U_NO_ROBUSTNESS_OFF=1: the extension left on, as upstream.
#include "gpu_driver.h"

#include "depth_clear.h"
#include "gpu/backend/driver_hooks.h"

#include <dlfcn.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace rpi4 {
namespace {

PFN_vkGetInstanceProcAddr g_loader = nullptr;                    // the system's
PFN_vkEnumerateDeviceExtensionProperties g_extensions = nullptr;  // the system's

VKAPI_ATTR VkResult VKAPI_CALL Extensions(VkPhysicalDevice device, const char* layer, uint32_t* count,
                                          VkExtensionProperties* out) {
    uint32_t n = 0;
    if (const VkResult r = g_extensions(device, layer, &n, nullptr); r != VK_SUCCESS) {
        return r;
    }
    std::vector<VkExtensionProperties> all(n);
    if (const VkResult r = g_extensions(device, layer, &n, all.data()); r != VK_SUCCESS) {
        return r;
    }
    all.resize(n);
    std::erase_if(all, [](const VkExtensionProperties& e) {
        return std::strcmp(e.extensionName, VK_EXT_ROBUSTNESS_2_EXTENSION_NAME) == 0;
    });
    const uint32_t kept = static_cast<uint32_t>(all.size());
    if (out == nullptr) {
        *count = kept;
        return VK_SUCCESS;
    }
    *count = std::min(*count, kept);
    std::copy_n(all.begin(), *count, out);
    return *count < kept ? VK_INCOMPLETE : VK_SUCCESS;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Loader(VkInstance instance, const char* name) {
    const PFN_vkVoidFunction f = g_loader(instance, name);
    static const bool hide = [] {
        const char* v = std::getenv("MH4U_NO_ROBUSTNESS_OFF");
        return v == nullptr || *v != '1';
    }();
    if (hide && f != nullptr && std::strcmp(name, "vkEnumerateDeviceExtensionProperties") == 0) {
        g_extensions = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(f);
        return reinterpret_cast<PFN_vkVoidFunction>(Extensions);
    }
    return DepthClearProc(name, f);
}

}  // namespace

void SetUpGpuDriver() {
    void* lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (lib == nullptr) {
        return;  // (the backend says why it finds no Vulkan)
    }
    g_loader = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(lib, "vkGetInstanceProcAddr"));
    if (g_loader == nullptr) {
        return;
    }
    mh4n::gpu::rhi::DriverHooks hooks;
    hooks.loader = [] { return static_cast<PFN_vkGetInstanceProcAddr>(Loader); };
    mh4n::gpu::rhi::SetDriverHooks(std::move(hooks));
}

}  // namespace rpi4
