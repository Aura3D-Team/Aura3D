#ifndef WGPUPIPELINES_H
#define WGPUPIPELINES_H

#pragma once

#include <string>

#include "aura/Renderer/Gpu/GpuTypes.h"
#include "aura/Renderer/WebGPU/WgpuAura/WgpuDevice/WgpuDevice.h"

namespace aura3d
{
namespace webgpu
{

/// One render pipeline but for the pass it draws in.
struct PipelineRecipe
{
    std::string label;
    WGPUPipelineLayout layout = nullptr;
    WGPUShaderModule vertex = nullptr;
    WGPUShaderModule fragment = nullptr;
    std::string vertexEntry = "vs_main";
    std::string fragmentEntry = "fs_main";
    gpu::DrawState draw;
};

/// @p recipe for passes of @p formats; an empty Ref, logged, when the device rejects it.
/// https://www.w3.org/TR/webgpu/#render-pipeline
[[nodiscard]] Ref<WGPURenderPipeline> createRenderPipeline(WgpuDevice &device, const PipelineRecipe &recipe,
                                                           const PassFormats &formats);

/**
 * @class WgpuPipelines
 * @brief The engine's own pipelines, the lit scene, the batch and its quads, for every kind of pass drawn so far.
 */
class WgpuPipelines
{
  public:
    //! The groups of engine/shaders: frame.wgsl, bind_groups.wgsl, scene.wgsl and batch_webgpu.wgsl.
    struct Layouts
    {
        Ref<WGPUBindGroupLayout> frame;     //!< Group 0 of the scene: camera and lighting, at dynamic offsets.
        Ref<WGPUBindGroupLayout> material;  //!< Group 1: factors, maps and their samplers.
        Ref<WGPUBindGroupLayout> instances; //!< Group 2: the matrices instance_index reads.
        Ref<WGPUBindGroupLayout> batch;     //!< Group 0 of a batch: its transform, at a dynamic offset.
        Ref<WGPUBindGroupLayout> texture;   //!< Group 1 of a batch.
    };

    struct Set
    {
        Ref<WGPURenderPipeline> scene;
        Ref<WGPURenderPipeline> batch;
        Ref<WGPURenderPipeline> quad; //!< The batch shader's vs_quad: drawQuads().

        [[nodiscard]] bool complete() const noexcept
        {
            return scene && batch && quad;
        }
    };

    //! @throws AuraException when the built-in shaders do not compile on this device.
    explicit WgpuPipelines(WgpuDevice &device);

    /// The pipelines for passes of @p formats, built the first time one is opened; null when the device rejects them.
    [[nodiscard]] const Set *find(const PassFormats &formats);
    /// Every pipeline again from @p shaders; on failure the running ones stay.
    [[nodiscard]] bool reload(const gpu::EngineShaders &shaders);

    [[nodiscard]] const Layouts &layouts() const noexcept
    {
        return _layouts;
    }

  private:
    struct Modules
    {
        Ref<WGPUShaderModule> scene;
        Ref<WGPUShaderModule> batch; //!< Also holds vs_quad.

        [[nodiscard]] bool complete() const noexcept
        {
            return scene && batch;
        }
    };

    [[nodiscard]] Modules _compile(const gpu::EngineShaders &shaders) const;
    [[nodiscard]] Set _build(const Modules &modules, const PassFormats &formats) const;

    WgpuDevice &_device;
    Layouts _layouts;
    Ref<WGPUPipelineLayout> _sceneLayout;
    Ref<WGPUPipelineLayout> _batchLayout;
    gpu::EnginePipelines<PassFormats, Modules, Set> _engine;
};

} // namespace webgpu
} // namespace aura3d

#endif // WGPUPIPELINES_H
