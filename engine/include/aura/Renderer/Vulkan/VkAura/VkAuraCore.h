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
#define MAX_ATTRIBUTE_DESCRIPTION_QUAD 4
#define MAX_ATTRIBUTE_DESCRIPTION_3D 4
//! drawMeshInstanced()'s pipeline: the four per-vertex inputs plus a model and a normal matrix per instance.
#define MAX_ATTRIBUTE_DESCRIPTION_INSTANCED 11
#define MAX_ATTRIBUTE_DESCRIPTION MAX_ATTRIBUTE_DESCRIPTION_INSTANCED
#define MAX_SHADER_MODULES 8
#define MAX_DESCRIPTOR_SETS 4
#define MAX_BINDING_COUNT 16

//! Not every Vulkan header in the wild has 1.4's version macro yet (e.g. the
//! Android NDK's bundled headers currently top out at 1.3) -- fall back to
//! the newest one actually available rather than hard-requiring 1.4.
#if defined(VK_API_VERSION_1_4)
inline constexpr u32 kVulkanApiVersion = VK_API_VERSION_1_4;
#elif defined(VK_API_VERSION_1_3)
inline constexpr u32 kVulkanApiVersion = VK_API_VERSION_1_3;
#else
inline constexpr u32 kVulkanApiVersion = VK_API_VERSION_1_2;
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
 * fences, semaphores, the transform/light uniform buffers and their descriptor
 * sets, the overlay's vertex/index buffers -- so that recording frame N+1
 * never touches memory frame N is still being rendered from. The per-frame
 * fence waited on in beginFrame() is what enforces that, and it is indexed by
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

template <typename T> using ShaderModuleArray = std::array<T, MAX_SHADER_MODULES>;

template <typename T> using DescriptorSetArray = std::array<T, MAX_DESCRIPTOR_SETS>;

template <typename T> using BindingArray = std::array<T, MAX_BINDING_COUNT>;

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
 * @brief The fixed-function state that differs between the engine's graphics pipelines.
 *
 * At namespace scope rather than nested in VkGraphicsPipelineManager because a
 * nested class' default member initializers are not usable inside the enclosing
 * class' own declarations, which is where this is wanted as a defaulted
 * parameter.
 */
struct PipelineOptions
{
    PipelineState state = PipelineState::DepthWrite;
    VkCompareOp depthCompare = VK_COMPARE_OP_LESS;
    VkPipelineCache cache = VK_NULL_HANDLE; //! Compiles land in, and are reused from, this cache.
    u32 colorAttachments = 1;               //! 0 for a depth-only pass.

    //! Must match the sample count the render pass this pipeline is built
    //! against was created with (VkRenderPassManager::createRenderPass) --
    //! every pipeline bound within a subpass shares its multisample state.
    VkSampleCountFlagBits sampleCount = VK_SAMPLE_COUNT_1_BIT;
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
 * @brief Stores command pool creation info and Vulkan command pool.
 *
 * This struct holds the necessary information and Vulkan command pool (`VkCommandPool`)
 * for managing command buffers in a Vulkan application.
 */
struct VkCommandPoolData
{
    VkCommandPoolCreateInfo commandPoolInfo; /**< Information for creating a Vulkan command pool. */
    VkCommandPool commandPool;               /**< Vulkan command pool for submitting command buffers. */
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

/**
 * @brief Subresource range parameters used when creating a VkImageView.
 *
 * Passed to VkImageViewsManager::createImageViews() to configure the
 * aspect mask, mip levels, and array layers for each swapchain image view.
 */
struct ImageViewData
{
    VkImageAspectFlags aspectMask; //! Aspect to expose (e.g. VK_IMAGE_ASPECT_COLOR_BIT).
    u32 baseMipLevel;              //! First mip level accessible to the view.
    u32 levelCount;                //! Number of mip levels accessible.
    u32 baseArrayLayer;            //! First array layer accessible.
    u32 layerCount;                //! Number of array layers accessible.
};

/**
 * @brief Base metadata shared by all GPU buffer types managed through VMA.
 */
struct AuraBufferInfo
{
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    VkDeviceSize memoryOffset = 0;
    void *mappedPointer = nullptr;
};

/**
 * @brief Metadata for a vertex buffer, extending AuraBufferInfo.
 */
struct VertexBufferInfo : public AuraBufferInfo
{
    size_t vertexCount = 0; //! Number of vertices stored in the buffer.
};

/**
 * @brief Metadata for an index buffer, extending AuraBufferInfo.
 */
struct IndexBufferInfo : public AuraBufferInfo
{
    u32 indexCount = 0; //! Number of indices stored in the buffer.
    //! Width of each index, recorded at upload time and replayed by
    //! vkCmdBindIndexBuffer so 32-bit meshes are not truncated.
    VkIndexType indexType = VK_INDEX_TYPE_UINT16;
};

/**
 * @brief Aggregates the depth buffer image and its VMA allocation.
 */
struct DepthResources
{
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_D32_SFLOAT;

    bool isValid() const
    {
        return image != VK_NULL_HANDLE;
    }
    void reset()
    {
        image = VK_NULL_HANDLE;
        allocation = VK_NULL_HANDLE;
    }
};

/**
 * @brief Aggregates the transient multisampled color image and its VMA
 *        allocation, used only when MSAA (graphics.msaa_samples > 1) is active.
 */
struct MsaaColorResources
{
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;

    bool isValid() const
    {
        return image != VK_NULL_HANDLE;
    }
    void reset()
    {
        image = VK_NULL_HANDLE;
        allocation = VK_NULL_HANDLE;
    }
};

} // namespace vk

} // namespace aura3d

#endif
