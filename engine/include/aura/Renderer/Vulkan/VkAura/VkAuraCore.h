#ifndef VKAURACORE_H
#define VKAURACORE_H

#pragma once

#include "aura/Renderer/Vulkan/VkAura/VkLoader/VkLoader.h"
#include <algorithm>
#include <array>
#include <vector>
#include <vk_mem_alloc.h>

#include "aura/Core/AuraCore.h"
#include "aura/Core/AuraSettings/AuraSettings.h"
#include "aura/Renderer/PipelineState.h"

#define MAX_ATTRIBUTE_DESCRIPTION_BATCH 3
#define MAX_ATTRIBUTE_DESCRIPTION_3D 4
//! drawMeshInstanced()'s pipeline: the four per-vertex inputs plus a model and a normal matrix per instance.
#define MAX_ATTRIBUTE_DESCRIPTION_INSTANCED 11
#define MAX_ATTRIBUTE_DESCRIPTION MAX_ATTRIBUTE_DESCRIPTION_INSTANCED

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

/**
 * @brief Size the engine *asks* for the bindless texture table.
 *
 * Not the size it gets: descriptor-indexing limits are per-device, and a
 * layout requesting more than the device's
 * maxPerStageDescriptorUpdateAfterBind* / maxDescriptorSetUpdateAfterBind*
 * allows fails outright at vkCreateDescriptorSetLayout. Desktop drivers
 * report limits in the millions, but mobile drivers do not, so this is only
 * an upper bound -- VkDeviceManager::maxBindlessTextures() clamps it against
 * the real device and is the value every allocation, descriptor write and
 * bounds check must actually use.
 *
 * 4096 simultaneously-resident textures is a deliberately generous ceiling
 * for a scene; the table costs one descriptor per slot (tens of bytes), not
 * one texture.
 */
inline constexpr u32 kDesiredBindlessTextures = 4096;

//! Floor below which the bindless design is not viable at all. Any device
//! advertising the descriptor-indexing features but unable to host a table
//! this size is rejected at device selection rather than silently limping.
inline constexpr u32 kMinBindlessTextures = 128;

namespace aura3d
{
namespace vk
{

/**
 * @brief Frames the CPU may record ahead of the GPU.
 *
 * Every per-frame resource is replicated this many times -- command buffers,
 * acquire semaphores, the transform/light uniform buffers and their descriptor
 * sets, the overlay's vertex/index buffers -- so that recording frame N+1
 * never touches memory frame N is still being rendered from. The timeline
 * value waited for in _acquireFrame() is what enforces that (VkFrameSync), and it is indexed by
 * frame slot, so anything the CPU rewrites per frame must be indexed by frame
 * slot too (not by swapchain image, whose index acquire hands back before the
 * presentation engine has actually released it).
 *
 * Resolved from renderer.max_frames_in_flight (default 2) rather than fixed
 * at compile time: every VkFixedArray<T> below is sized from this at
 * construction, not from a template parameter, so raising it to 3 trades a
 * little latency and per-frame-resource memory for one more frame of
 * CPU/GPU overlap -- see AuraSettings::getMaxFramesInFlight(). Clamped to at
 * least 1: beginFrame()'s modulo-indexed frame slot requires a non-empty set
 * of resources to index into.
 */
[[nodiscard]] inline u32 GetMaxFramesInFlight() noexcept
{
    return static_cast<u32>(std::max(1, AuraSettings::get()->get(setting::rendererFramesInFlight)));
}

} // namespace vk
} // namespace aura3d

// Template array definitions
template <typename T> using VkFixedArray = std::vector<T>;

template <typename T> using AttributeDescriptionArray = std::array<T, MAX_ATTRIBUTE_DESCRIPTION>;

namespace aura3d
{

namespace vk
{

/**
 * @brief Per-draw transform delivered through push constants.
 *
 * Sized to exactly the 128 bytes every Vulkan implementation guarantees, so it
 * needs no device capability check. The normal matrix is widened to a mat4
 * because std430/push-constant rules pad a mat3 to the same footprint anyway,
 * and a mat4 avoids per-column alignment surprises.
 */
//! One instance of drawMeshInstanced(), read through vertex binding 1 at instance rate.
struct InstanceData
{
    glm::mat4 model{1.0f};
    glm::mat4 normalMatrix{1.0f}; //! Columns 0-2 are used, as in PushConstantBlock.
};

struct PushConstantBlock
{
    glm::mat4 model{1.0f};
    glm::mat4 normalMatrix{1.0f};
};

static_assert(sizeof(PushConstantBlock) == 128,
              "PushConstantBlock must fit the guaranteed 128-byte push-constant budget");

//! The batch shader uses 68 bytes of the guaranteed 128-byte push-constant budget.
struct BatchPushConstants
{
    glm::mat4 transform{1.0f};
    u32 textureIndex = 0;
};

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

//! The fixed-function state that differs between the engine's graphics pipelines, whatever pass they draw in.
struct PipelineOptions
{
    PipelineState state = PipelineState::DepthWrite;
    VkCompareOp depthCompare = VK_COMPARE_OP_LESS;
    VkPipelineCache cache = VK_NULL_HANDLE; //! Compiles land in, and are reused from, this cache.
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

/**
 * @brief Describes a single descriptor binding within a descriptor set layout.
 *
 * Used when building VkDescriptorSetLayoutBinding entries for pipeline creation.
 */
struct DescriptorBindingInfo
{
    u32 binding;                         //! Binding point in the shader.
    VkDescriptorType descriptorType;     //! Type of descriptor (uniform buffer, sampler, etc.).
    u32 descriptorCount;                 //! Number of descriptors at this binding.
    VkShaderStageFlags stageFlags;       //! Shader stages that access this binding.
    const VkSampler *pImmutableSamplers; //! Optional immutable samplers (may be nullptr).
    //! Left at 0 for ordinary bindings (transform/light UBOs). A bindless
    //! texture array sets PARTIALLY_BOUND | UPDATE_AFTER_BIND |
    //! VARIABLE_DESCRIPTOR_COUNT here so VkGraphicsPipelineManager knows to
    //! chain a VkDescriptorSetLayoutBindingFlagsCreateInfo for its set.
    VkDescriptorBindingFlags bindingFlags = 0;

    DescriptorBindingInfo()
        : binding(0), descriptorType(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER), descriptorCount(1),
          stageFlags(VK_SHADER_STAGE_VERTEX_BIT), pImmutableSamplers(nullptr)
    {
    }
};

/**
 * @brief Groups all bindings for a single descriptor set.
 *
 * Passed to VkDescriptorManager to create a VkDescriptorSetLayout for the
 * set identified by @c setIndex.
 */
struct DescriptorSetLayoutInfo
{
    u32 setIndex;                                //! Set number used in the shader (layout(set = N)).
    std::vector<DescriptorBindingInfo> bindings; //! All bindings belonging to this set.

    DescriptorSetLayoutInfo() : setIndex(0)
    {
    }
};

} // namespace vk

} // namespace aura3d

#endif
