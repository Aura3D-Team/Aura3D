#ifndef WGPUPIPELINES_H
#define WGPUPIPELINES_H

#pragma once

#include <deque>
#include <filesystem>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "aura/Renderer/PipelineState.h"
#include "aura/Renderer/WebGPU/WgpuAura/WgpuDevice/WgpuDevice.h"

namespace aura3d
{
namespace webgpu
{

/// The vertex buffer a pipeline reads, if any.
enum class VertexLayout : u8
{
    None,  //!< The shader builds its vertices from vertex_index.
    Mesh,  //!< gfx::Vertex3D: location 0 position, 1 uv, 2 colour, 3 normal.
    Batch, //!< gfx::BatchVertex: location 0 position, 1 uv, 2 colour.
};

/// One render pipeline but for the pass it draws in.
struct PipelineRecipe
{
    std::string label;
    WGPUPipelineLayout layout = nullptr;
    WGPUShaderModule vertex = nullptr;
    WGPUShaderModule fragment = nullptr;
    std::string vertexEntry = "vs_main";
    std::string fragmentEntry = "fs_main";
    VertexLayout input = VertexLayout::Mesh;
    PipelineState state = PipelineState::None;
    WGPUCompareFunction depthCompare = WGPUCompareFunction_Less;
};

/// @p recipe for passes of @p formats; an empty Ref, logged, when the device rejects it.
/// https://www.w3.org/TR/webgpu/#render-pipeline
[[nodiscard]] Ref<WGPURenderPipeline> createRenderPipeline(WgpuDevice &device, const PipelineRecipe &recipe,
                                                           const PassFormats &formats);

/// @name Bind group layout entries
/// @{
[[nodiscard]] WGPUBindGroupLayoutEntry uniformEntry(u32 binding, WGPUShaderStage stages, u64 bytes, bool dynamicOffset);
[[nodiscard]] WGPUBindGroupLayoutEntry storageEntry(u32 binding, WGPUShaderStage stages, WGPUBufferBindingType type);
[[nodiscard]] WGPUBindGroupLayoutEntry textureEntry(u32 binding, WGPUShaderStage stages, bool depth = false);
[[nodiscard]] WGPUBindGroupLayoutEntry samplerEntry(u32 binding, WGPUShaderStage stages, bool depth = false);
/// @}

[[nodiscard]] Ref<WGPUBindGroupLayout> createBindGroupLayout(WgpuDevice &device,
                                                             std::span<const WGPUBindGroupLayoutEntry> entries);
[[nodiscard]] Ref<WGPUPipelineLayout> createPipelineLayout(WgpuDevice &device,
                                                           std::span<const WGPUBindGroupLayout> groups);

/**
 * @class WgpuPipelines
 * @brief The engine's own two pipelines, the lit scene and the batch, for every kind of pass drawn so far.
 */
class WgpuPipelines
{
  public:
    //! Set and binding numbers of wgpu_shader3d.wgsl and wgpu_batch.wgsl.
    struct Layouts
    {
        Ref<WGPUBindGroupLayout> frame;     //!< Group 0 of the scene: camera and lighting, at dynamic offsets.
        Ref<WGPUBindGroupLayout> instances; //!< Group 1: the matrices instance_index reads.
        Ref<WGPUBindGroupLayout> material;  //!< Group 2: factors, maps and their samplers.
        Ref<WGPUBindGroupLayout> batch;     //!< Group 0 of a batch: its transform, at a dynamic offset.
        Ref<WGPUBindGroupLayout> texture;   //!< Group 1 of a batch.
    };

    struct Set
    {
        Ref<WGPURenderPipeline> scene;
        Ref<WGPURenderPipeline> batch;
    };

    //! @throws AuraException when the built-in shaders do not compile on this device.
    explicit WgpuPipelines(WgpuDevice &device);

    /// The pipelines for passes of @p formats, built the first time one is opened; null when the device rejects them.
    [[nodiscard]] const Set *find(const PassFormats &formats);
    /// Every pipeline again from the WGSL in @p directory; on failure the running ones stay.
    bool reload(const std::filesystem::path &directory);

    [[nodiscard]] const Layouts &layouts() const noexcept
    {
        return _layouts;
    }

  private:
    //! A compiled shader and the recipe that names it.
    struct Shaders
    {
        Ref<WGPUShaderModule> scene;
        Ref<WGPUShaderModule> batch;
    };

    [[nodiscard]] Shaders _compile(std::string_view pbr, std::string_view scene, std::string_view batch) const;
    [[nodiscard]] Set _build(const Shaders &shaders, const PassFormats &formats) const;

    WgpuDevice &_device;
    Layouts _layouts;
    Ref<WGPUPipelineLayout> _sceneLayout;
    Ref<WGPUPipelineLayout> _batchLayout;
    Shaders _shaders;
    std::deque<std::pair<PassFormats, Set>> _sets; //! A deque, so what find() returned stays where it is.
};

} // namespace webgpu
} // namespace aura3d

#endif // WGPUPIPELINES_H
