#ifndef AURA_RENDERER_PIPELINE_H
#define AURA_RENDERER_PIPELINE_H

#pragma once

#include <cstddef>
#include <span>
#include <string>

#include "aura/Renderer/PipelineState.h"
#include "aura/Renderer/RenderHandles.h"
#include "aura/Renderer/Shader.h"

namespace aura3d
{

/// Where a pipeline's vertices come from.
enum class VertexInput : u8
{
    Mesh, //!< A mesh's gfx::Vertex3D: location 0 position (vec3f), 1 uv (vec2f), 2 colour (vec4f), 3 normal (vec3f).
    None, //!< Nothing bound: the shader builds each vertex from vertex_index, as a full-screen pass does.
};

/**
 * @brief Your own vertex and fragment shaders: the engine draws with them and decides nothing about the look.
 *
 * Written once, in WGSL, for both GPU backends (see Shader). What a shader reads is declared the same way on both:
 *
 *   - group 0: texN at binding 2N and its sampler samN at 2N + 1. A depth map is a `texture_depth_2d`, and its bit in
 *     @c depthTextures says so here;
 *   - group 1: BufferN, a `var<uniform>`, at binding N;
 *   - group 2: the Constants, a `var<uniform>`, at binding 0.
 *
 * As many as you declare here, within IRenderer::pipelineLimits(); docs/16-custom-pipelines.md has a worked example.
 * Clip space is y-up with depth in [0, 1] on both; a render target's texture holds its top row first, so sample it at
 * `vec2f(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5)`.
 */
struct PipelineDesc
{
    Shader vertex;
    Shader fragment; //!< One source may hold both stages and be given twice.
    std::string vertexEntry = "vs_main";
    std::string fragmentEntry = "fs_main";
    PipelineState state = PipelineState::DepthTest | PipelineState::DepthWrite | PipelineState::CullBackFaces;
    VertexInput input = VertexInput::Mesh;
    u32 textures = 0;      //!< texN the shaders read, N from 0.
    u32 depthTextures = 0; //!< Bit N: texN is a depth map.
    u32 buffers = 0;       //!< BufferN the shaders read, N from 0.
    u32 constantBytes = 0; //!< Size of Constants: a multiple of 16.
};

/// What this device lets a pipeline use; createPipeline() refuses more.
struct PipelineLimits
{
    u32 textures = 0;
    u32 buffers = 0;
    u32 constantBytes = 0; //!< Past this, put the data in a buffer.
    usize bufferBytes = 0; //!< What one BufferN shows: the first bufferBytes of its buffer.
};

/// One draw with a pipeline: everything it reads, given here, so nothing is left bound for the next draw.
struct PipelineDraw
{
    PipelineHandle pipeline;
    MeshHandle mesh;     //!< VertexInput::Mesh.
    u32 vertexCount = 0; //!< VertexInput::None.
    u32 instanceCount = 1;
    std::span<const std::byte> constants;    //!< At most PipelineDesc::constantBytes; the rest reads as zero.
    std::span<const TextureHandle> textures; //!< One per texN; a missing or invalid one samples white.
    std::span<const BufferHandle> buffers;   //!< One per BufferN, from IRenderer::createBuffer().
};

} // namespace aura3d

#endif // AURA_RENDERER_PIPELINE_H
