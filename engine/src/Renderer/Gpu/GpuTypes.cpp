#include "aura/Renderer/Gpu/GpuTypes.h"

#include <array>
#include <atomic>
#include <cstddef>

namespace aura3d
{
namespace gpu
{

namespace
{

constexpr std::array kMeshAttributes{
    VertexAttribute{0, VertexFormat::Float32x3, offsetof(gfx::Vertex3D, pos)},
    VertexAttribute{1, VertexFormat::Float32x2, offsetof(gfx::Vertex3D, texCoord)},
    VertexAttribute{2, VertexFormat::Float32x4, offsetof(gfx::Vertex3D, color)},
    VertexAttribute{3, VertexFormat::Float32x3, offsetof(gfx::Vertex3D, normal)},
};
constexpr std::array kBatchAttributes{
    VertexAttribute{0, VertexFormat::Float32x3, offsetof(gfx::BatchVertex, pos)},
    VertexAttribute{1, VertexFormat::Float32x2, offsetof(gfx::BatchVertex, texCoord)},
    VertexAttribute{2, VertexFormat::Float32x4, offsetof(gfx::BatchVertex, color)},
};
constexpr std::array kQuadAttributes{
    VertexAttribute{0, VertexFormat::Float32x2, offsetof(gfx::Quad, position)},
    VertexAttribute{1, VertexFormat::Float16x2, offsetof(gfx::Quad, size)},
    VertexAttribute{2, VertexFormat::Unorm8x4, offsetof(gfx::Quad, color)},
    VertexAttribute{3, VertexFormat::Uint16x4, offsetof(gfx::Quad, uv)},
};

std::atomic<u64> g_apiErrors{0};

} // namespace

u64 apiErrors() noexcept
{
    return g_apiErrors.load(std::memory_order_relaxed);
}

void countApiError() noexcept
{
    g_apiErrors.fetch_add(1, std::memory_order_relaxed);
}

std::span<const VertexAttribute> attributesOf(VertexLayout layout) noexcept
{
    switch (layout)
    {
    case VertexLayout::Mesh:
        return kMeshAttributes;
    case VertexLayout::Batch:
        return kBatchAttributes;
    case VertexLayout::Quad:
        return kQuadAttributes;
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
    case VertexLayout::Quad:
        return sizeof(gfx::Quad);
    case VertexLayout::None:
        break;
    }
    return 0;
}

} // namespace gpu
} // namespace aura3d
