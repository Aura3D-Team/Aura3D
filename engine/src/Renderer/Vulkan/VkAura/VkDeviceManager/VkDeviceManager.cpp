#include "aura/Renderer/Vulkan/VkAura/VkDeviceManager/VkDeviceManager.h"

#include <algorithm>
#include <limits>
#include <set>

#include "aura/Core/AuraException/AuraException.h"
#include "aura/Core/AuraSettings/AuraSettings.h"
#include "aura/Renderer/Vulkan/VkAura/VkDebugMode/VkCountingAllocator.h"

namespace aura3d
{
namespace vk
{

namespace
{

/**
 * @brief The first thing this backend cannot do without that @p device lacks, or an empty string.
 *
 * Checked while devices are compared, so a capable GPU is found behind an older one, and a machine with none falls
 * through to the next backend with a message that says why. In order:
 *  - Vulkan 1.3, with dynamicRendering and synchronization2, which every 1.3 driver must support:
 *    https://docs.vulkan.org/spec/latest/chapters/features.html#features-requirements
 *  - timelineSemaphore (required since 1.2), what VkTimelineQueue is.
 *  - The descriptor-indexing features of the bindless texture table: partiallyBound, since most slots hold no texture
 *    yet; sampledImageUpdateAfterBind, since a new texture is written while recorded command buffers reference the
 *    table; runtimeDescriptorArray, since its length is the device's own limit and not a constant in the SPIR-V.
 *    https://docs.vulkan.org/samples/latest/samples/extensions/descriptor_indexing/README.html
 */
[[nodiscard]] std::string missingRequirement(VkPhysicalDevice device)
{
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(device, &properties);
    if (properties.apiVersion < VK_API_VERSION_1_3)
        return "Vulkan 1.3";

    VkPhysicalDeviceVulkan13Features vk13{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceVulkan12Features vk12{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
                                          .pNext = &vk13};
    VkPhysicalDeviceFeatures2 features{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &vk12};
    vkGetPhysicalDeviceFeatures2(device, &features);
    if (!vk13.dynamicRendering || !vk13.synchronization2 || !vk12.timelineSemaphore)
        return "dynamic rendering, synchronization2 or timeline semaphores";
    if (!vk12.descriptorBindingPartiallyBound || !vk12.descriptorBindingSampledImageUpdateAfterBind ||
        !vk12.runtimeDescriptorArray)
        return "descriptor indexing for the bindless texture table";
    return {};
}

} // namespace

VkDeviceManager::VkDeviceManager(VkInstance *vkInstance, VkDeviceData vkDeviceData)
    : _vkInstance(vkInstance), _vkDeviceCreationData(std::move(vkDeviceData)), _deviceInfo(), _device(VK_NULL_HANDLE),
      _physicalDevice(VK_NULL_HANDLE), _physicaldeviceCount(0), _vkQueueManager(VkQueueManager())
{
    _setBestDevice(*_vkInstance);
}

VkDeviceManager::~VkDeviceManager()
{
    if (_device != VK_NULL_HANDLE)
    {
        vkDeviceWaitIdle(_device);
        vkDestroyDevice(_device, hostAllocationCallbacks());
        loader::deviceDestroyed(_device);
        _device = VK_NULL_HANDLE;
    }
    _vkInstance = nullptr;
    INK_TRACE << "VkDeviceManager deleted";
}

void VkDeviceManager::_setBestDevice(VkInstance vkInstance)
{
    VkResult result = vkEnumeratePhysicalDevices(vkInstance, &_physicaldeviceCount, nullptr);
    if (result != VK_SUCCESS || _physicaldeviceCount == 0)
    {
        throw AuraException(result != VK_SUCCESS ? result : VK_ERROR_INITIALIZATION_FAILED);
    }

    std::vector<VkPhysicalDevice> devices(_physicaldeviceCount);
    result = vkEnumeratePhysicalDevices(vkInstance, &_physicaldeviceCount, devices.data());
    VK_RESULT_CHECK(result);

    INK_VERBOSE << "Found " << _physicaldeviceCount << " Vulkan physical device(s).";

    u64 bestScore = 0;
    std::string rejected;
    const std::string gpuPreference = aura3d::AuraSettings::get()->get(aura3d::setting::vulkanGpu);

    for (const VkPhysicalDevice &device : devices)
    {
        VkPhysicalDeviceProperties deviceProperties;
        vkGetPhysicalDeviceProperties(device, &deviceProperties);

        VkPhysicalDeviceFeatures deviceFeatures;
        vkGetPhysicalDeviceFeatures(device, &deviceFeatures);

        INK_VERBOSE << "-------------------------------------------------------------------------------";
        INK_VERBOSE << "Device Name: " << deviceProperties.deviceName;
        INK_VERBOSE << "API Version: " << VK_VERSION_MAJOR(deviceProperties.apiVersion) << "."
                    << VK_VERSION_MINOR(deviceProperties.apiVersion) << "."
                    << VK_VERSION_PATCH(deviceProperties.apiVersion);
        INK_VERBOSE << "Driver Version: " << deviceProperties.driverVersion;
        INK_VERBOSE << "Vendor ID: " << deviceProperties.vendorID;
        INK_VERBOSE << "Device ID: " << deviceProperties.deviceID;
        INK_VERBOSE << "Device Type: " << deviceProperties.deviceType;

        if (const std::string missing = missingRequirement(device); !missing.empty())
        {
            INK_VERBOSE << "Skipped: no " << missing;
            rejected += std::string(rejected.empty() ? "" : "; ") + deviceProperties.deviceName + " has no " + missing;
            continue;
        }

        // Scoring the device
        u64 score = 0;

        constexpr u64 kPreferred = u64{1} << 40u;
        constexpr u64 kHardware = u64{1} << 36u;
        if (deviceProperties.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU)
            score += kHardware;
        if (gpuPreference == "integrated")
        {
            if (deviceProperties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU)
                score += kPreferred;
        }
        else if (gpuPreference != "any")
        {
            // Default: prefer discrete GPUs (dedicated graphics cards).
            if (deviceProperties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)
                score += kPreferred;
        }

        if (deviceFeatures.geometryShader)
        {
            score += 1000;
        }

        score += deviceProperties.apiVersion;

        score += deviceProperties.limits.maxImageDimension1D;
        score += deviceProperties.limits.maxImageDimension2D;
        score += deviceProperties.limits.maxImageDimension3D;

        INK_VERBOSE << "Score for this device: " << score;

        if (score > bestScore)
        {
            bestScore = score;
            _physicalDevice = device;
            _deviceProperties = deviceProperties;
            _deviceFeatures = deviceFeatures;
        }
    }

    if (_physicalDevice == VK_NULL_HANDLE)
    {
        throw AuraException("No Vulkan device has what Aura3D needs: " + rejected);
    }

    INK_VERBOSE << "-------------------------------------------------------------------------------";
    INK_VERBOSE << "Choosed device score: " << bestScore;
    INK_INFO << "GPU: " << _deviceProperties.deviceName;
    INK_VERBOSE << "-------------------------------------------------------------------------------";

    result = _checkDeviceExtensionSupport(_vkDeviceCreationData.vkDeviceExtensions);
    VK_RESULT_CHECK(result);

    if (_vkDeviceCreationData.exclusiveQueueFlags != 0)
    {
        _vkQueueManager.pushQueueInfo(_physicalDevice, _vkDeviceCreationData.exclusiveQueueFlags, 1.0f);
    }

    f32 priority = 0.95f;
    for (const VkQueueFlags &f : _vkDeviceCreationData.concurrentQueueFlags)
    {
        _vkQueueManager.pushQueueInfo(_physicalDevice, f, priority);
        priority -= 0.05f;
    }

    // Optional features are asked for only where they exist: some drivers accept an unsupported request without
    // turning the feature on, and VMA (told to use buffer device addresses) asserts the first time it needs it.
    // See supportsBufferDeviceAddress()'s doc comment.
    VkPhysicalDeviceVulkan12Features supportedVk12Features{.sType =
                                                               VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceFeatures2 supportedFeatures2{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                                                 .pNext = &supportedVk12Features};
    vkGetPhysicalDeviceFeatures2(_physicalDevice, &supportedFeatures2);
    _bufferDeviceAddressSupported = supportedVk12Features.bufferDeviceAddress == VK_TRUE;
    const bool anisotropy = supportedFeatures2.features.samplerAnisotropy == VK_TRUE;

    if (!_bufferDeviceAddressSupported)
    {
        INK_WARN << "Physical device does not support bufferDeviceAddress; "
                    "VulkanMemoryManager will not request it either.";
    }

    _maxBindlessTextures = _queryMaxBindlessTextures();

    //! What missingRequirement() checked for.
    VkPhysicalDeviceVulkan13Features enabledVk13Features{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
                                                         .synchronization2 = VK_TRUE,
                                                         .dynamicRendering = VK_TRUE};
    VkPhysicalDeviceVulkan12Features enabledVk12Features{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
        .pNext = &enabledVk13Features,
        .descriptorBindingSampledImageUpdateAfterBind = VK_TRUE,
        .descriptorBindingPartiallyBound = VK_TRUE,
        .runtimeDescriptorArray = VK_TRUE,
        .timelineSemaphore = VK_TRUE,
        //! Resolves your VUID-VkMemoryAllocateInfo-flags-03331 error -- but
        //! only when the device actually supports it (see above).
        .bufferDeviceAddress = _bufferDeviceAddressSupported ? VK_TRUE : VK_FALSE};

    VkPhysicalDeviceFeatures2 enabledFeatures2{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                                               .pNext = &enabledVk12Features};
    enabledFeatures2.features.samplerAnisotropy = anisotropy ? VK_TRUE : VK_FALSE;
    if (anisotropy)
    {
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(_physicalDevice, &properties);
        _maxSamplerAnisotropy = properties.limits.maxSamplerAnisotropy;
    }

    const std::vector<VkDeviceQueueCreateInfo> vkDeviceQueueCreateInfos = _vkQueueManager.getDeviceQueueCreateInfos();
    _deviceInfo.pNext = &enabledFeatures2;
    _deviceInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    _deviceInfo.queueCreateInfoCount = static_cast<u32>(vkDeviceQueueCreateInfos.size());
    _deviceInfo.pQueueCreateInfos = vkDeviceQueueCreateInfos.data();
    _deviceInfo.enabledLayerCount = static_cast<u32>(_vkDeviceCreationData.vkEnabledLayers.size());
    _deviceInfo.ppEnabledLayerNames = _vkDeviceCreationData.vkEnabledLayers.data();
    _deviceInfo.enabledExtensionCount = static_cast<u32>(_vkDeviceCreationData.vkDeviceExtensions.size());
    _deviceInfo.ppEnabledExtensionNames = _vkDeviceCreationData.vkDeviceExtensions.data();
    _deviceInfo.pEnabledFeatures = nullptr; //! No need to be &_deviceFeatures;

    //! Paired with the vkDestroyDevice in the destructor; see
    //! hostAllocationCallbacks() for why neither site is #ifdef'd.
    result = vkCreateDevice(_physicalDevice, &_deviceInfo, hostAllocationCallbacks(), &_device);
    VK_RESULT_CHECK(result);
    loader::deviceCreated(*_vkInstance, _device);

    u32 familyIndex = _vkQueueManager.findQueueFamilyIndex(_physicalDevice, _vkDeviceCreationData.exclusiveQueueFlags);
    _vkQueueManager.setupQueue(_device, familyIndex, _vkDeviceCreationData.exclusiveQueueFlags);
    for (const VkQueueFlags &f : _vkDeviceCreationData.concurrentQueueFlags)
    {
        u32 familyIndex = _vkQueueManager.findQueueFamilyIndex(_physicalDevice, f);
        _vkQueueManager.setupQueue(_device, familyIndex, f);
    }

    INK_VERBOSE << "Logical Vulkan device created successfully.";
}

u32 VkDeviceManager::_queryMaxBindlessTextures() const
{
    VkPhysicalDeviceDescriptorIndexingProperties indexingProperties{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES};
    VkPhysicalDeviceProperties2 properties2{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
                                            .pNext = &indexingProperties};
    vkGetPhysicalDeviceProperties2(_physicalDevice, &properties2);

    /*
     * A COMBINED_IMAGE_SAMPLER descriptor is charged against the sampler
     * *and* the sampled-image budget simultaneously, at both per-stage and
     * per-set scope, so the table can only be as large as the smallest of
     * those four update-after-bind limits. Desktop drivers report values in
     * the millions here and clamp to nothing; mobile drivers are where this
     * matters, and requesting more than they allow fails outright inside
     * vkCreateDescriptorSetLayout rather than degrading.
     */
    u32 deviceBudget = std::numeric_limits<u32>::max();
    for (const u32 deviceLimit : {indexingProperties.maxPerStageDescriptorUpdateAfterBindSampledImages,
                                  indexingProperties.maxPerStageDescriptorUpdateAfterBindSamplers,
                                  indexingProperties.maxDescriptorSetUpdateAfterBindSampledImages,
                                  indexingProperties.maxDescriptorSetUpdateAfterBindSamplers})
    {
        deviceBudget = std::min(deviceBudget, deviceLimit);
    }

    /*
     * Headroom, subtracted from the *device* budget rather than from the
     * request: the limits above are budgets for the whole pipeline layout,
     * not for this binding alone, and the 3D pipeline also spends
     * update-after-bind-capable slots on its transform and light UBOs.
     * Claiming the entire advertised budget for textures would leave a device
     * sitting exactly on its cap with nothing left for them -- but a device
     * whose budget is already far above the request should still get exactly
     * the request, with no clamp and no warning.
     */
    const u32 headroom = static_cast<u32>(AuraSettings::get()->get(setting::vulkanDescriptorHeadroom));
    deviceBudget = (deviceBudget > headroom) ? (deviceBudget - headroom) : 0;

    const u32 limit = std::min(kDesiredBindlessTextures, deviceBudget);

    if (limit < kMinBindlessTextures)
    {
        throw AuraException("Selected physical device has the descriptor-indexing features but "
                            "its update-after-bind limits are too small to host the bindless texture "
                            "table VulkanRenderer requires.");
    }

    if (limit < kDesiredBindlessTextures)
    {
        INK_WARN << "Bindless texture table clamped to " << limit
                 << " slots by device descriptor-indexing limits (asked for " << kDesiredBindlessTextures << ").";
    }

    INK_VERBOSE << "Bindless texture table capacity: " << limit << " slots.";
    return limit;
}

VkDevice *VkDeviceManager::getDevice()
{
    return &_device;
}

VkPhysicalDevice *VkDeviceManager::getPhysicalDevice()
{
    return &_physicalDevice;
}

VkDeviceData *VkDeviceManager::getDeviceCreationData()
{
    return &_vkDeviceCreationData;
}

VkQueueManager *VkDeviceManager::getQueueManager()
{
    return &_vkQueueManager;
}

VkBool32 VkDeviceManager::physicalDeviceHasQueueSurfaceSupport(VkSurfaceManager vkSurfaceManager,
                                                               const VkQueueFlags flags)
{
    return vkSurfaceManager.getQueuePhysicalDeviceSurfaceSupport(
        _physicalDevice, _vkQueueManager.getQueues(flags).front()->vkDeviceQueueCreateInfo.queueFamilyIndex);
}

VkResult VkDeviceManager::_checkDeviceExtensionSupport(std::vector<const char *> exts) const
{
    u32 extensionCount = 0;
    vkEnumerateDeviceExtensionProperties(_physicalDevice, nullptr, &extensionCount, nullptr);

    std::vector<VkExtensionProperties> availableExtensions(extensionCount);
    vkEnumerateDeviceExtensionProperties(_physicalDevice, nullptr, &extensionCount, availableExtensions.data());

    std::set<std::string> requiredExtensions(exts.begin(), exts.end());

    for (const VkExtensionProperties &extension : availableExtensions)
    {
        requiredExtensions.erase(extension.extensionName);
    }

    return requiredExtensions.empty() ? VK_SUCCESS : VK_ERROR_EXTENSION_NOT_PRESENT;
}

VkSampleCountFlagBits VkDeviceManager::getMaxUsableSampleCount() const
{
    const VkSampleCountFlags counts =
        _deviceProperties.limits.framebufferColorSampleCounts & _deviceProperties.limits.framebufferDepthSampleCounts;

    if (counts & VK_SAMPLE_COUNT_64_BIT)
        return VK_SAMPLE_COUNT_64_BIT;
    if (counts & VK_SAMPLE_COUNT_32_BIT)
        return VK_SAMPLE_COUNT_32_BIT;
    if (counts & VK_SAMPLE_COUNT_16_BIT)
        return VK_SAMPLE_COUNT_16_BIT;
    if (counts & VK_SAMPLE_COUNT_8_BIT)
        return VK_SAMPLE_COUNT_8_BIT;
    if (counts & VK_SAMPLE_COUNT_4_BIT)
        return VK_SAMPLE_COUNT_4_BIT;
    if (counts & VK_SAMPLE_COUNT_2_BIT)
        return VK_SAMPLE_COUNT_2_BIT;
    return VK_SAMPLE_COUNT_1_BIT;
}

f32 VkDeviceManager::maxSamplerAnisotropy() const noexcept
{
    return _maxSamplerAnisotropy;
}

} // namespace vk
} // namespace aura3d
