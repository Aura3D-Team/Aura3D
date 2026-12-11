#ifndef VKGEOMETRYBUFFERS_H
#define VKGEOMETRYBUFFERS_H

#pragma once

#include <span>
#include <vector>

#include "aura/Renderer/RenderHandles.h"
#include "aura/Renderer/Vulkan/VkAura/VkUploadQueue/VkUploadQueue.h"

namespace aura3d
{
namespace vk
{

struct VertexBufferInfo
{
    AllocatedBuffer memory{};
    size_t vertexCount = 0;
};

struct IndexBufferInfo
{
    AllocatedBuffer memory{};
    u32 indexCount = 0;
    //! Replayed by vkCmdBindIndexBuffer, so 32-bit meshes are not truncated.
    VkIndexType indexType = VK_INDEX_TYPE_UINT16;
};

/**
 * @class VkGeometryBuffers
 * @brief The meshes' vertex and index buffers, device-local and filled through VkUploadQueue.
 *
 * Handles are dense 1-based counters, so resolving one in a draw is a bounds check and a load. Pointers returned by
 * find() last until the next create call.
 */
class VkGeometryBuffers
{
  public:
    VkGeometryBuffers(VulkanMemoryManager &memory, VkUploadQueue &uploads) : _memory(memory), _uploads(uploads)
    {
    }
    ~VkGeometryBuffers();

    VkGeometryBuffers(const VkGeometryBuffers &) = delete;
    VkGeometryBuffers &operator=(const VkGeometryBuffers &) = delete;

    //! An invalid handle when there is nothing to upload.
    [[nodiscard]] VertexBufferHandle createVertices(std::span<const gfx::Vertex3D> vertices);
    [[nodiscard]] IndexBufferHandle createIndices(std::span<const u16> indices);
    [[nodiscard]] IndexBufferHandle createIndices(std::span<const u32> indices);

    [[nodiscard]] const VertexBufferInfo *find(VertexBufferHandle handle) const noexcept
    {
        return isValidHandle(handle) && handle.value() <= _vertices.size() ? &_vertices[handle.value() - 1] : nullptr;
    }
    [[nodiscard]] const IndexBufferInfo *find(IndexBufferHandle handle) const noexcept
    {
        return isValidHandle(handle) && handle.value() <= _indices.size() ? &_indices[handle.value() - 1] : nullptr;
    }

  private:
    [[nodiscard]] IndexBufferHandle createIndices(std::span<const std::byte> bytes, usize count, VkIndexType type);

    VulkanMemoryManager &_memory;
    VkUploadQueue &_uploads;
    std::vector<VertexBufferInfo> _vertices;
    std::vector<IndexBufferInfo> _indices;
};

//! gfx::Vertex3D as vertex binding 0.
[[nodiscard]] VkVertexInputBindingDescription meshVertexBinding() noexcept;
//! Its attributes at locations 0-3, then InstanceData's from binding 1 at 4-10: the first
//! MAX_ATTRIBUTE_DESCRIPTION_3D serve a mesh alone, all MAX_ATTRIBUTE_DESCRIPTION_INSTANCED an instanced one.
[[nodiscard]] AttributeDescriptionArray<VkVertexInputAttributeDescription> meshVertexAttributes() noexcept;

} // namespace vk
} // namespace aura3d

#endif // VKGEOMETRYBUFFERS_H
