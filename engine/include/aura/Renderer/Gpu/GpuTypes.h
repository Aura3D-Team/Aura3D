#ifndef AURA_GPU_TYPES_H
#define AURA_GPU_TYPES_H

#pragma once

#include <deque>
#include <map>
#include <span>
#include <utility>
#include <vector>

#include <glm/glm.hpp>

#include "aura/Core/AuraCore.h"
#include "aura/Core/Quad.h"
#include "aura/Renderer/Gpu/FrameArena.h"
#include "aura/Renderer/Pipeline.h"
#include "aura/Renderer/RenderHandles.h"
#include "aura/Renderer/Texture.h"

/**
 * @file GpuTypes.h
 * @brief What GpuRenderer and the GPU backends say to each other, free of any graphics API.
 */

namespace aura3d
{
namespace gpu
{

/// The vertex structs a pipeline can be fed.
enum class VertexLayout : u8
{
    None,
    Mesh,  //!< gfx::Vertex3D
    Batch, //!< gfx::BatchVertex
    Quad,  //!< gfx::Quad, one per instance
};

/// How a vertex input is stored, named as WebGPU names it; the shader sees floats for all but Uint16x4.
/// https://www.w3.org/TR/webgpu/#enumdef-gpuvertexformat
enum class VertexFormat : u8
{
    Float32,
    Float32x2,
    Float32x3,
    Float32x4,
    Float16x2,
    Unorm8x4,
    Uint16x4,
};

/// One vertex input: @c format at @c offset in its struct.
struct VertexAttribute
{
    u32 location = 0;
    VertexFormat format = VertexFormat::Float32;
    u32 offset = 0;
};
[[nodiscard]] std::span<const VertexAttribute> attributesOf(VertexLayout layout) noexcept;
[[nodiscard]] u32 strideOf(VertexLayout layout) noexcept;
/// The layout advances once per instance rather than once per vertex.
[[nodiscard]] constexpr bool perInstance(VertexLayout layout) noexcept
{
    return layout == VertexLayout::Quad;
}

/// The fixed-function half of a pipeline; each backend turns it into its own API's state.
struct DrawState
{
    VertexLayout input = VertexLayout::Mesh;
    PipelineState state = PipelineState::None;
    bool passesAtEqualDepth = false; //!< Depth test less-or-equal instead of less.
    //! A triangle strip instead of a list. Each instance is a strip of its own, so none needs a restart index:
    //! https://docs.vulkan.org/spec/latest/chapters/drawing.html#drawing-triangle-strips
    bool strip = false;
};
inline constexpr DrawState kSceneState{
    VertexLayout::Mesh, PipelineState::DepthTest | PipelineState::DepthWrite | PipelineState::CullBackFaces};
//! Screen batches all sit on the near plane, hence at equal depth; blended texels must hide nothing drawn later.
inline constexpr DrawState kBatchState{VertexLayout::Batch, PipelineState::DepthTest | PipelineState::AlphaBlend, true};
//! The batch's state, drawn as one strip per gfx::Quad.
inline constexpr DrawState kQuadState{VertexLayout::Quad, kBatchState.state, kBatchState.passesAtEqualDepth, true};
/// A gfx::Quad is one four-vertex strip: four vertex shader runs, against six for a list without indices.
inline constexpr u32 kQuadVertices = 4;

/// Bytes every constant block is bound as, whatever its size, and so the most a pipeline's Constants can have. One
/// binding then serves all the constants of an arena block, at a dynamic offset.
inline constexpr u32 kConstantWindow = FrameArena::kTail;

/// How the picture of a render target is sampled, and how a depth map is.
inline constexpr SamplerDesc kTargetSampler{.wrapU = TextureWrap::ClampToEdge, .wrapV = TextureWrap::ClampToEdge};
inline constexpr SamplerDesc kDepthMapSampler{.magFilter = TextureFilter::Nearest,
                                              .minFilter = TextureFilter::Nearest,
                                              .mipFilter = TextureFilter::Nearest,
                                              .wrapU = TextureWrap::ClampToEdge,
                                              .wrapV = TextureWrap::ClampToEdge};

/// The `Camera` of frame.wgsl.
struct CameraUniforms
{
    glm::mat4 viewProj{1.0f};
    glm::vec4 position{0.0f};
};
static_assert(sizeof(CameraUniforms) == 80);

/// The engine's own two shaders for one backend; the batch one also holds vs_quad.
struct EngineShaders
{
    Shader scene;
    Shader batch;
};

struct GpuLimits
{
    u32 uniformAlignment = 256; //!< Dynamic uniform offsets are multiples of it.
    u32 textureSize = 0;        //!< Texels a side.
    u32 textures = ~0u;         //!< Textures, and
    u32 materials = ~0u;        //!< materials, the engine's own shaders can tell apart.
    bool coverage = false;      //!< Has TextureFormat::Coverage8; without, GpuRenderer expands it to RGBA8.
    //! Bytes of the largest buffer, past which creating one is invalid usage rather than a failure the API reports:
    //! https://docs.vulkan.org/spec/latest/chapters/limits.html#limits-maxBufferSize,
    //! https://www.w3.org/TR/webgpu/#dom-supported-limits-maxbuffersize
    u64 bufferSize = ~u64{0};
    PipelineLimits pipeline;
};

/// What the scene draws of one camera share: CameraUniforms and gfx::LightingUBO, in one arena block.
struct FrameUniforms
{
    ArenaBlock *block = nullptr;
    u32 camera = 0;   //!< Offset in the block,
    u32 lighting = 0; //!< and the other one.
};

/// One draw with the scene shader. Every handle in it is valid: GpuRenderer has put the defaults in.
struct SceneDraw
{
    VertexBufferHandle vertices;
    IndexBufferHandle indices; //!< The one exception: invalid draws @c count vertices in a row.
    TextureHandle texture;     //!< The albedo.
    u32 material = 0;          //!< In creation order; 0 is the default Material.
    u32 count = 0;
    u32 firstInstance = 0; //!< In InstanceTransforms from the start of the instance buffer.
    u32 instances = 1;
};

struct BatchDraw
{
    Slice vertices; //!< Aligned to sizeof(gfx::BatchVertex),
    Slice indices;  //!< and to sizeof(u32), so both can be addressed by element.
    glm::mat4 transform{1.0f};
    TextureHandle texture;
    u32 count = 0;
};

/// drawBatch()'s binding with one gfx::Quad per instance and no indices.
struct QuadDraw
{
    Slice quads; //!< Aligned to sizeof(gfx::Quad), so it can be addressed by firstInstance.
    glm::mat4 transform{1.0f};
    TextureHandle texture;
    u32 count = 0;
};

/// A PipelineDraw after validation: one texture per texN and one buffer per BufferN, all valid.
struct PipelineCall
{
    PipelineHandle pipeline;
    std::span<const TextureHandle> textures;
    std::span<const BufferHandle> buffers;
    Slice constants;
    VertexBufferHandle vertices; //!< Both invalid for VertexInput::None,
    IndexBufferHandle indices;
    u32 count = 0; //!< which draws this many vertices; otherwise indices.
    u32 instances = 1;
};

struct KernelCall
{
    ComputeHandle kernel;
    std::span<const BufferHandle> buffers;
    Slice constants; //!< kComputeConstantBytes.
    glm::uvec3 groups{0};
};

/// Errors the graphics API itself reported since the process started: Vulkan validation errors and WebGPU's uncaptured
/// errors. A correct program leaves it at zero; tests and debug tools read it.
///   - https://docs.vulkan.org/spec/latest/chapters/debugging.html#debugging-debug-messengers
///   - https://www.w3.org/TR/webgpu/#eventdef-gpudevice-uncapturederror
[[nodiscard]] u64 apiErrors() noexcept;
/// Counts one. The APIs call back on any thread they like, so it is atomic.
void countApiError() noexcept;

/// Objects by handle. GpuRenderer issues handles in creation order, from 1, and the backend's tables follow the same
/// count, so a handle means the same object on both sides and finding it is a bounds check and a load.
template <typename H, typename T> class HandleTable
{
  public:
    H add(T value)
    {
        _entries.push_back(std::move(value));
        return H{static_cast<u32>(_entries.size())};
    }
    /// The handle the next add() returns.
    [[nodiscard]] H next() const noexcept
    {
        return H{static_cast<u32>(_entries.size()) + 1};
    }

    [[nodiscard]] T *find(H handle) noexcept
    {
        return handle.isValid() && handle.value() <= _entries.size() ? &_entries[handle.value() - 1] : nullptr;
    }
    [[nodiscard]] const T *find(H handle) const noexcept
    {
        return handle.isValid() && handle.value() <= _entries.size() ? &_entries[handle.value() - 1] : nullptr;
    }
    /// For a handle known to be one of these.
    [[nodiscard]] T &operator[](H handle) noexcept
    {
        return _entries[handle.value() - 1];
    }
    [[nodiscard]] const T &operator[](H handle) const noexcept
    {
        return _entries[handle.value() - 1];
    }

    [[nodiscard]] auto begin() noexcept
    {
        return _entries.begin();
    }
    [[nodiscard]] auto end() noexcept
    {
        return _entries.end();
    }
    [[nodiscard]] usize size() const noexcept
    {
        return _entries.size();
    }
    void clear() noexcept
    {
        _entries.clear();
    }

  private:
    std::vector<T> _entries;
};

/**
 * @brief Descriptor sets or bind groups by what is bound in them, so one is written once and used until it is cleared.
 *
 * @code
 * std::vector<u32> &key = cache.key();
 * for (TextureHandle texture : textures)
 *     key.push_back(texture.value());
 * use(cache.find([&] { return write(textures); }));
 * @endcode
 */
template <typename Set> class BindingCache
{
  public:
    /// The key of the next find(), emptied; kept between calls, so a hit allocates nothing.
    [[nodiscard]] std::vector<u32> &key() noexcept
    {
        _key.clear();
        return _key;
    }

    template <typename Make> const Set &find(Make &&make)
    {
        if (const auto found = _sets.find(_key); found != _sets.end())
            return found->second;
        return _sets.emplace(_key, std::forward<Make>(make)()).first->second;
    }

    void clear() noexcept
    {
        _sets.clear();
    }

  private:
    std::map<std::vector<u32>, Set> _sets;
    std::vector<u32> _key;
};

/// Something per kind of pass, as a pipeline is: both APIs compile one for the exact formats it draws into. There are
/// only ever a few kinds, so this searches a list. What find() and add() return stays where it is.
template <typename Formats, typename T> class PerPass
{
  public:
    [[nodiscard]] T *find(const Formats &formats) noexcept
    {
        for (auto &[made, value] : _entries)
            if (made == formats)
                return &value;
        return nullptr;
    }

    T &add(const Formats &formats, T value)
    {
        return _entries.emplace_back(formats, std::move(value)).second;
    }

    [[nodiscard]] const std::deque<std::pair<Formats, T>> &entries() const noexcept
    {
        return _entries;
    }

    void clear() noexcept
    {
        _entries.clear();
    }

  private:
    std::deque<std::pair<Formats, T>> _entries;
};

/**
 * @brief The engine's own pipelines, a Set for each kind of pass drawn so far, all built from one set of shader
 * Modules.
 *
 * What both GPU backends share of them: a pass' set is built the first time it is asked for, so its first frame does
 * not wait; a reload builds every set again before replacing any, so a shader that fails leaves the running ones.
 * Modules and Set each have complete(), false when the API rejected one of their objects. A backend supplies how a Set
 * is built:
 *
 * @code
 * return _engine.find(formats, std::bind_front(&VkPipelines::_build, this));
 * @endcode
 */
template <typename Formats, typename Modules, typename Set> class EnginePipelines
{
  public:
    /// Takes @p modules as the ones every set is built from; false when they are incomplete.
    [[nodiscard]] bool load(Modules modules)
    {
        _modules = std::move(modules);
        _sets.clear();
        return _modules.complete();
    }

    /// The set for passes of @p formats, from @p build(modules, formats) the first time; null when it is incomplete.
    template <typename Build> [[nodiscard]] const Set *find(const Formats &formats, Build &&build)
    {
        const Set *made = _sets.find(formats);
        if (!made)
            made = &_sets.add(formats, std::forward<Build>(build)(_modules, formats));
        return made->complete() ? made : nullptr;
    }

    /// Every set again from @p modules; on any failure the running ones stay. The GPU must be done with those.
    template <typename Build> [[nodiscard]] bool reload(Modules modules, Build &&build)
    {
        if (!modules.complete())
            return false;
        PerPass<Formats, Set> sets;
        for (const auto &[formats, running] : _sets.entries())
            if (!sets.add(formats, build(modules, formats)).complete())
                return false;
        _modules = std::move(modules);
        _sets = std::move(sets);
        return true;
    }

  private:
    Modules _modules;
    PerPass<Formats, Set> _sets;
};

} // namespace gpu
} // namespace aura3d

#endif // AURA_GPU_TYPES_H
