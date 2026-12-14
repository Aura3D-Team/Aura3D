#include "aura/Renderer/Vulkan/VkAura/VkDescriptors/VkDescriptors.h"

#include <algorithm>
#include <array>
#include <cstring>

#include "aura/Core/AuraException/AuraException.h"

namespace aura3d
{
namespace vk
{

namespace
{

//! Descriptors of each type a pool has room for per set: slack and no limit, since a pool is made to fit the request
//! that outgrew the last.
constexpr u32 kDescriptorsPerSet = 8;

//! Bindings of bindless.wgsl.
constexpr u32 kMaterialBinding = 0;
constexpr u32 kTextureBinding = 1;
constexpr u32 kSamplerBinding = 2;

[[nodiscard]] DescriptorPoolObject createPool(VkDevice device, u32 sets, std::span<const VkDescriptorPoolSize> sizes,
                                              VkDescriptorPoolCreateFlags flags = 0)
{
    const VkDescriptorPoolCreateInfo info{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                          .flags = flags,
                                          .maxSets = sets,
                                          .poolSizeCount = static_cast<u32>(sizes.size()),
                                          .pPoolSizes = sizes.data()};
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VK_RESULT_CHECK(vkCreateDescriptorPool(device, &info, nullptr, &pool));
    return {device, pool};
}

[[nodiscard]] VkResult allocateSet(VkDevice device, VkDescriptorPool pool, VkDescriptorSetLayout layout,
                                   VkDescriptorSet &set) noexcept
{
    const VkDescriptorSetAllocateInfo info{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                           .descriptorPool = pool,
                                           .descriptorSetCount = 1,
                                           .pSetLayouts = &layout};
    return vkAllocateDescriptorSets(device, &info, &set);
}

} // namespace

SetLayoutObject createSetLayout(VkDevice device, std::span<const VkDescriptorSetLayoutBinding> bindings,
                                std::span<const VkDescriptorBindingFlags> flags)
{
    const VkDescriptorSetLayoutBindingFlagsCreateInfo flagsInfo{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO,
        .bindingCount = static_cast<u32>(flags.size()),
        .pBindingFlags = flags.data()};
    const VkDescriptorSetLayoutCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .pNext = flags.empty() ? nullptr : &flagsInfo,
        .flags = flags.empty() ? 0u
                               : static_cast<VkDescriptorSetLayoutCreateFlags>(
                                     VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT),
        .bindingCount = static_cast<u32>(bindings.size()),
        .pBindings = bindings.data()};
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    VK_RESULT_CHECK(vkCreateDescriptorSetLayout(device, &info, nullptr, &layout));
    return {device, layout};
}

PipelineLayoutObject createPipelineLayout(VkDevice device, std::span<const VkDescriptorSetLayout> sets, u32 pushBytes)
{
    const VkPushConstantRange push{kDrawStages, 0, pushBytes};
    const VkPipelineLayoutCreateInfo info{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                          .setLayoutCount = static_cast<u32>(sets.size()),
                                          .pSetLayouts = sets.data(),
                                          .pushConstantRangeCount = pushBytes > 0 ? 1u : 0u,
                                          .pPushConstantRanges = &push};
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VK_RESULT_CHECK(vkCreatePipelineLayout(device, &info, nullptr, &layout));
    return {device, layout};
}

// VkDescriptorWriter

VkWriteDescriptorSet &VkDescriptorWriter::_add(u32 binding, VkDescriptorType type, u32 element)
{
    return _writes.emplace_back(VkWriteDescriptorSet{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                                     .dstSet = _set,
                                                     .dstBinding = binding,
                                                     .dstArrayElement = element,
                                                     .descriptorCount = 1,
                                                     .descriptorType = type});
}

VkDescriptorWriter &VkDescriptorWriter::buffer(u32 binding, VkDescriptorType type, VkBuffer buffer, VkDeviceSize range)
{
    _add(binding, type, 0).pBufferInfo = &_buffers.emplace_back(buffer, 0, range);
    return *this;
}

VkDescriptorWriter &VkDescriptorWriter::texture(u32 binding, VkImageView view, u32 element)
{
    _add(binding, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, element).pImageInfo =
        &_images.emplace_back(VkSampler{VK_NULL_HANDLE}, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    return *this;
}

VkDescriptorWriter &VkDescriptorWriter::sampler(u32 binding, VkSampler sampler, u32 element)
{
    _add(binding, VK_DESCRIPTOR_TYPE_SAMPLER, element).pImageInfo =
        &_images.emplace_back(sampler, VkImageView{VK_NULL_HANDLE}, VK_IMAGE_LAYOUT_UNDEFINED);
    return *this;
}

void VkDescriptorWriter::write(VkDevice device) const
{
    vkUpdateDescriptorSets(device, static_cast<u32>(_writes.size()), _writes.data(), 0, nullptr);
}

// VkDescriptorPools

VkDescriptorSet VkDescriptorPools::allocate(VkDescriptorSetLayout layout, u32 descriptors)
{
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (!_pools.empty() && allocateSet(_device, _pools.back().get(), layout, set) == VK_SUCCESS)
        return set;
    const u32 room = _setsPerPool * std::max(descriptors, kDescriptorsPerSet);
    const std::array sizes{VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, room},
                           VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_SAMPLER, room},
                           VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, room},
                           VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, room},
                           VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, room}};
    _pools.push_back(createPool(_device, _setsPerPool, sizes));
    VK_RESULT_CHECK(allocateSet(_device, _pools.back().get(), layout, set));
    return set;
}

// VkBindlessTable

VkBindlessTable::VkBindlessTable(VulkanMemoryManager &memory, VkDevice device) : _memory(memory), _device(device)
{
    // NOLINTNEXTLINE(bugprone-signed-bitwise): Vulkan flag bits are C enums.
    constexpr VkDescriptorBindingFlags kArray =
        VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT;
    constexpr VkShaderStageFlags kFragment = VK_SHADER_STAGE_FRAGMENT_BIT;
    const std::array bindings{
        VkDescriptorSetLayoutBinding{kMaterialBinding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, kFragment, nullptr},
        VkDescriptorSetLayoutBinding{kTextureBinding, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kBindlessTextures, kFragment,
                                     nullptr},
        VkDescriptorSetLayoutBinding{kSamplerBinding, VK_DESCRIPTOR_TYPE_SAMPLER, kBindlessSamplers, kFragment,
                                     nullptr}};
    _layout = createSetLayout(device, bindings, std::array<VkDescriptorBindingFlags, 3>{0, kArray, kArray});
    const std::array sizes{VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1},
                           VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kBindlessTextures},
                           VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_SAMPLER, kBindlessSamplers}};
    _pool = createPool(device, 1, sizes, VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT);
    VK_RESULT_CHECK(allocateSet(device, _pool.get(), _layout.get(), _set));

    _materials =
        _memory.createBuffer(sizeof(gfx::MaterialUniforms) * kMaterials, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                             VK_SHARING_MODE_EXCLUSIVE, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
                             VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
    VkDescriptorWriter(_set)
        .buffer(kMaterialBinding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, _materials.buffer)
        .write(device);
}

VkBindlessTable::~VkBindlessTable()
{
    _memory.destroyBuffer(_materials);
}

void VkBindlessTable::setTexture(u32 index, VkImageView view)
{
    if (index < kBindlessTextures)
        VkDescriptorWriter(_set).texture(kTextureBinding, view, index).write(_device);
}

u32 VkBindlessTable::addSampler(VkSampler sampler)
{
    if (_samplerCount == kBindlessSamplers)
    {
        INK_WARN
            << "VkBindlessTable: more than " << kBindlessSamplers
            << " different SamplerDescs; a texture with this one is sampled with the first in the engine's shaders";
        return 0;
    }
    VkDescriptorWriter(_set).sampler(kSamplerBinding, sampler, _samplerCount).write(_device);
    return _samplerCount++;
}

void VkBindlessTable::setMaterial(u32 slot, const gfx::MaterialUniforms &material)
{
    if (slot >= kMaterials)
        return;
    const VkDeviceSize offset = sizeof(material) * slot;
    std::memcpy(static_cast<std::byte *>(_materials.mappedData) + offset, &material, sizeof(material));
    VK_RESULT_CHECK(vmaFlushAllocation(_memory.getAllocator(), _materials.allocation, offset, sizeof(material)));
}

} // namespace vk
} // namespace aura3d
