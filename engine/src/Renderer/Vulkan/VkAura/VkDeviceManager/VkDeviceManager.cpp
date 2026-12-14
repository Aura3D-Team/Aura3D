#include "aura/Renderer/Vulkan/VkAura/VkDeviceManager/VkDeviceManager.h"

#include <algorithm>
#include <set>

#include "aura/Core/AuraException/AuraException.h"
#include "aura/Core/AuraSettings/AuraSettings.h"
#include "aura/Renderer/Vulkan/VkAura/VkDebugMode/VkCountingAllocator.h"
#include "aura/Renderer/Vulkan/VkAura/VkDescriptors/VkDescriptors.h"

namespace aura3d
{
namespace vk
{

namespace
{

//! Whether @p device offers every extension in @p wanted.
//! https://docs.vulkan.org/spec/latest/chapters/extensions.html#vkEnumerateDeviceExtensionProperties
[[nodiscard]] bool hasExtensions(VkPhysicalDevice device, const std::vector<const char *> &wanted)
{
    u32 count = 0;
    vkEnumerateDeviceExtensionProperties(device, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> offered(count);
    vkEnumerateDeviceExtensionProperties(device, nullptr, &count, offered.data());
    std::set<std::string> missing(wanted.begin(), wanted.end());
    for (const VkExtensionProperties &extension : offered)
        missing.erase(extension.extensionName);
    return missing.empty();
}

/**
 * @brief The first thing this backend cannot do without that @p device lacks, or an empty string.
 *
 * Checked while devices are compared, so a capable GPU is found behind an older one, and a machine with none falls
 * through to the next backend with a message that says why. In order:
 *  - VK_KHR_swapchain, and a queue family that draws, computes and presents to the window's surface:
 *    https://docs.vulkan.org/spec/latest/chapters/VK_KHR_surface/wsi.html#vkGetPhysicalDeviceSurfaceSupportKHR
 *  - Vulkan 1.3, with dynamicRendering and synchronization2, which every 1.3 driver must support:
 *    https://docs.vulkan.org/spec/latest/chapters/features.html#features-requirements
 *  - timelineSemaphore (required since 1.2), what VkTimelineQueue is.
 *  - What VkBindlessTable is made of: partiallyBound, since most slots hold no texture yet;
 *    sampledImageUpdateAfterBind, since a new texture is written while recorded command buffers reference the table;
 *    shaderSampledImageArrayDynamicIndexing, since a draw's index comes from its push constants; and room for the
 *    table, of which the specification promises a hundred times as much wherever it promises the features.
 *    https://docs.vulkan.org/samples/latest/samples/extensions/descriptor_indexing/README.html
 */
[[nodiscard]] std::string missingRequirement(VkPhysicalDevice device, const VkDeviceData &wanted)
{
    //! Checked here rather than after the choice, so that a GPU that cannot show the window (one of two in a laptop) is
    //! passed over for one that can, instead of taking the whole backend down.
    if (!hasExtensions(device, wanted.vkDeviceExtensions))
        return "the device extensions it needs (VK_KHR_swapchain)";
    if (VkQueueManager::findQueueFamilyIndex(device, wanted.exclusiveQueueFlags, wanted.presentTo) == UINT32_MAX)
        return "a queue that draws, computes and presents to this window";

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
        !features.features.shaderSampledImageArrayDynamicIndexing)
        return "descriptor indexing for the bindless texture table";

    // NOLINTNEXTLINE(bugprone-invalid-enum-default-initialization): a Vulkan output struct starts zeroed.
    VkPhysicalDeviceVulkan12Properties limits{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES};
    VkPhysicalDeviceProperties2 all{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &limits};
    vkGetPhysicalDeviceProperties2(device, &all);
    //! The limits count a whole pipeline layout: the rest of it binds a handful of buffers.
    constexpr u32 kOtherBindings = 16;
    if (std::min(limits.maxPerStageDescriptorUpdateAfterBindSampledImages,
                 limits.maxDescriptorSetUpdateAfterBindSampledImages) < kBindlessTextures ||
        std::min(limits.maxPerStageDescriptorUpdateAfterBindSamplers, limits.maxDescriptorSetUpdateAfterBindSamplers) <
            kBindlessSamplers ||
        limits.maxPerStageUpdateAfterBindResources < kBindlessTextures + kBindlessSamplers + kOtherBindings)
        return "room for the bindless texture table";
    return {};
}

} // namespace

VkPhysicalDeviceFeatures chosenFeatures(const VkPhysicalDeviceFeatures &supported) noexcept
{
    return {.drawIndirectFirstInstance = supported.drawIndirectFirstInstance,
            .samplerAnisotropy = supported.samplerAnisotropy,
            .shaderSampledImageArrayDynamicIndexing = VK_TRUE};
}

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
    const std::string &gpuPreference = _vkDeviceCreationData.gpuPreference;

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

        if (const std::string missing = missingRequirement(device, _vkDeviceCreationData); !missing.empty())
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

    if (_vkDeviceCreationData.exclusiveQueueFlags != 0)
    {
        _vkQueueManager.pushQueueInfo(_physicalDevice, _vkDeviceCreationData.exclusiveQueueFlags, 1.0f,
                                      _vkDeviceCreationData.presentTo);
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
    //! A pass then records inline and executes secondary buffers only where draws were recorded on workers. Older
    //! headers (the NDK's) do not know the extension, and a build with them goes without.
    //! https://docs.vulkan.org/refpages/latest/refpages/source/VkRenderingFlagBits.html
#ifdef VK_KHR_maintenance7
    const bool hasMaintenance7 = hasExtensions(_physicalDevice, {VK_KHR_MAINTENANCE_7_EXTENSION_NAME});
    VkPhysicalDeviceMaintenance7FeaturesKHR supportedMaintenance7{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_7_FEATURES_KHR};
    if (hasMaintenance7)
        supportedVk12Features.pNext = &supportedMaintenance7;
#endif
    VkPhysicalDeviceFeatures2 supportedFeatures2{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                                                 .pNext = &supportedVk12Features};
    vkGetPhysicalDeviceFeatures2(_physicalDevice, &supportedFeatures2);
#ifdef VK_KHR_maintenance7
    _mixedPassContents = hasMaintenance7 && supportedMaintenance7.maintenance7 == VK_TRUE;
#endif
    _bufferDeviceAddressSupported = supportedVk12Features.bufferDeviceAddress == VK_TRUE;
    const bool anisotropy = supportedFeatures2.features.samplerAnisotropy == VK_TRUE;

    if (!_bufferDeviceAddressSupported)
    {
        INK_WARN << "Physical device does not support bufferDeviceAddress; "
                    "VulkanMemoryManager will not request it either.";
    }

    //! What missingRequirement() checked for.
    VkPhysicalDeviceVulkan13Features enabledVk13Features{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
                                                         .synchronization2 = VK_TRUE,
                                                         .dynamicRendering = VK_TRUE};
    std::vector<const char *> extensions = _vkDeviceCreationData.vkDeviceExtensions;
#ifdef VK_KHR_maintenance7
    VkPhysicalDeviceMaintenance7FeaturesKHR enabledMaintenance7{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_7_FEATURES_KHR, .maintenance7 = VK_TRUE};
    if (_mixedPassContents)
    {
        enabledVk13Features.pNext = &enabledMaintenance7;
        extensions.push_back(VK_KHR_MAINTENANCE_7_EXTENSION_NAME);
    }
#endif
    VkPhysicalDeviceVulkan12Features enabledVk12Features{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
        .pNext = &enabledVk13Features,
        .descriptorBindingSampledImageUpdateAfterBind = VK_TRUE,
        .descriptorBindingPartiallyBound = VK_TRUE,
        .timelineSemaphore = VK_TRUE,
        //! Resolves your VUID-VkMemoryAllocateInfo-flags-03331 error -- but
        //! only when the device actually supports it (see above).
        .bufferDeviceAddress = _bufferDeviceAddressSupported ? VK_TRUE : VK_FALSE};

    VkPhysicalDeviceFeatures2 enabledFeatures2{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                                               .pNext = &enabledVk12Features,
                                               .features = chosenFeatures(supportedFeatures2.features)};
    if (!enabledFeatures2.features.drawIndirectFirstInstance)
        INK_WARN << "Vulkan: no drawIndirectFirstInstance on this device; DrawIndexedIndirect::firstInstance must be 0";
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
    _deviceInfo.enabledExtensionCount = static_cast<u32>(extensions.size());
    _deviceInfo.ppEnabledExtensionNames = extensions.data();
    _deviceInfo.pEnabledFeatures = nullptr; //! No need to be &_deviceFeatures;

    //! Paired with the vkDestroyDevice in the destructor; see
    //! hostAllocationCallbacks() for why neither site is #ifdef'd.
    result = vkCreateDevice(_physicalDevice, &_deviceInfo, hostAllocationCallbacks(), &_device);
    VK_RESULT_CHECK(result);
    loader::deviceCreated(*_vkInstance, _device);

    u32 familyIndex = _vkQueueManager.findQueueFamilyIndex(_physicalDevice, _vkDeviceCreationData.exclusiveQueueFlags,
                                                           _vkDeviceCreationData.presentTo);
    _vkQueueManager.setupQueue(_device, familyIndex, _vkDeviceCreationData.exclusiveQueueFlags);
    for (const VkQueueFlags &f : _vkDeviceCreationData.concurrentQueueFlags)
    {
        u32 familyIndex = _vkQueueManager.findQueueFamilyIndex(_physicalDevice, f);
        _vkQueueManager.setupQueue(_device, familyIndex, f);
    }

    INK_VERBOSE << "Logical Vulkan device created successfully.";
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
