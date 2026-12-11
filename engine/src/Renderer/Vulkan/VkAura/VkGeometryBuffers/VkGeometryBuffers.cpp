#include "aura/Renderer/Vulkan/VkAura/VkGeometryBuffers/VkGeometryBuffers.h"

#include <cstddef>

namespace aura3d
{
namespace vk
{

VkGeometryBuffers::~VkGeometryBuffers()
{
    for (VertexBufferInfo &vertices : _vertices)
        _memory.destroyBuffer(vertices.memory);
    for (IndexBufferInfo &indices : _indices)
        _memory.destroyBuffer(indices.memory);
}

VertexBufferHandle VkGeometryBuffers::createVertices(std::span<const gfx::Vertex3D> vertices)
{
    if (vertices.empty())
    {
        INK_WARN << "VkGeometryBuffers: refusing an empty vertex buffer";
        return {};
    }
    _vertices.reserve(_vertices.size() + 1);
    //! TRANSFER_DST comes with every device-local buffer, which is what IRenderer::updateMesh() copies into.
    _vertices.push_back(
        {_uploads.createBuffer(std::as_bytes(vertices), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT), vertices.size()});
    return VertexBufferHandle{static_cast<u32>(_vertices.size())};
}

IndexBufferHandle VkGeometryBuffers::createIndices(std::span<const u16> indices)
{
    return createIndices(std::as_bytes(indices), indices.size(), VK_INDEX_TYPE_UINT16);
}

IndexBufferHandle VkGeometryBuffers::createIndices(std::span<const u32> indices)
{
    return createIndices(std::as_bytes(indices), indices.size(), VK_INDEX_TYPE_UINT32);
}

IndexBufferHandle VkGeometryBuffers::createIndices(std::span<const std::byte> bytes, usize count, VkIndexType type)
{
    if (bytes.empty())
    {
        INK_WARN << "VkGeometryBuffers: refusing an empty index buffer";
        return {};
    }
    _indices.reserve(_indices.size() + 1);
    _indices.push_back({_uploads.createBuffer(bytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT), static_cast<u32>(count), type});
    return IndexBufferHandle{static_cast<u32>(_indices.size())};
}

VkVertexInputBindingDescription meshVertexBinding() noexcept
{
    return {0, sizeof(gfx::Vertex3D), VK_VERTEX_INPUT_RATE_VERTEX};
}

AttributeDescriptionArray<VkVertexInputAttributeDescription> meshVertexAttributes() noexcept
{
    AttributeDescriptionArray<VkVertexInputAttributeDescription> attributes{};
    attributes[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(gfx::Vertex3D, pos)};
    attributes[1] = {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(gfx::Vertex3D, texCoord)};
    attributes[2] = {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(gfx::Vertex3D, color)};
    attributes[3] = {3, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(gfx::Vertex3D, normal)};
    //! A model matrix's four columns, then the three used of a normal matrix.
    constexpr u32 kInstanceColumns = MAX_ATTRIBUTE_DESCRIPTION_INSTANCED - MAX_ATTRIBUTE_DESCRIPTION_3D;
    for (u32 column = 0; column < kInstanceColumns; ++column)
        attributes[MAX_ATTRIBUTE_DESCRIPTION_3D + column] = {
            MAX_ATTRIBUTE_DESCRIPTION_3D + column, 1, VK_FORMAT_R32G32B32A32_SFLOAT,
            static_cast<u32>(column < 4 ? offsetof(InstanceData, model) + column * sizeof(glm::vec4)
                                        : offsetof(InstanceData, normalMatrix) + (column - 4) * sizeof(glm::vec4))};
    return attributes;
}

} // namespace vk
} // namespace aura3d
