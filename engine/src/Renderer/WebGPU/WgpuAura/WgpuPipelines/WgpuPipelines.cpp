#include "aura/Renderer/WebGPU/WgpuAura/WgpuPipelines/WgpuPipelines.h"

#include <array>

#include "aura/Core/AuraException/AuraException.h"
#include "aura/Renderer/WebGPU/WgpuAura/WebGpuShaders.h"
#include "aura/Renderer/WebGPU/WgpuAura/WgpuBindings/WgpuBindings.h"

namespace aura3d
{
namespace webgpu
{

namespace
{

[[nodiscard]] WGPUVertexFormat vertexFormat(gpu::VertexFormat format) noexcept
{
    //! In gpu::VertexFormat's order. https://www.w3.org/TR/webgpu/#enumdef-gpuvertexformat
    constexpr std::array kFormats{WGPUVertexFormat_Float32,   WGPUVertexFormat_Float32x2, WGPUVertexFormat_Float32x3,
                                  WGPUVertexFormat_Float32x4, WGPUVertexFormat_Float16x2, WGPUVertexFormat_Unorm8x4,
                                  WGPUVertexFormat_Uint16x4};
    return kFormats[static_cast<usize>(format)];
}

} // namespace

Ref<WGPURenderPipeline> createRenderPipeline(WgpuDevice &device, const PipelineRecipe &recipe,
                                             const PassFormats &formats)
{
    const auto has = [&](PipelineState flag)
    {
        return INK_FLAG_CHECK(recipe.draw.state, flag);
    };

    WGPURenderPipelineDescriptor descriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    descriptor.label = text(recipe.label);
    descriptor.layout = recipe.layout;
    descriptor.vertex.module = recipe.vertex;
    descriptor.vertex.entryPoint = text(recipe.vertexEntry);
    std::vector<WGPUVertexAttribute> attributes;
    for (const gpu::VertexAttribute &attribute : gpu::attributesOf(recipe.draw.input))
        attributes.push_back({nullptr, vertexFormat(attribute.format), attribute.offset, attribute.location});
    WGPUVertexBufferLayout buffer = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
    //! https://www.w3.org/TR/webgpu/#enumdef-gpuvertexstepmode
    buffer.stepMode = gpu::perInstance(recipe.draw.input) ? WGPUVertexStepMode_Instance : WGPUVertexStepMode_Vertex;
    buffer.arrayStride = gpu::strideOf(recipe.draw.input);
    buffer.attributes = attributes.data();
    buffer.attributeCount = attributes.size();
    if (!attributes.empty())
    {
        descriptor.vertex.buffers = &buffer;
        descriptor.vertex.bufferCount = 1;
    }

    //! A strip that is not indexed leaves stripIndexFormat undefined:
    //! https://www.w3.org/TR/webgpu/#dom-gpuprimitivestate-stripindexformat
    descriptor.primitive.topology =
        recipe.draw.strip ? WGPUPrimitiveTopology_TriangleStrip : WGPUPrimitiveTopology_TriangleList;
    descriptor.primitive.frontFace = WGPUFrontFace_CCW;
    descriptor.primitive.cullMode = has(PipelineState::CullBackFaces) ? WGPUCullMode_Back : WGPUCullMode_None;

    //! Straight alpha over what is there. The alpha channel itself is composited "over" too, so a transparent window
    //! or a target drawn over something else keeps its coverage.
    WGPUBlendState blend{};
    blend.color = {WGPUBlendOperation_Add, WGPUBlendFactor_SrcAlpha, WGPUBlendFactor_OneMinusSrcAlpha};
    blend.alpha = {WGPUBlendOperation_Add, WGPUBlendFactor_One, WGPUBlendFactor_OneMinusSrcAlpha};
    WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
    target.format = formats.colour;
    if (has(PipelineState::AlphaBlend))
        target.blend = &blend;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = recipe.fragment;
    fragment.entryPoint = text(recipe.fragmentEntry);
    fragment.targets = &target;
    fragment.targetCount = formats.colour == WGPUTextureFormat_Undefined ? 0 : 1;
    if (recipe.fragment)
        descriptor.fragment = &fragment;

    //! A pass with a depth buffer needs its format declared even by a pipeline that ignores it.
    WGPUDepthStencilState depth = WGPU_DEPTH_STENCIL_STATE_INIT;
    depth.format = kDepthFormat;
    const bool tested = has(PipelineState::DepthTest);
    depth.depthCompare = !tested                          ? WGPUCompareFunction_Always
                         : recipe.draw.passesAtEqualDepth ? WGPUCompareFunction_LessEqual
                                                          : WGPUCompareFunction_Less;
    depth.depthWriteEnabled = tested && has(PipelineState::DepthWrite) ? WGPUOptionalBool_True : WGPUOptionalBool_False;
    if (formats.depth)
        descriptor.depthStencil = &depth;

    descriptor.multisample.count = formats.samples;

    Ref<WGPURenderPipeline> pipeline;
    const bool accepted = device.accepted(recipe.label,
                                          [&]
                                          {
                                              pipeline =
                                                  Ref{wgpuDeviceCreateRenderPipeline(device.device(), &descriptor)};
                                          });
    if (!accepted)
        pipeline.reset();
    return pipeline;
}

WgpuPipelines::WgpuPipelines(WgpuDevice &device) : _device(device)
{
    constexpr WGPUShaderStage kVertex = WGPUShaderStage_Vertex;
    constexpr WGPUShaderStage kFragment = WGPUShaderStage_Fragment;

    _layouts.frame =
        createBindGroupLayout(device, std::array{uniformEntry(0, kVertex | kFragment, sizeof(gpu::CameraUniforms), true),
                                                 uniformEntry(1, kFragment, sizeof(gfx::LightingUBO), true)});
    _layouts.material = createBindGroupLayout(
        device, std::array{uniformEntry(0, kFragment, sizeof(gfx::MaterialUniforms), false), textureEntry(1, kFragment),
                           samplerEntry(2, kFragment), textureEntry(3, kFragment), samplerEntry(4, kFragment),
                           textureEntry(5, kFragment), samplerEntry(6, kFragment), textureEntry(7, kFragment),
                           samplerEntry(8, kFragment)});
    _layouts.instances =
        createBindGroupLayout(device, std::array{storageEntry(0, kVertex, WGPUBufferBindingType_ReadOnlyStorage)});
    _layouts.batch = createBindGroupLayout(device, std::array{uniformEntry(0, kVertex, sizeof(glm::mat4), true)});
    _layouts.texture =
        createBindGroupLayout(device, std::array{textureEntry(0, kFragment), samplerEntry(1, kFragment)});

    _sceneLayout = createPipelineLayout(
        device, std::array{_layouts.frame.get(), _layouts.material.get(), _layouts.instances.get()});
    _batchLayout = createPipelineLayout(device, std::array{_layouts.batch.get(), _layouts.texture.get()});

    _shaders = _compile({scene_webgpu, batch_webgpu});
    if (!_shaders.scene || !_shaders.batch)
        throw AuraException("WebGPU: the built-in shaders do not compile on this device");
}

WgpuPipelines::Modules WgpuPipelines::_compile(const gpu::EngineShaders &shaders) const
{
    return {_device.createShader("scene_webgpu.wgsl", shaders.scene.wgsl),
            _device.createShader("batch_webgpu.wgsl", shaders.batch.wgsl)};
}

WgpuPipelines::Set WgpuPipelines::_build(const Modules &modules, const PassFormats &formats) const
{
    const auto build = [&](const char *label, WGPUPipelineLayout layout, WGPUShaderModule shader,
                           const gpu::DrawState &state, const char *vertexEntry = "vs_main")
    {
        PipelineRecipe recipe{.label = label,
                              .layout = layout,
                              .vertex = shader,
                              .fragment = shader,
                              .vertexEntry = vertexEntry,
                              .draw = state};
        //! A depth-only pass has nothing for a fragment shader to write.
        if (formats.colour == WGPUTextureFormat_Undefined)
            recipe.fragment = nullptr;
        return createRenderPipeline(_device, recipe, formats);
    };
    return {build("Aura3D scene", _sceneLayout.get(), modules.scene.get(), gpu::kSceneState),
            build("Aura3D batch", _batchLayout.get(), modules.batch.get(), gpu::kBatchState),
            build("Aura3D quads", _batchLayout.get(), modules.batch.get(), gpu::kQuadState, "vs_quad")};
}

const WgpuPipelines::Set *WgpuPipelines::find(const PassFormats &formats)
{
    const Set *made = _sets.find(formats);
    if (!made)
        made = &_sets.add(formats, _build(_shaders, formats));
    return made->complete() ? made : nullptr;
}

bool WgpuPipelines::reload(const gpu::EngineShaders &shaders)
{
    //! Everything is built before anything running is replaced.
    Modules modules = _compile(shaders);
    if (!modules.scene || !modules.batch)
        return false;
    gpu::PerPass<PassFormats, Set> sets;
    for (const auto &[formats, running] : _sets.entries())
        if (const Set &built = sets.add(formats, _build(modules, formats)); !built.complete())
            return false;
    _shaders = std::move(modules);
    _sets = std::move(sets);
    return true;
}

} // namespace webgpu
} // namespace aura3d
