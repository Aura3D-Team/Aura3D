#include "aura/Renderer/Vulkan/VkAura/VkLoader/VkLoader.h"

#ifdef AURA_VULKAN_DYNAMIC_LOADER

#include <dlfcn.h>

#include <span>
#include <vector>

namespace aura3d
{

#define AURA_VK_FN(level, name) PFN_##name name = nullptr;
#include "aura/Renderer/Vulkan/VkAura/VkLoader/VkSymbols.inc"
#undef AURA_VK_FN
PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr = nullptr;

namespace vk
{
namespace loader
{

namespace
{

struct Binding
{
    const char *name;
    void **slot;
};

//! One table per level, each from the same list with the other two levels expanding to nothing.
#define AURA_VK_ENTRY(name) {#name, reinterpret_cast<void **>(&(name))},
#define AURA_VK_FN(level, name) AURA_VK_BIND_##level(name)

#define AURA_VK_BIND_Global(name) AURA_VK_ENTRY(name)
#define AURA_VK_BIND_Instance(name)
#define AURA_VK_BIND_Device(name)
const Binding kGlobalBindings[] = {
#include "aura/Renderer/Vulkan/VkAura/VkLoader/VkSymbols.inc"
};
#undef AURA_VK_BIND_Global
#undef AURA_VK_BIND_Instance

#define AURA_VK_BIND_Global(name)
#define AURA_VK_BIND_Instance(name) AURA_VK_ENTRY(name)
const Binding kInstanceBindings[] = {
#include "aura/Renderer/Vulkan/VkAura/VkLoader/VkSymbols.inc"
};
#undef AURA_VK_BIND_Instance
#undef AURA_VK_BIND_Device

#define AURA_VK_BIND_Instance(name)
#define AURA_VK_BIND_Device(name) AURA_VK_ENTRY(name)
const Binding kDeviceBindings[] = {
#include "aura/Renderer/Vulkan/VkAura/VkLoader/VkSymbols.inc"
};
#undef AURA_VK_BIND_Global
#undef AURA_VK_BIND_Instance
#undef AURA_VK_BIND_Device
#undef AURA_VK_FN
#undef AURA_VK_ENTRY

[[nodiscard]] bool bindFromInstance(std::span<const Binding> bindings, VkInstance instance) noexcept
{
    bool complete = true;
    for (const Binding &binding : bindings)
    {
        *binding.slot = reinterpret_cast<void *>(vkGetInstanceProcAddr(instance, binding.name));
        complete = complete && *binding.slot != nullptr;
    }
    return complete;
}

struct LiveDevice
{
    VkInstance instance = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
};
std::vector<LiveDevice> g_devices;

//! The driver's functions while one device is alive, the trampolines while several are.
void bindDevices() noexcept
{
    if (g_devices.size() != 1)
    {
        if (!g_devices.empty())
            static_cast<void>(bindFromInstance(kDeviceBindings, g_devices.back().instance));
        return;
    }
    for (const Binding &binding : kDeviceBindings)
        if (const PFN_vkVoidFunction function = vkGetDeviceProcAddr(g_devices.front().device, binding.name))
            *binding.slot = reinterpret_cast<void *>(function);
}

} // namespace

bool load() noexcept
{
    static const bool loaded = []
    {
        //! Never closed: drivers keep state that does not survive dlclose().
        void *library = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
        if (!library)
            library = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
        if (!library)
            return false;

        vkGetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(library, "vkGetInstanceProcAddr"));
        if (!vkGetInstanceProcAddr)
            return false;

        for (const Binding &binding : kGlobalBindings)
        {
            *binding.slot = reinterpret_cast<void *>(vkGetInstanceProcAddr(VK_NULL_HANDLE, binding.name));
            if (!*binding.slot)
                return false;
        }
        return true;
    }();
    return loaded;
}

bool bindInstance(VkInstance instance) noexcept
{
    const bool instanceLevel = bindFromInstance(kInstanceBindings, instance);
    return bindFromInstance(kDeviceBindings, instance) && instanceLevel;
}

void deviceCreated(VkInstance instance, VkDevice device) noexcept
{
    g_devices.push_back({instance, device});
    bindDevices();
}

void deviceDestroyed(VkDevice device) noexcept
{
    std::erase_if(g_devices,
                  [device](const LiveDevice &live)
                  {
                      return live.device == device;
                  });
    bindDevices();
}

} // namespace loader
} // namespace vk
} // namespace aura3d

#else

namespace aura3d
{
namespace vk
{
namespace loader
{

bool load() noexcept
{
    return true;
}

bool bindInstance(VkInstance) noexcept
{
    return true;
}

void deviceCreated(VkInstance, VkDevice) noexcept
{
}

void deviceDestroyed(VkDevice) noexcept
{
}

} // namespace loader
} // namespace vk
} // namespace aura3d

#endif
