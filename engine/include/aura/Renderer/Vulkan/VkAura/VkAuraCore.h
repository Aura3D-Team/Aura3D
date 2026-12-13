#ifndef VKAURACORE_H
#define VKAURACORE_H

#pragma once

#include "aura/Renderer/Vulkan/VkAura/VkLoader/VkLoader.h"
#include <algorithm>
#include <string>
#include <vector>
#include <vk_mem_alloc.h>

#include "aura/Core/AuraCore.h"
#include "aura/Core/AuraSettings/AuraSettings.h"

/**
 * @brief The Vulkan version asked of the instance: the newest these headers know.
 *
 * Vulkan 1.3 is the floor, for the headers here and for the device in VkDeviceManager: dynamic rendering and
 * synchronization2 are core there, and they are how this backend draws and synchronizes. The fallback is for headers
 * that stop at 1.3, as the Android NDK's do.
 * https://docs.vulkan.org/guide/latest/versions.html
 */
#if !defined(VK_API_VERSION_1_3)
#error "Aura3D's Vulkan backend needs Vulkan headers 1.3 or newer"
#elif defined(VK_API_VERSION_1_4)
inline constexpr u32 kVulkanApiVersion = VK_API_VERSION_1_4;
#else
inline constexpr u32 kVulkanApiVersion = VK_API_VERSION_1_3;
#endif

namespace aura3d
{
namespace vk
{

/**
 * @brief Frames the CPU may record ahead of the GPU, `renderer.max_frames_in_flight`.
 *
 * What the CPU rewrites every frame (command buffers, the frame arena, acquire semaphores) exists this many times, and
 * is indexed by frame slot: the timeline value VkFrameSync waits for covers the slot, where the index of a swapchain
 * image comes back before the presentation engine is done with it. A third frame trades a little latency and memory
 * for more overlap of CPU and GPU.
 */
[[nodiscard]] inline u32 GetMaxFramesInFlight(const AuraSettings &settings) noexcept
{
    return static_cast<u32>(std::max(1, settings.get(setting::rendererFramesInFlight)));
}

//! Every depth buffer: 32-bit float needs no stencil here and every device can render to it.
inline constexpr VkFormat kDepthFormat = VK_FORMAT_D32_SFLOAT;

/**
 * @brief The attachments a pass draws into, as far as a pipeline or a secondary command buffer has to know them.
 *
 * With dynamic rendering these formats are all that ties a pipeline to a pass, where a VkRenderPass object used to.
 * Two passes with equal formats share pipelines, and a resized window, whose formats stay the same, rebuilds none.
 * https://registry.khronos.org/vulkan/specs/latest/man/html/VkPipelineRenderingCreateInfo.html
 */
struct PassFormats
{
    VkFormat colour = VK_FORMAT_UNDEFINED; //!< UNDEFINED for a depth-only pass.
    VkFormat depth = VK_FORMAT_UNDEFINED;  //!< UNDEFINED for a pass without depth.
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;

    [[nodiscard]] u32 colourCount() const noexcept
    {
        return colour != VK_FORMAT_UNDEFINED ? 1u : 0u;
    }
    bool operator==(const PassFormats &) const = default;
};

/**
 * @brief This struct represents Important data for VkInstance creation
 *
 * Obs: for more details, it can have more parameters in the future
 */
struct VkInstanceData
{
    const char *appName;
    const char *engineName;
    std::vector<int> appVersion;
    std::vector<const char *> vkInstanceExtensions;
    std::vector<const char *> vkValidationLayers;
};

/**
 * @brief This struct represents Important data for VkDevice creation
 *
 * Obs: for more details, it can have more parameters in the future
 */
struct VkDeviceData
{
    std::vector<const char *> vkDeviceExtensions;
    std::vector<const char *> vkEnabledLayers;

    std::vector<VkQueueFlags> concurrentQueueFlags;
    VkQueueFlags exclusiveQueueFlags;
    //! The window's surface: a device is chosen only if its exclusive queue can present to it, and that queue is made
    //! from a family that can.
    //! https://docs.vulkan.org/spec/latest/chapters/VK_KHR_surface/wsi.html#vkGetPhysicalDeviceSurfaceSupportKHR
    VkSurfaceKHR presentTo = VK_NULL_HANDLE;
    //! The renderer.vulkan.gpu setting, as VulkanBackend read it: "integrated", "any", or anything else for a discrete
    //! GPU. Its default lives in the settings table only.
    std::string gpuPreference;
};

/**
 * @brief Holds information about a Vulkan queue.
 *
 * This struct stores data related to a Vulkan queue, including the queues themselves,
 * a map of queue priorities per queue family index, and the corresponding
 * VkDeviceQueueCreateInfo structure.
 */
struct QueueData
{
    std::vector<VkQueue> queues;
    std::vector<f32> queuePriorities;
    VkDeviceQueueCreateInfo vkDeviceQueueCreateInfo{};
};

/**
 * @brief Cached swapchain support information queried from the physical device.
 *
 * Populated once per surface and used to select the optimal swapchain format,
 * present mode, and extent during swapchain creation.
 */
struct SwapChainSupportDetails
{
    VkSurfaceCapabilitiesKHR capabilities;      //! Surface capabilities (min/max image count, extent, etc.).
    std::vector<VkSurfaceFormatKHR> formats;    //! Supported surface formats.
    std::vector<VkPresentModeKHR> presentModes; //! Supported presentation modes.
};

} // namespace vk

} // namespace aura3d

#endif
