#ifndef AURA_RENDERER_COMPUTE_H
#define AURA_RENDERER_COMPUTE_H

#pragma once

#include <cstddef>
#include <functional>
#include <span>
#include <string>

#include <glm/glm.hpp>

#include "aura/Renderer/Shader.h"
#include "aura/aura.h"

namespace aura3d
{

/// One indexed draw's arguments, laid out as both GPU backends read them from a buffer.
struct DrawIndexedIndirect
{
    u32 indexCount = 0;
    u32 instanceCount = 0;
    u32 firstIndex = 0;
    i32 vertexOffset = 0;
    u32 firstInstance = 0;
};
static_assert(sizeof(DrawIndexedIndirect) == 20);

/// One instance as IRenderer::drawMeshInstancedIndirect() reads it: the model matrix, and its normal matrix in the
/// first three columns of the second.
struct InstanceTransform
{
    glm::mat4 model{1.0f};
    glm::mat4 normal{1.0f};
};
static_assert(sizeof(InstanceTransform) == 128);

/// What one workgroup of a compute dispatch sees on the software backend.
struct ComputeInvocation
{
    std::span<const std::span<std::byte>> buffers; //! The dispatch's buffers, in binding order.
    glm::uvec3 group{0};                           //! This workgroup's id.
    std::span<const std::byte> constants;          //! The dispatch's constants.
};

/// Bytes of constants a dispatch can carry.
inline constexpr usize kComputeConstantBytes = 128;

/**
 * @brief A compute kernel: one WGSL shader for both GPU backends (see Shader), and a C++ function for the software one.
 *
 *   - @c shader: the storage buffers as `var<storage, read_write>` at group 0 bindings 0..buffers-1, the constants as a
 *     `var<uniform>` of up to kComputeConstantBytes at group 1 binding 0.
 *   - @c cpu: called once per workgroup, the groups spread over the job system, so like a GPU kernel it must use
 *     atomics (std::atomic_ref) where groups share a value.
 *
 * Workgroup sizes are the shader's own; the C++ kernel loops over its group's items itself.
 */
struct ComputeDesc
{
    u32 buffers = 1;
    Shader shader;
    std::string entry = "main";
    std::function<void(const ComputeInvocation &)> cpu;
};

} // namespace aura3d

#endif // AURA_RENDERER_COMPUTE_H
