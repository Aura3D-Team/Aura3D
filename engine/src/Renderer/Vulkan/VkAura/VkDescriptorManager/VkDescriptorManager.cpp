#include "aura/Renderer/Vulkan/VkAura/VkDescriptorManager/VkDescriptorManager.h"

#include "aura/Core/AuraException/AuraException.h"
#include "aura/Renderer/Vulkan/VkAura/VkAuraCore.h"

namespace aura3d
{
namespace vk
{

VkDescriptorManager::VkDescriptorManager(VkDevice *vkDevice, u32 bindlessTextureCapacity, i32 pool_size)
    : _vkDevice(vkDevice), _pool_size(pool_size)
{
    /*
     * Uniform-buffer sets: the transform (set 0) and light (set 2) sets, one
     * pair per frame in flight, allocated once.
     *
     * Combined-image-sampler sets: exactly one persistent bindless texture
     * array, shared by VulkanRenderer's scene and batch pipelines and declared
     * with descriptorCount == bindlessTextureCapacity. This is a fixed, one-time
     * reservation: it does not grow with the number of textures actually
     * created, which is the entire point of the bindless table.
     */
    std::array<VkDescriptorPoolSize, 4> poolSizes = {};

    poolSizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    poolSizes[0].descriptorCount = static_cast<u32>(_pool_size);

    poolSizes[1].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    poolSizes[1].descriptorCount = bindlessTextureCapacity;

    //! The transform set: one camera slot per setTransform(), picked by dynamic offset.
    poolSizes[2].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    poolSizes[2].descriptorCount = static_cast<u32>(_pool_size);

    //! The material table, once per light set.
    poolSizes[3].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    poolSizes[3].descriptorCount = static_cast<u32>(_pool_size);

    _poolCreateInfo = {};
    _poolCreateInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    _poolCreateInfo.poolSizeCount = static_cast<u32>(poolSizes.size());
    _poolCreateInfo.pPoolSizes = poolSizes.data();
    //! +4: the persistent bindless set, plus slack above the per-frame sets.
    _poolCreateInfo.maxSets = static_cast<u32>(_pool_size) * 2u + 4u;
    //! UPDATE_AFTER_BIND: a new texture is written into the bindless table even while a recorded, not yet executed
    //! command buffer references it.
    //! https://docs.vulkan.org/samples/latest/samples/extensions/descriptor_indexing/README.html
    _poolCreateInfo.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;

    VK_RESULT_CHECK(vkCreateDescriptorPool(*_vkDevice, &_poolCreateInfo, nullptr, &_descriptorPool));

    //! pPoolSizes pointed at the local array above; do not leave a dangling
    //! pointer behind on a member that outlives it.
    _poolCreateInfo.pPoolSizes = nullptr;
    _poolCreateInfo.poolSizeCount = 0;
}

/**
 * Destructor - Ensures resources are properly released
 */
VkDescriptorManager::~VkDescriptorManager()
{
    cleanup();
}

/**
 * Cleans up the descriptor pool
 *
 * When a descriptor pool is destroyed, all descriptor sets
 * allocated from it are automatically freed.
 */
void VkDescriptorManager::cleanup()
{
    vkDestroyDescriptorPool(*_vkDevice, _descriptorPool, nullptr);
}

/**
 * Allocates a descriptor set from the pool
 *
 * A descriptor set is an object that connects shader variables to resources.
 * The layout specified how many bindings are in the set and what types they are.
 *
 * @return The allocated descriptor set handle
 */
VkDescriptorSet VkDescriptorManager::allocateDescriptorSet(VkDescriptorSetLayout dSetLayout)
{
    VkDescriptorSetAllocateInfo allocInfo = {};
    allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool = _descriptorPool;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts = &dSetLayout;

    VkDescriptorSet descriptorSet;
    VK_RESULT_CHECK(vkAllocateDescriptorSets(*_vkDevice, &allocInfo, &descriptorSet));

    return descriptorSet;
}

/**
 * Updates a descriptor set with buffer information
 *
 * This connects a specific buffer to a specific binding point in a descriptor set.
 * The shader can then access this buffer through the binding point.
 */
void VkDescriptorManager::updateDescriptorSet(VkDescriptorSet descriptorSet, u32 binding, VkBuffer buffer,
                                              VkDeviceSize size, VkDeviceSize offset, VkDescriptorType type)
{
    VkDescriptorBufferInfo bufferInfo = {};
    bufferInfo.buffer = buffer;
    bufferInfo.offset = offset;
    bufferInfo.range = size;

    VkWriteDescriptorSet writeDescriptorSet = {};
    writeDescriptorSet.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writeDescriptorSet.dstSet = descriptorSet;
    writeDescriptorSet.dstBinding = binding;
    writeDescriptorSet.dstArrayElement = 0;
    writeDescriptorSet.descriptorType = type;
    writeDescriptorSet.descriptorCount = 1;
    writeDescriptorSet.pBufferInfo = &bufferInfo;

    vkUpdateDescriptorSets(*_vkDevice, 1, &writeDescriptorSet, 0, nullptr);
}

/**
 * Writes one element of a bindless combined-image-sampler array binding.
 */
void VkDescriptorManager::updateTextureArrayElement(VkDescriptorSet descriptorSet, u32 binding, u32 arrayElement,
                                                    VkImageView imageView, VkSampler sampler)
{
    VkDescriptorImageInfo imageInfo = {};
    imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    imageInfo.imageView = imageView;
    imageInfo.sampler = sampler;

    VkWriteDescriptorSet writeDescriptorSet = {};
    writeDescriptorSet.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writeDescriptorSet.dstSet = descriptorSet;
    writeDescriptorSet.dstBinding = binding;
    writeDescriptorSet.dstArrayElement = arrayElement;
    writeDescriptorSet.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writeDescriptorSet.descriptorCount = 1;
    writeDescriptorSet.pImageInfo = &imageInfo;

    vkUpdateDescriptorSets(*_vkDevice, 1, &writeDescriptorSet, 0, nullptr);
}

} // namespace vk
} // namespace aura3d
