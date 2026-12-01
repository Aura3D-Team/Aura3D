#include "aura/Core/AuraCore.h"

namespace aura3d::gfx
{

u32 packColor(const glm::vec4 &color) noexcept
{
    const glm::uvec4 bytes{glm::round(glm::clamp(color, 0.0f, 1.0f) * 255.0f)};
    return bytes.r | (bytes.g << 8u) | (bytes.b << 16u) | (bytes.a << 24u);
}

void expandQuads(std::span<const Quad> quads, std::vector<BatchVertex> &vertices, std::vector<u32> &indices)
{
    constexpr f32 kUnorm8 = 1.0f / 255.0f;
    constexpr f32 kUnorm16 = 1.0f / 65535.0f;

    vertices.resize(quads.size() * 4);
    indices.resize(quads.size() * 6);

    for (usize i = 0; i < quads.size(); ++i)
    {
        const Quad &quad = quads[i];
        const glm::vec4 color =
            glm::vec4(quad.color & 0xFFu, (quad.color >> 8u) & 0xFFu, (quad.color >> 16u) & 0xFFu, quad.color >> 24u) *
            kUnorm8;

        const glm::vec2 uvMin = glm::vec2(quad.uv[0], quad.uv[1]) * kUnorm16;
        const glm::vec2 uvMax = glm::vec2(quad.uv[2], quad.uv[3]) * kUnorm16;
        const glm::vec2 end = quad.position + quad.size;

        BatchVertex *corner = &vertices[i * 4];
        corner[0] = {{quad.position, 0.0f}, uvMin, color};
        corner[1] = {{end.x, quad.position.y, 0.0f}, {uvMax.x, uvMin.y}, color};
        corner[2] = {{end, 0.0f}, uvMax, color};
        corner[3] = {{quad.position.x, end.y, 0.0f}, {uvMin.x, uvMax.y}, color};

        const auto base = static_cast<u32>(i * 4);

        u32 *index = &indices[i * 6];
        index[0] = base, index[1] = base + 1, index[2] = base + 2;
        index[3] = base + 2, index[4] = base + 3, index[5] = base;
    }
}

} // namespace aura3d::gfx
