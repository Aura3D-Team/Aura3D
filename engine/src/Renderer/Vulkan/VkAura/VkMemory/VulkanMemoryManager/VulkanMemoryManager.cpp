#include "aura/Renderer/Vulkan/VkAura/VkMemory/VulkanMemoryManager/VulkanMemoryManager.h"

#if defined(ANDROID) || defined(AURA_VULKAN_DYNAMIC_LOADER)
//! VMA defaults to linking Vulkan core functions statically, but the Android
//! NDK's stub libvulkan.so (tied to the target API level) doesn't guarantee
//! every newer core-1.3 function as a directly linkable symbol -- resolve
//! them at runtime via vkGetInstanceProcAddr/vkGetDeviceProcAddr instead, as
//! VMA's own docs recommend for Android. The same holds where the loader
//! opens libvulkan itself: nothing is linked to resolve them against.
#define VMA_STATIC_VULKAN_FUNCTIONS 0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 1
#endif

#define VMA_IMPLEMENTATION
#include <vk_mem_alloc.h>

#include <algorithm>
#include <charconv>
#include <format>
#include <string_view>

#include "aura/Core/AuraException/AuraException.h"

#ifdef AURA_ENABLE_DEBUG_MODE
#include "aura/Renderer/Vulkan/VkAura/VkDebugMode/VkDebugMetrics.h"
#endif

namespace aura3d
{
namespace vk
{

namespace
{

[[nodiscard]] constexpr u32 parseVulkanApiVersion(std::string_view version) noexcept
{
    const auto dot = version.find('.');
    if (dot == std::string_view::npos)
    {
        return kVulkanApiVersion;
    }

    int major = 1;
    int minor = 4;
    std::from_chars(version.data(), version.data() + dot, major);
    std::from_chars(version.data() + dot + 1, version.data() + version.size(), minor);
    return VK_MAKE_API_VERSION(0, major, minor, 0);
}

[[nodiscard]] constexpr VmaAllocationCreateFlags uploadAllocationFlags(bool persistentlyMapped) noexcept
{
    VmaAllocationCreateFlags flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
    if (persistentlyMapped)
    {
        flags |= VMA_ALLOCATION_CREATE_MAPPED_BIT;
    }
    return flags;
}

} // namespace

VulkanMemoryManager::Config VulkanMemoryManager::loadConfig(AuraSettings *settings)
{
    Config cfg;

    if (!settings)
    {
        return cfg;
    }

    cfg.bufferDeviceAddress = settings->get(setting::vmaBufferDeviceAddress);
    cfg.preferDeviceMemory = settings->get(setting::vmaPreferDeviceMemory);
    cfg.persistentlyMapUploadBuffers = settings->get(setting::vmaMapUploadBuffers);

    const u32 blockMb = static_cast<u32>(settings->get(setting::vmaHeapBlockMb));
    cfg.preferredLargeHeapBlockSize = static_cast<size_t>(INK_MIB_TO_BYTES(blockMb));

    cfg.vulkanApiVersion = parseVulkanApiVersion(settings->get(setting::vulkanApiVersion));

    // Clamp to whatever VMA was actually compiled to support: VMA_VULKAN_VERSION
    // (auto-detected by vk_mem_alloc.h above from the Vulkan headers available
    // at compile time) can be lower than the configured version --
    // Android's bundled Vulkan headers, for instance, don't define 1.4, so a
    // "1.4" here would otherwise pass a version to vmaCreateAllocator that VMA
    // asserts on: "vulkanApiVersion >= VK_API_VERSION_1_4 but required Vulkan
    // version is disabled by preprocessor macros."
    constexpr u32 vmaMajor = VMA_VULKAN_VERSION / 1000000;
    constexpr u32 vmaMinor = (VMA_VULKAN_VERSION / 1000) % 1000;
    const u32 vmaCompiledApiVersion = VK_MAKE_API_VERSION(0, vmaMajor, vmaMinor, 0);
    cfg.vulkanApiVersion = std::min(cfg.vulkanApiVersion, vmaCompiledApiVersion);

    return cfg;
}

void VulkanMemoryManager::initialize(VkInstance instance, VkPhysicalDevice physicalDevice, VkDevice device,
                                     const Config &config)
{
    if (_allocator != VK_NULL_HANDLE)
    {
        return;
    }

    _config = config;

#if defined(ANDROID) || defined(AURA_VULKAN_DYNAMIC_LOADER)
    //! VMA_DYNAMIC_VULKAN_FUNCTIONS requires these two seed pointers; it
    //! resolves every other Vulkan entry point itself from there.
    const VmaVulkanFunctions vulkanFunctions{
        .vkGetInstanceProcAddr = vkGetInstanceProcAddr,
        .vkGetDeviceProcAddr = vkGetDeviceProcAddr,
    };
#endif

    VmaAllocatorCreateInfo allocatorInfo{
        .flags = config.bufferDeviceAddress ? VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT : 0u,
        .physicalDevice = physicalDevice,
        .device = device,
        .preferredLargeHeapBlockSize = config.preferredLargeHeapBlockSize,
#ifdef AURA_ENABLE_DEBUG_MODE
        /*
         * The one place device memory can be counted honestly. VMA calls these
         * with the exact VkDeviceSize of every VkDeviceMemory block it creates
         * or destroys -- which is genuine VRAM, unlike the host bytes a
         * VkAllocationCallbacks on vkAllocateMemory would report. See
         * VkDeviceMemoryCounters for the full reasoning.
         *
         * The pointer is to static storage, so it stays valid for the
         * allocator's whole life including vmaDestroyAllocator's own frees.
         */
        .pDeviceMemoryCallbacks = VkDeviceMemoryCounters::vmaCallbacks(),
#endif
#if defined(ANDROID) || defined(AURA_VULKAN_DYNAMIC_LOADER)
        .pVulkanFunctions = &vulkanFunctions,
#endif
        .instance = instance,
        .vulkanApiVersion = config.vulkanApiVersion,
    };

    VK_RESULT_CHECK(vmaCreateAllocator(&allocatorInfo, &_allocator));
    INK_INFO << std::format("VMA allocator initialized (Vulkan {}.{})", VK_VERSION_MAJOR(config.vulkanApiVersion),
                            VK_VERSION_MINOR(config.vulkanApiVersion));
}

void VulkanMemoryManager::shutdown()
{
    if (_allocator != VK_NULL_HANDLE)
    {
        vmaDestroyAllocator(_allocator);
        _allocator = VK_NULL_HANDLE;
    }
}

AllocatedBuffer VulkanMemoryManager::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage,
                                                  VkSharingMode sharingMode, VmaMemoryUsage memoryUsage,
                                                  VmaAllocationCreateFlags extraFlags)
{
    AllocatedBuffer result;

    const VkBufferCreateInfo bufferInfo{
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = usage,
        .sharingMode = sharingMode,
    };

    const VmaAllocationCreateInfo allocInfo{
        .flags = extraFlags,
        .usage = memoryUsage,
    };

    VmaAllocationInfo allocationInfo{};
    VK_RESULT_CHECK(
        vmaCreateBuffer(_allocator, &bufferInfo, &allocInfo, &result.buffer, &result.allocation, &allocationInfo));

    result.mappedData = allocationInfo.pMappedData;
    result.offset = allocationInfo.offset;
    return result;
}

AllocatedBuffer VulkanMemoryManager::createUploadBuffer(VkDeviceSize size)
{
    return createBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_SHARING_MODE_EXCLUSIVE, VMA_MEMORY_USAGE_AUTO,
                        uploadAllocationFlags(_config.persistentlyMapUploadBuffers));
}

AllocatedBuffer VulkanMemoryManager::createDeviceLocalBuffer(VkDeviceSize size, VkBufferUsageFlags usage)
{
    const VmaMemoryUsage memoryUsage =
        _config.preferDeviceMemory ? VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE : VMA_MEMORY_USAGE_AUTO;

    return createBuffer(size, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE, memoryUsage, 0);
}

void VulkanMemoryManager::destroyBuffer(AllocatedBuffer &buffer)
{
    if (buffer.allocation != VK_NULL_HANDLE || buffer.buffer != VK_NULL_HANDLE)
    {
        vmaDestroyBuffer(_allocator, buffer.buffer, buffer.allocation);
    }
    buffer = {};
}

AllocatedImage VulkanMemoryManager::createImage(const VkImageCreateInfo &imageInfo, VmaMemoryUsage memoryUsage)
{
    AllocatedImage result;

    //! An attachment that never leaves its pass needs no memory on a tiler. Preferred, not required: desktop GPUs have
    //! no such heap. https://docs.vulkan.org/guide/latest/memory_allocation.html#memory-allocation-transient
    const VmaAllocationCreateInfo allocInfo{
        .usage = memoryUsage,
        .preferredFlags = (imageInfo.usage & VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT) != 0
                              ? static_cast<VkMemoryPropertyFlags>(VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT)
                              : 0u,
    };

    VK_RESULT_CHECK(vmaCreateImage(_allocator, &imageInfo, &allocInfo, &result.image, &result.allocation, nullptr));

    return result;
}

AllocatedImage VulkanMemoryManager::createImage2D(VkFormat format, VkExtent2D extent, VkSampleCountFlagBits samples,
                                                  VkImageUsageFlags usage, u32 mipLevels)
{
    const VkImageCreateInfo imageInfo{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = format,
        .extent = {extent.width, extent.height, 1},
        .mipLevels = mipLevels,
        .arrayLayers = 1,
        .samples = samples,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    return createImage(imageInfo, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
}

void VulkanMemoryManager::destroyImage(AllocatedImage &image)
{
    if (image.allocation != VK_NULL_HANDLE || image.image != VK_NULL_HANDLE)
    {
        vmaDestroyImage(_allocator, image.image, image.allocation);
    }
    image = {};
}

void *VulkanMemoryManager::map(AllocatedBuffer &buffer)
{
    void *data = nullptr;
    VK_RESULT_CHECK(vmaMapMemory(_allocator, buffer.allocation, &data));
    buffer.mappedData = data;
    return data;
}

void VulkanMemoryManager::unmap(AllocatedBuffer &buffer)
{
    vmaUnmapMemory(_allocator, buffer.allocation);
    buffer.mappedData = nullptr;
}

VulkanMemoryManager::~VulkanMemoryManager()
{
    shutdown();
}

} // namespace vk
} // namespace aura3d
