#ifndef VKLOADER_H
#define VKLOADER_H

#pragma once

#include <vulkan/vulkan.h>

/// On Linux and Android libvulkan is opened at run time, not linked: a machine without a Vulkan loader loses this
/// backend (RendererFactory falls back to WebGPU, then software) instead of the program failing before main(). The
/// entry points are then pointers in namespace aura3d named like the functions, so engine code calls them unqualified
/// and a program that also links libvulkan keeps its own vkCreateInstance & co. The library is built with
/// VK_NO_PROTOTYPES, so a call missing from VkSymbols.inc fails to compile. On Android it is also how the Vulkan 1.3
/// entry points are reached at all: the NDK's libvulkan for the API levels supported does not export them. Other
/// platforms link Vulkan and the loader functions are no-ops.
namespace aura3d
{

#ifdef AURA_VULKAN_DYNAMIC_LOADER
#define AURA_VK_FN(level, name) extern PFN_##name name;
#include "aura/Renderer/Vulkan/VkAura/VkLoader/VkSymbols.inc"
#undef AURA_VK_FN
extern PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr;
#endif

namespace vk
{
namespace loader
{

/// Opens the system Vulkan loader once per process. False when it is not installed.
[[nodiscard]] bool load() noexcept;

/// Binds the instance-level entry points. Call right after vkCreateInstance, before any other Vulkan call.
/// False when the loader does not provide one of them.
[[nodiscard]] bool bindInstance(VkInstance instance) noexcept;

/**
 * @brief Points the device-level entry points straight at the driver.
 *
 * What vkGetInstanceProcAddr returns for them is a trampoline that looks up the device's dispatch table on every
 * call; vkGetDeviceProcAddr returns the driver's own function, which matters for calls made per draw.
 * https://github.com/KhronosGroup/Vulkan-Loader/blob/main/docs/LoaderApplicationInterface.md#best-application-performance-setup
 *
 * Such a pointer is good for one device only, so with a second device alive every pointer goes back to the
 * trampolines until one of the two is gone. Call after vkCreateDevice and before vkDestroyDevice respectively.
 */
void deviceCreated(VkInstance instance, VkDevice device) noexcept;
void deviceDestroyed(VkDevice device) noexcept;

} // namespace loader
} // namespace vk
} // namespace aura3d

#endif // VKLOADER_H
