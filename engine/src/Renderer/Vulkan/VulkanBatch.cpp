#include "aura/Renderer/Vulkan/VulkanRenderer.h"

#include <algorithm>
#include <cstring>
#include <functional>

#include "aura/Core/AuraException/AuraException.h"
#include "aura/Core/Profiling/FrameProfiler.h"
#include "aura/aura.h"

namespace aura3d
{
namespace vk
{

std::optional<std::pair<u32, u32>> VulkanRenderer::_uploadBatch(std::span<const gfx::BatchVertex> vertices,
                                                                std::span<const u32> indices)
{
    const u32 frame = _currentFrame;
    // Every recorded batch keeps its own slice until the frame fence completes.
    const VkDeviceSize vertexOffset = _batchVertexUsed[frame];
    const VkDeviceSize indexOffset = _batchIndexUsed[frame];
    const VkDeviceSize vertexEnd = vertexOffset + vertices.size_bytes();
    const VkDeviceSize indexEnd = indexOffset + indices.size_bytes();

    _growBatchBuffer(_batchVertexBuffers[frame], _batchVertexCapacity[frame], vertexEnd, 65536, kVertexRingUsage);
    _growBatchBuffer(_batchIndexBuffers[frame], _batchIndexCapacity[frame], indexEnd, 16384,
                     VK_BUFFER_USAGE_INDEX_BUFFER_BIT);

    AllocatedBuffer &vertexBuffer = _batchVertexBuffers[frame];
    AllocatedBuffer &indexBuffer = _batchIndexBuffers[frame];
    if (!vertexBuffer.mappedData || !indexBuffer.mappedData)
        return std::nullopt;

    std::memcpy(static_cast<u8 *>(vertexBuffer.mappedData) + vertexOffset, vertices.data(), vertices.size_bytes());
    std::memcpy(static_cast<u8 *>(indexBuffer.mappedData) + indexOffset, indices.data(), indices.size_bytes());

    VK_RESULT_CHECK(vmaFlushAllocation(_memoryManager->getAllocator(), vertexBuffer.allocation, vertexOffset,
                                       vertices.size_bytes()));
    VK_RESULT_CHECK(
        vmaFlushAllocation(_memoryManager->getAllocator(), indexBuffer.allocation, indexOffset, indices.size_bytes()));

    _batchVertexUsed[frame] = vertexEnd;
    _batchIndexUsed[frame] = indexEnd;
    //! Both offsets advance in whole elements, so they divide exactly.
    return std::pair{static_cast<u32>(vertexOffset / sizeof(gfx::BatchVertex)),
                     static_cast<u32>(indexOffset / sizeof(u32))};
}

void VulkanRenderer::_growBatchBuffer(AllocatedBuffer &buffer, VkDeviceSize &capacity, VkDeviceSize needed,
                                      VkDeviceSize minimum, VkBufferUsageFlags usage)
{
    if (needed <= capacity)
        return;
    // Write-combined system RAM: written once and read once per frame, so the GPU's single fetch over PCIe is
    // cheaper than the CPU writing through a device-local BAR mapping (measured 7x slower at 1.3 MB a frame).
    constexpr VmaAllocationCreateFlags kDynamicFlags =
        VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    // Old draws retain the old buffer; only new batches use the replacement.
    auto &retired = _batchRetiredBuffers[_currentFrame];
    retired.reserve(retired.size() + 1);
    const VkDeviceSize newCapacity = std::max({needed, minimum, capacity * 2});
    const AllocatedBuffer replacement = _memoryManager->createBuffer(newCapacity, usage, VK_SHARING_MODE_EXCLUSIVE,
                                                                     VMA_MEMORY_USAGE_AUTO_PREFER_HOST, kDynamicFlags);
    if (buffer.buffer != VK_NULL_HANDLE)
        retired.push_back(buffer);
    buffer = replacement;
    capacity = newCapacity;
}

std::optional<VkDeviceSize> VulkanRenderer::_reserveTransient(VkDeviceSize bytes, VkDeviceSize alignment)
{
    const u32 frame = _currentFrame;
    //! Instances share the batch vertex ring. Batch draws address it in whole BatchVertex units, so the
    //! ring's end is left on such a boundary again after the instances.
    const VkDeviceSize offset = (_batchVertexUsed[frame] + alignment - 1) / alignment * alignment;
    const VkDeviceSize end = offset + bytes;
    _growBatchBuffer(_batchVertexBuffers[frame], _batchVertexCapacity[frame], end, 65536, kVertexRingUsage);
    if (!_batchVertexBuffers[frame].mappedData)
        return std::nullopt;
    constexpr VkDeviceSize kStride = sizeof(gfx::BatchVertex);
    _batchVertexUsed[frame] = (end + kStride - 1) / kStride * kStride;
    return offset;
}

std::optional<VkDeviceSize> VulkanRenderer::_uploadTransient(std::span<const std::byte> instances,
                                                             VkDeviceSize alignment)
{
    const std::optional<VkDeviceSize> offset = _reserveTransient(instances.size_bytes(), alignment);
    if (!offset)
        return std::nullopt;
    AllocatedBuffer &buffer = _batchVertexBuffers[_currentFrame];
    std::memcpy(static_cast<u8 *>(buffer.mappedData) + *offset, instances.data(), instances.size_bytes());
    VK_RESULT_CHECK(
        vmaFlushAllocation(_memoryManager->getAllocator(), buffer.allocation, *offset, instances.size_bytes()));
    return offset;
}

bool VulkanRenderer::_updateVertexBuffer(VertexBufferHandle handle, std::span<const gfx::Vertex3D> vertices)
{
    //! A transfer on the frame's primary buffer, so no pass may be open.
    const VertexBufferInfo *target = _vertexBufferOf(handle);
    if (!target || _recordState != RecordState::Recording || !_pipelineReady || vertices.size() > target->vertexCount)
        return false;
    const std::optional<VkDeviceSize> offset = _uploadTransient(std::as_bytes(vertices));
    if (!offset)
        return false;
    VkCommandBuffer cmd = _cmdBuffers[_currentFrame];
    //! Earlier frames' vertex reads finish before the copy overwrites them; the copy lands before this frame's.
    const VkBufferMemoryBarrier beforeCopy{
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .srcAccessMask = 0,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .buffer = target->buffer,
        .offset = 0,
        .size = VK_WHOLE_SIZE,
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1,
                         &beforeCopy, 0, nullptr);
    const VkBufferCopy region{*offset, 0, vertices.size_bytes()};
    vkCmdCopyBuffer(cmd, _batchVertexBuffers[_currentFrame].buffer, target->buffer, 1, &region);
    VkBufferMemoryBarrier afterCopy = beforeCopy;
    afterCopy.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    afterCopy.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0, 0, nullptr, 1,
                         &afterCopy, 0, nullptr);
    return true;
}

void VulkanRenderer::_destroyBatchBuffers()
{
    if (!_memoryManager || !_memoryManager->isInitialized())
        return;

    //! Bounded by the vector's own size rather than GetMaxFramesInFlight():
    //! this can run before _createDescriptorSets() ever has (a teardown after
    //! a failed partial init), when these are still empty, and .size() is
    //! then correctly 0 rather than indexing off the end.
    for (u32 frame = 0; frame < _batchVertexBuffers.size(); ++frame)
    {
        if (_batchVertexBuffers[frame].buffer != VK_NULL_HANDLE)
            _memoryManager->destroyBuffer(_batchVertexBuffers[frame]);
        if (_batchIndexBuffers[frame].buffer != VK_NULL_HANDLE)
            _memoryManager->destroyBuffer(_batchIndexBuffers[frame]);

        //! Anything a mid-frame grow orphaned is still owed a free: teardown is
        //! past every fence, so this is the last and safest chance to take it.
        for (AllocatedBuffer &retired : _batchRetiredBuffers[frame])
            _memoryManager->destroyBuffer(retired);

        _batchRetiredBuffers[frame].clear();

        _batchVertexBuffers[frame] = {};
        _batchIndexBuffers[frame] = {};
        _batchVertexCapacity[frame] = 0;
        _batchIndexCapacity[frame] = 0;
        _batchVertexUsed[frame] = 0;
        _batchIndexUsed[frame] = 0;
    }
}

bool VulkanRenderer::_canDrawBatch() const noexcept
{
    return _recordState == RecordState::InPass && _pipelineReady && _sceneCmd != VK_NULL_HANDLE &&
           _bindlessTextureSet != VK_NULL_HANDLE;
}

void VulkanRenderer::_bindBatch(VkGraphicsPipelineManager &manager, TextureHandle texture, gfx::BatchSpace space)
{
    VkCommandBuffer cmd = _sceneCmd;
    const VkPipeline pipeline = manager.getPipeline();
    if (_recorded.pipeline != pipeline)
    {
        manager.cmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS);
        manager.cmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, 1, &_bindlessTextureSet, 0, nullptr);
        _recorded.pipeline = pipeline;
        _recorded.staticSetsBound = false;
    }
    if (!_recorded.viewportSet)
    {
        VkGraphicsPipelineManager::cmdSetViewportAndScissor(cmd, _passExtent);
        _recorded.viewportSet = true;
    }

    const BatchPushConstants pushConstants{batchTransform(space), _textureArrayIndexOf(texture)};
    manager.cmdPushConstants(cmd, &pushConstants);

    //! Bound once per run of batches and quads: each draw addresses its own slice by offset.
    const VkBuffer vertexBuffer = _batchVertexBuffers[_currentFrame].buffer;
    if (_recorded.vertexBuffer != vertexBuffer)
    {
        constexpr VkDeviceSize kOrigin = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &vertexBuffer, &kOrigin);
        _recorded.vertexBuffer = vertexBuffer;
    }
}

void VulkanRenderer::drawBatch(std::span<const gfx::BatchVertex> vertices, std::span<const u32> indices,
                               TextureHandle texture, gfx::BatchSpace space)
{
    AURA_FRAME_SCOPE(space == gfx::BatchSpace::Screen ? FramePhase::RecordOverlay : FramePhase::RecordScene);

    if (!_canDrawBatch() || vertices.empty() || indices.empty())
        return;

    const auto first = _uploadBatch(vertices, indices);
    if (!first)
        return;

    _bindBatch(*_vkBatchPipelineManager, texture, space);
    const VkBuffer indexBuffer = _batchIndexBuffers[_currentFrame].buffer;
    if (_recorded.indexBuffer != indexBuffer || _recorded.indexType != VK_INDEX_TYPE_UINT32)
    {
        vkCmdBindIndexBuffer(_sceneCmd, indexBuffer, 0, VK_INDEX_TYPE_UINT32);
        _recorded.indexBuffer = indexBuffer;
        _recorded.indexType = VK_INDEX_TYPE_UINT32;
    }

    vkCmdDrawIndexed(_sceneCmd, static_cast<u32>(indices.size()), 1, first->second, static_cast<i32>(first->first), 0);
}

std::span<gfx::Quad> VulkanRenderer::allocateQuads(usize count)
{
    //! The ring belongs to the frame being recorded: one started after this would reuse the space.
    ensureFrame();
    if (_recordState == RecordState::Idle || count == 0)
        return IRenderer::allocateQuads(count);
    const std::optional<VkDeviceSize> offset = _reserveTransient(count * sizeof(gfx::Quad), sizeof(gfx::Quad));
    if (!offset)
        return IRenderer::allocateQuads(count);
    auto *first =
        reinterpret_cast<gfx::Quad *>(static_cast<u8 *>(_batchVertexBuffers[_currentFrame].mappedData) + *offset);
    return {first, count};
}

void VulkanRenderer::drawQuads(std::span<const gfx::Quad> quads, TextureHandle texture, gfx::BatchSpace space)
{
    AURA_FRAME_SCOPE(space == gfx::BatchSpace::Screen ? FramePhase::RecordOverlay : FramePhase::RecordScene);

    if (!_canDrawBatch() || quads.empty())
        return;

    //! Quads from allocateQuads() are already in the ring; anything else is copied in. Both sit at a whole Quad,
    //! so the instances are addressed by firstInstance through the batches' binding at 0.
    const AllocatedBuffer &ring = _batchVertexBuffers[_currentFrame];
    const auto *base = static_cast<const std::byte *>(ring.mappedData);
    const auto *data = reinterpret_cast<const std::byte *>(quads.data());
    std::optional<VkDeviceSize> offset;
    //! std::less_equal: a total order even over pointers into different objects.
    const std::less_equal<const std::byte *> notAfter;
    if (base && notAfter(base, data) && notAfter(data + quads.size_bytes(), base + _batchVertexUsed[_currentFrame]))
    {
        offset = static_cast<VkDeviceSize>(data - base);
        VK_RESULT_CHECK(
            vmaFlushAllocation(_memoryManager->getAllocator(), ring.allocation, *offset, quads.size_bytes()));
    }
    else
        offset = _uploadTransient(std::as_bytes(quads), sizeof(gfx::Quad));
    if (!offset)
        return;

    _bindBatch(*_vkQuadPipelineManager, texture, space);
    vkCmdDraw(_sceneCmd, 6, static_cast<u32>(quads.size()), 0, static_cast<u32>(*offset / sizeof(gfx::Quad)));
}

} // namespace vk
} // namespace aura3d
