#ifndef VKUPLOADQUEUE_H
#define VKUPLOADQUEUE_H

#pragma once

#include <array>

#include "aura/Renderer/Vulkan/VkAura/VkMemory/VulkanMemoryManager/VulkanMemoryManager.h"
#include "aura/Renderer/Vulkan/VkAura/VkTimelineQueue/VkTimelineQueue.h"

namespace aura3d
{
namespace vk
{

/**
 * @class VkUploadQueue
 * @brief Batches every CPU-to-GPU copy made between two frames (meshes, textures, atlas patches) into one command
 *        buffer and one staging buffer.
 *
 * Nothing here waits for the GPU in normal use. A batch is normally submitted together with the frame that first
 * reads it (see close()), in the same vkQueueSubmit2, so an upload adds no submission of its own. Three batches
 * rotate; a batch is recorded over only once the timeline has passed the value it was submitted with.
 *
 * Staging and submission guidance: https://docs.vulkan.org/tutorial/latest/04_Vertex_buffers/02_Staging_buffer.html
 */
class VkUploadQueue
{
  public:
    //! @p commandPool must allow resetting single command buffers, and outlive this object.
    VkUploadQueue(VulkanMemoryManager &memory, VkTimelineQueue &queue, VkDevice device, VkCommandPool commandPool);
    ~VkUploadQueue();

    VkUploadQueue(const VkUploadQueue &) = delete;
    VkUploadQueue &operator=(const VkUploadQueue &) = delete;

    //! Staging memory holding a copy of what was staged, for a vkCmdCopy* recorded into commands().
    struct Staged
    {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceSize offset = 0;
    };

    //! Copies @p bytes into the batch's staging memory. A batch that has no room left is submitted first, so stage
    //! before taking commands().
    [[nodiscard]] Staged stage(std::span<const std::byte> bytes);

    //! The open batch's command buffer. Opening one waits for what its slot last submitted, three batches ago.
    [[nodiscard]] VkCommandBuffer commands();

    //! A device-local buffer holding @p bytes, for the draws of the next frame on.
    [[nodiscard]] AllocatedBuffer createBuffer(std::span<const std::byte> bytes, VkBufferUsageFlags usage);

    /**
     * @brief Ends the open batch for the caller to submit ahead of its own commands.
     * @return The batch's command buffer, or null when nothing was recorded. The caller passes the value the
     *         submission returned to submitted().
     */
    [[nodiscard]] VkCommandBuffer close();
    void submitted(u64 value) noexcept;

    //! Submits the open batch on its own; what a readback needs, and a batch that ran out of room.
    void flush();

  private:
    struct Batch
    {
        AllocatedBuffer staging{}; //!< Host-visible and mapped for its whole life.
        VkDeviceSize capacity = 0;
        VkDeviceSize used = 0;
        VkCommandBuffer commands = VK_NULL_HANDLE;
        u64 value = 0; //!< Timeline value that retires the batch.
        bool recording = false;
        bool mapped = false; //!< By an explicit map() (vma.map_upload_buffers is off), so to be unmapped.
    };

    [[nodiscard]] Batch &batch() noexcept
    {
        return _batches[_current];
    }
    void release(Batch &batch) noexcept;

    VulkanMemoryManager &_memory;
    VkTimelineQueue &_queue;
    VkDevice _device;
    VkCommandPool _commandPool;
    std::array<Batch, 3> _batches{};
    usize _current = 0;
    bool _geometryCopied = false; //!< The open batch filled vertex or index buffers: one barrier covers them all.
};

} // namespace vk
} // namespace aura3d

#endif // VKUPLOADQUEUE_H
