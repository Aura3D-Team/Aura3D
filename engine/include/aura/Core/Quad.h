#ifndef AURA_CORE_QUAD_H
#define AURA_CORE_QUAD_H

#pragma once

#include <array>
#include <span>
#include <vector>

#include <glm/glm.hpp>

#include "aura/Core/AuraCore.h"

/**
 * @file Quad.h
 * @brief gfx::Quad, the 24-byte rectangle IRenderer::drawQuads() takes, and the functions that fill it.
 *
 * @code
 * const std::array<gfx::Quad, 1> panel{{{{10, 10}, gfx::packSize({200, 40}), gfx::packColor({0.1f, 0.1f, 0.1f, 1})}}};
 * renderer.drawQuads(panel, {});
 * @endcode
 *
 * A quad is one instance, read as vertex attributes at instance rate; the vertex shader (batch.wgsl's vs_quad) makes
 * its four corners from the vertex index, so no vertex or index is ever stored for it.
 *   - Instance-rate attributes: https://docs.vulkan.org/spec/latest/chapters/fxvertex.html#fxvertex-input-address-calculation
 *     and https://www.w3.org/TR/webgpu/#enumdef-gpuvertexstepmode
 *   - The attribute formats each field is read as: https://www.w3.org/TR/webgpu/#enumdef-gpuvertexformat
 *
 * | Field      | Written by  | Read by the GPU as                        |
 * |------------|-------------|-------------------------------------------|
 * | `position` | you         | `float32x2`                               |
 * | `size`     | packSize()  | `float16x2`                               |
 * | `color`    | packColor() | `unorm8x4`, then sRGB decoded to linear   |
 * | `uv`       | packUv()    | `uint16x4`, then divided by 65536         |
 */

namespace aura3d::gfx
{

/// One rectangle for IRenderer::drawQuads(): 24 bytes, against the 168 a drawBatch() quad spends on four BatchVertex
/// and six indices.
struct Quad
{
    glm::vec2 position;                            //! Top-left corner; lies on z = 0.
    u32 size = 0;                                  //! Width and height as f16, width low: see packSize().
    u32 color = 0xFFFFFFFFu;                       //! sRGB8 RGB and linear alpha, red low: see packColor().
    std::array<u16, 4> uv{0, 0, 0xFFFFu, 0xFFFFu}; //! min.x, min.y, max.x, max.y of the texture: see packUv().
};
static_assert(sizeof(Quad) == 24, "batch.wgsl's vs_quad and gpu::VertexLayout::Quad read Quad at a 24-byte stride");

/// Linear @p color as Quad::color, clamped to [0, 1]. RGB is encoded to sRGB, so the 8 bits go where the eye tells
/// shades apart and dark ones keep their precision; alpha stays linear. Costs three pow(): pack once, not per quad.
/// https://registry.khronos.org/DataFormat/specs/1.3/dataformat.1.3.html#TRANSFER_SRGB
[[nodiscard]] u32 packColor(const glm::vec4 &color) noexcept;

/// @p size as Quad::size. Whole sizes are exact to 2048, then step by 2 to 4096; fractions keep 11 bits. Floating, not
/// fixed point, so a BatchSpace::World size keeps its precision at any scale.
/// https://registry.khronos.org/OpenGL-Refpages/gl4/html/packHalf2x16.xhtml
[[nodiscard]] u32 packSize(glm::vec2 size) noexcept;

/// The texture rectangle from @p min to @p max as Quad::uv, clamped to [0, 1]. Stored as u16 / 65536 with 65535
/// standing for 1, so every texel edge of a power-of-two texture is exact. A @p min past @p max on an axis mirrors it.
[[nodiscard]] std::array<u16, 4> packUv(glm::vec2 min, glm::vec2 max) noexcept;

/// Replaces @p vertices and @p indices with @p quads as drawBatch() geometry, decoded as the GPU decodes them:
/// IRenderer::drawQuads()'s path on a backend with no instanced one.
void expandQuads(std::span<const Quad> quads, std::vector<BatchVertex> &vertices, std::vector<u32> &indices);

} // namespace aura3d::gfx

#endif // AURA_CORE_QUAD_H
