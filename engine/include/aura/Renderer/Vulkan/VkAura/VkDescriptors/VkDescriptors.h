#ifndef VKDESCRIPTORS_H
#define VKDESCRIPTORS_H

#pragma once

#include <deque>
#include <span>
#include <vector>

#include "aura/Renderer/Gpu/GpuTypes.h"
#include "aura/Renderer/Vulkan/VkAura/VkDeviceObject.h"
#include "aura/Renderer/Vulkan/VkAura/VkMemory/VulkanMemoryManager/VulkanMemoryManager.h"

namespace aura3d
{
namespace vk
{

/**
 * @file VkDescriptors.h
 * @brief What shaders read through: set layouts, sets, and the one table that holds every texture.
 *
 * https://docs.vulkan.org/spec/latest/chapters/descriptorsets.html
 */

// NOLINTBEGIN(bugprone-signed-bitwise): Vulkan flag bits are C enums.
inline constexpr VkShaderStageFlags kDrawStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
// NOLINTEND(bugprone-signed-bitwise)

/// Slots in the arrays of engine/shaders/bindless.wgsl, where the same numbers stand.
inline constexpr u32 kBindlessTextures = 4096;
inline constexpr u32 kBindlessSamplers = 128;

/// @p flags, when given, is one per binding and makes the sets updatable after they were bound.
[[nodiscard]] SetLayoutObject createSetLayout(VkDevice device, std::span<const VkDescriptorSetLayoutBinding> bindings,
                                              std::span<const VkDescriptorBindingFlags> flags = {});
/// @p pushBytes are seen by both stages of a draw.
[[nodiscard]] PipelineLayoutObject createPipelineLayout(VkDevice device, std::span<const VkDescriptorSetLayout> sets,
                                                        u32 pushBytes = 0);

/// The writes that fill one descriptor set.
class VkDescriptorWriter
{
  public:
    explicit VkDescriptorWriter(VkDescriptorSet set) : _set(set)
    {
    }

    VkDescriptorWriter &buffer(u32 binding, VkDescriptorType type, VkBuffer buffer, VkDeviceSize range = VK_WHOLE_SIZE);
    VkDescriptorWriter &texture(u32 binding, VkImageView view, u32 element = 0);
    VkDescriptorWriter &sampler(u32 binding, VkSampler sampler, u32 element = 0);
    void write(VkDevice device) const;

  private:
    VkWriteDescriptorSet &_add(u32 binding, VkDescriptorType type, u32 element);

    VkDescriptorSet _set;
    std::vector<VkWriteDescriptorSet> _writes;
    std::deque<VkDescriptorImageInfo> _images; //!< Where they are stays put, which the writes point at.
    std::deque<VkDescriptorBufferInfo> _buffers;
};

/// Descriptor sets of any layout, for as long as this lives; another pool is added when the last has run out.
class VkDescriptorPools
{
  public:
    explicit VkDescriptorPools(VkDevice device, u32 setsPerPool = 128) : _device(device), _setsPerPool(setsPerPool)
    {
    }

    /// @p descriptors is how many the layout has. @throws AuraException when the device has no memory for a pool.
    [[nodiscard]] VkDescriptorSet allocate(VkDescriptorSetLayout layout, u32 descriptors);

  private:
    VkDevice _device;
    u32 _setsPerPool;
    std::vector<DescriptorPoolObject> _pools;
};

/**
 * @class VkBindlessTable
 * @brief Set 1 of the engine's own pipelines: every texture, sampler and material, bound once per command buffer.
 *
 * A draw names what it wants by index in its push constants, so changing texture or material costs no binding, and
 * draws recorded on several threads need no sets of their own. Slots no texture has taken stay empty, and a new one is
 * written while recorded command buffers use the table: PARTIALLY_BOUND and UPDATE_AFTER_BIND allow the two.
 * https://docs.vulkan.org/samples/latest/samples/extensions/descriptor_indexing/README.html
 */
class VkBindlessTable
{
  public:
    static constexpr u32 kMaterials = 4096;

    VkBindlessTable(VulkanMemoryManager &memory, VkDevice device);
    ~VkBindlessTable();

    VkBindlessTable(const VkBindlessTable &) = delete;
    VkBindlessTable &operator=(const VkBindlessTable &) = delete;

    /// Frames in flight may not read @p index any more. Past the table's end it does nothing.
    void setTexture(u32 index, VkImageView view);
    /// The new sampler's slot; the first one's, with a warning, when all are taken.
    [[nodiscard]] u32 addSampler(VkSampler sampler);
    /**
     * @brief Writes material @p slot (0 is the default one); past kMaterials it does nothing.
     *
     * A slot is given to a new material only once the frames that used the old one are done (HandleTable). A live one
     * is written again when one of its maps was destroyed: a frame still in flight may then read either version, and
     * both name textures that still exist, the old one being freed only after those frames.
     */
    void setMaterial(u32 slot, const gfx::MaterialUniforms &material);

    [[nodiscard]] VkDescriptorSetLayout layout() const noexcept
    {
        return _layout.get();
    }
    [[nodiscard]] VkDescriptorSet set() const noexcept
    {
        return _set;
    }

  private:
    VulkanMemoryManager &_memory;
    VkDevice _device;
    SetLayoutObject _layout;
    DescriptorPoolObject _pool;
    VkDescriptorSet _set = VK_NULL_HANDLE;
    AllocatedBuffer _materials{}; //!< Mapped, kMaterials entries.
    u32 _samplerCount = 0;
};

} // namespace vk
} // namespace aura3d

#endif // VKDESCRIPTORS_H
