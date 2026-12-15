#include "aura/Renderer/Vulkan/VkAura/VkUploadQueue/VkUploadQueue.h"

#include <algorithm>
#include <cstring>

#include "aura/Core/AuraException/AuraException.h"
#include "aura/Renderer/Vulkan/VkAura/VkBarrier/VkBarrier.h"

namespace aura3d
{
namespace vk
{

namespace
{

//! Covers the offset rule of every format here, and of a compressed block:
//! https://docs.vulkan.org/spec/latest/chapters/copies.html#VUID-vkCmdCopyBufferToImage-dstImage-07975
constexpr VkDeviceSize kAlignment = 16;
constexpr VkDeviceSize kStagingBytes = INK_MIB_TO_BYTES(4);
//! Staging memory a batch keeps between uses; a level load that needed more gives it back afterwards.
constexpr VkDeviceSize kRetainedBytes = INK_MIB_TO_BYTES(32);

} // namespace

VkUploadQueue::VkUploadQueue(VulkanMemoryManager &memory, VkTimelineQueue &queue, VkDevice device,
                             VkCommandPool commandPool)
    : _memory(memory), _queue(queue), _device(device), _commandPool(commandPool)
{
}

VkUploadQueue::~VkUploadQueue()
{
    for (Batch &batch : _batches)
        release(batch);
}

void VkUploadQueue::release(Batch &batch) noexcept
{
    if (batch.mapped)
        _memory.unmap(batch.staging);
    _memory.destroyBuffer(batch.staging);
    batch.mapped = false;
    batch.capacity = 0;
    batch.used = 0;
}

VkCommandBuffer VkUploadQueue::commands()
{
    Batch &current = batch();
    if (current.recording)
        return current.commands;

    _queue.wait(current.value);
    current.used = 0;
    if (current.capacity > kRetainedBytes)
        release(current);
    if (current.commands == VK_NULL_HANDLE)
    {
        const VkCommandBufferAllocateInfo info{
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = _commandPool,
            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1,
        };
        VK_RESULT_CHECK(vkAllocateCommandBuffers(_device, &info, &current.commands));
    }
    //! Beginning implicitly resets: the pool was made with RESET_COMMAND_BUFFER.
    const VkCommandBufferBeginInfo begin{
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    VK_RESULT_CHECK(vkBeginCommandBuffer(current.commands, &begin));
    current.recording = true;
    return current.commands;
}

VkUploadQueue::Staged VkUploadQueue::stage(std::span<const std::byte> bytes)
{
    const auto offset = [this]
    {
        return ink::align_up(batch().used, kAlignment);
    };
    const auto fits = [&]
    {
        return offset() <= batch().capacity && bytes.size() <= batch().capacity - offset();
    };
    //! Opening the batch is what makes its staging memory free to write, so it comes first.
    static_cast<void>(commands());
    if (!fits() && batch().used != 0)
    {
        flush();
        static_cast<void>(commands());
    }
    Batch &current = batch();
    if (!fits())
    {
        release(current);
        const VkDeviceSize capacity = std::max<VkDeviceSize>(bytes.size(), kStagingBytes);
        current.staging = _memory.createUploadBuffer(capacity);
        current.capacity = capacity;
        if (!current.staging.mappedData)
            current.mapped = _memory.map(current.staging) != nullptr;
    }
    const VkDeviceSize start = offset();
    std::memcpy(static_cast<std::byte *>(current.staging.mappedData) + start, bytes.data(), bytes.size());
    current.used = start + bytes.size();
    return {current.staging.buffer, start};
}

AllocatedBuffer VkUploadQueue::createBuffer(std::span<const std::byte> bytes, VkBufferUsageFlags usage)
{
    const Staged source = stage(bytes);
    VkCommandBuffer cmd = commands();
    AllocatedBuffer buffer = _memory.createDeviceLocalBuffer(bytes.size(), usage);
    const VkBufferCopy region{source.offset, 0, bytes.size()};
    vkCmdCopyBuffer(cmd, source.buffer, buffer.buffer, 1, &region);
    _geometryCopied = true;
    return buffer;
}

VkCommandBuffer VkUploadQueue::close()
{
    Batch &current = batch();
    if (!current.recording)
        return VK_NULL_HANDLE;
    if (_geometryCopied)
        recordMemoryBarrier(
            current.commands, {VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT},
            {VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT, VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT});
    _geometryCopied = false;
    //! Staging memory need not be coherent:
    //! https://gpuopen-librariesandsdks.github.io/VulkanMemoryAllocator/html/memory_mapping.html
    if (current.used != 0)
        VK_RESULT_CHECK(vmaFlushAllocation(_memory.getAllocator(), current.staging.allocation, 0, current.used));
    VK_RESULT_CHECK(vkEndCommandBuffer(current.commands));
    return current.commands;
}

void VkUploadQueue::submitted(u64 value) noexcept
{
    Batch &current = batch();
    if (!current.recording)
        return;
    current.recording = false;
    current.value = value;
    _current = (_current + 1) % _batches.size();
}

void VkUploadQueue::flush()
{
    if (VkCommandBuffer cmd = close(); cmd != VK_NULL_HANDLE)
        submitted(_queue.submit({.commands = {&cmd, 1}}));
}

} // namespace vk
} // namespace aura3d
