#ifndef VULKANARENABLOCK_H
#define VULKANARENABLOCK_H

#pragma once

#include "aura/Renderer/Vulkan/VulkanBackend.h"

/**
 * @file VulkanArenaBlock.h
 * @brief What VulkanResources.cpp makes and VulkanDraw.cpp binds.
 */

namespace aura3d
{
namespace vk
{

/// A mapped buffer, and the descriptor sets that show it. Both go with the block: the arena drops one only after the
/// GPU is done with its frame.
struct VulkanBackend::Block final : gpu::ArenaBlock
{
    Block(VulkanMemoryManager &owner, VkDevice device, const AllocatedBuffer &buffer, usize size)
        : memory(buffer), pools(device, static_cast<u32>(BlockUse::Count)), _owner(owner)
    {
        bytes = {static_cast<std::byte *>(buffer.mappedData), size};
    }
    ~Block() override
    {
        _owner.destroyBuffer(memory);
    }

    AllocatedBuffer memory;
    VkDescriptorPools pools;
    std::array<VkDescriptorSet, static_cast<usize>(BlockUse::Count)> sets{};

  private:
    VulkanMemoryManager &_owner;
};

// NOLINTBEGIN(bugprone-signed-bitwise): Vulkan flag bits are C enums.
//! Everything a createBuffer() buffer is used for, and the accesses that can need to see an earlier write.
inline constexpr SyncScope kBufferUses{
    VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT |
        VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_HOST_BIT,
    VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_UNIFORM_READ_BIT |
        VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_READ_BIT |
        VK_ACCESS_2_HOST_READ_BIT};
// NOLINTEND(bugprone-signed-bitwise)
inline constexpr SyncScope kCopyWrites{VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT};

} // namespace vk
} // namespace aura3d

#endif // VULKANARENABLOCK_H
