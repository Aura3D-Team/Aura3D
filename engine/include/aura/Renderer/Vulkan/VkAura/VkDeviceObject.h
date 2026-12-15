#ifndef VKDEVICEOBJECT_H
#define VKDEVICEOBJECT_H

#pragma once

#include <utility>

#include "aura/Renderer/Vulkan/VkAura/VkLoader/VkLoader.h"

namespace aura3d
{
namespace vk
{

/**
 * @class DeviceObject
 * @brief Owns one Vulkan object made from a device, as std::unique_ptr owns memory.
 *
 * For the objects that are made once and only ever replaced: pipelines, layouts, shader modules, descriptor pools.
 * Memory and images go through VulkanMemoryManager.
 */
template <typename T, void (*Destroy)(VkDevice, T) noexcept> class DeviceObject
{
  public:
    DeviceObject() = default;
    DeviceObject(VkDevice device, T object) noexcept : _device(device), _object(object)
    {
    }
    ~DeviceObject()
    {
        reset();
    }

    DeviceObject(DeviceObject &&other) noexcept
        : _device(other._device), _object(std::exchange(other._object, T{VK_NULL_HANDLE}))
    {
    }
    DeviceObject &operator=(DeviceObject &&other) noexcept
    {
        std::swap(_device, other._device);
        std::swap(_object, other._object);
        return *this;
    }

    void reset() noexcept
    {
        if (_object != VK_NULL_HANDLE)
            Destroy(_device, std::exchange(_object, T{VK_NULL_HANDLE}));
    }

    [[nodiscard]] T get() const noexcept
    {
        return _object;
    }
    explicit operator bool() const noexcept
    {
        return _object != VK_NULL_HANDLE;
    }

  private:
    VkDevice _device = VK_NULL_HANDLE;
    T _object = VK_NULL_HANDLE;
};

inline void destroyPipeline(VkDevice device, VkPipeline pipeline) noexcept
{
    vkDestroyPipeline(device, pipeline, nullptr);
}
inline void destroyPipelineLayout(VkDevice device, VkPipelineLayout layout) noexcept
{
    vkDestroyPipelineLayout(device, layout, nullptr);
}
inline void destroySetLayout(VkDevice device, VkDescriptorSetLayout layout) noexcept
{
    vkDestroyDescriptorSetLayout(device, layout, nullptr);
}
inline void destroyDescriptorPool(VkDevice device, VkDescriptorPool pool) noexcept
{
    vkDestroyDescriptorPool(device, pool, nullptr);
}
inline void destroyShaderModule(VkDevice device, VkShaderModule module) noexcept
{
    vkDestroyShaderModule(device, module, nullptr);
}

using PipelineObject = DeviceObject<VkPipeline, destroyPipeline>;
using PipelineLayoutObject = DeviceObject<VkPipelineLayout, destroyPipelineLayout>;
using SetLayoutObject = DeviceObject<VkDescriptorSetLayout, destroySetLayout>;
using DescriptorPoolObject = DeviceObject<VkDescriptorPool, destroyDescriptorPool>;
using ShaderModuleObject = DeviceObject<VkShaderModule, destroyShaderModule>;

} // namespace vk
} // namespace aura3d

#endif // VKDEVICEOBJECT_H
