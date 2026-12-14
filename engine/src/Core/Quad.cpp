#include <array>
#include <cmath>

#include <glm/gtc/packing.hpp>

#include "aura/Core/Quad.h"

namespace aura3d::gfx
{

namespace
{

//! The sRGB transfer functions: https://registry.khronos.org/DataFormat/specs/1.3/dataformat.1.3.html#TRANSFER_SRGB
[[nodiscard]] f32 srgbToLinear(f32 c) noexcept
{
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

//! packUv()'s inverse, as batch.wgsl's vs_quad decodes it.
[[nodiscard]] f32 unpackUv(u16 value) noexcept
{
    return value == 0xFFFFu ? 1.0f : static_cast<f32>(value) / 65536.0f;
}

[[nodiscard]] f32 linearToSrgb(f32 c) noexcept
{
    return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

//! What vs_quad's decode yields for each sRGB8 value.
const std::array<f32, 256> kSrgbToLinear = []() noexcept
{
    std::array<f32, 256> table{};
    for (usize i = 0; i < table.size(); ++i)
        table[i] = srgbToLinear(static_cast<f32>(i) / 255.0f);
    return table;
}();

} // namespace

u32 packColor(const glm::vec4 &color) noexcept
{
    const glm::vec4 clamped = glm::clamp(color, 0.0f, 1.0f);
    const glm::uvec4 bytes{glm::round(
        glm::vec4(linearToSrgb(clamped.r), linearToSrgb(clamped.g), linearToSrgb(clamped.b), clamped.a) * 255.0f)};
    return bytes.r | (bytes.g << 8u) | (bytes.b << 16u) | (bytes.a << 24u);
}

u32 packSize(glm::vec2 size) noexcept
{
    return glm::packHalf2x16(size);
}

std::array<u16, 4> packUv(glm::vec2 min, glm::vec2 max) noexcept
{
    //! 1.0 would need 65536; the top code stands for it instead, and decodes to exactly 1.
    const glm::u16vec4 packed{glm::min(glm::round(glm::clamp(glm::vec4(min, max), 0.0f, 1.0f) * 65536.0f), 65535.0f)};
    return {packed.x, packed.y, packed.z, packed.w};
}

void expandQuads(std::span<const Quad> quads, std::vector<BatchVertex> &vertices, std::vector<u32> &indices)
{
    constexpr f32 kUnorm8 = 1.0f / 255.0f;

    vertices.resize(quads.size() * 4);
    indices.resize(quads.size() * 6);

    for (usize i = 0; i < quads.size(); ++i)
    {
        const Quad &quad = quads[i];
        const glm::vec4 color{kSrgbToLinear[quad.color & 0xFFu], kSrgbToLinear[(quad.color >> 8u) & 0xFFu],
                              kSrgbToLinear[(quad.color >> 16u) & 0xFFu],
                              static_cast<f32>(quad.color >> 24u) * kUnorm8};

        const glm::vec2 uvMin{unpackUv(quad.uv[0]), unpackUv(quad.uv[1])};
        const glm::vec2 uvMax{unpackUv(quad.uv[2]), unpackUv(quad.uv[3])};
        const glm::vec2 end = quad.position + glm::unpackHalf2x16(quad.size);

        //! drawBatch()'s list, where vs_quad draws a strip: the other diagonal, but an axis-aligned rectangle covers
        //! the same pixels either way, as the rasterization rules give an edge's samples to exactly one triangle.
        //! https://docs.vulkan.org/spec/latest/chapters/primsrast.html#primsrast-polygons-basic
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
