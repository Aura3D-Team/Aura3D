#include "aura/Renderer/Gpu/GpuTypes.h"

#include <array>
#include <cstddef>

namespace aura3d
{
namespace gpu
{

namespace
{

constexpr std::array kMeshAttributes{
    VertexAttribute{0, 3, offsetof(gfx::Vertex3D, pos)},
    VertexAttribute{1, 2, offsetof(gfx::Vertex3D, texCoord)},
    VertexAttribute{2, 4, offsetof(gfx::Vertex3D, color)},
    VertexAttribute{3, 3, offsetof(gfx::Vertex3D, normal)},
};
constexpr std::array kBatchAttributes{
    VertexAttribute{0, 3, offsetof(gfx::BatchVertex, pos)},
    VertexAttribute{1, 2, offsetof(gfx::BatchVertex, texCoord)},
    VertexAttribute{2, 4, offsetof(gfx::BatchVertex, color)},
};

} // namespace

std::span<const VertexAttribute> attributesOf(VertexLayout layout) noexcept
{
    switch (layout)
    {
    case VertexLayout::Mesh:
        return kMeshAttributes;
    case VertexLayout::Batch:
        return kBatchAttributes;
    case VertexLayout::None:
        break;
    }
    return {};
}

u32 strideOf(VertexLayout layout) noexcept
{
    switch (layout)
    {
    case VertexLayout::Mesh:
        return sizeof(gfx::Vertex3D);
    case VertexLayout::Batch:
        return sizeof(gfx::BatchVertex);
    case VertexLayout::None:
        break;
    }
    return 0;
}

} // namespace gpu
} // namespace aura3d
