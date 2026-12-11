#include "aura/Renderer/WebGPU/WgpuAura/WgpuPipelines/WgpuPipelines.h"

#include <algorithm>
#include <array>
#include <cstddef>

#include "aura/Core/AuraCore.h"
#include "aura/Core/AuraException/AuraException.h"
#include "aura/Core/Files.h"
#include "aura/Renderer/WebGPU/WgpuAura/EmbeddedWgsl.h"

namespace aura3d
{
namespace webgpu
{

namespace
{

[[nodiscard]] constexpr WGPUVertexAttribute attribute(u32 location, WGPUVertexFormat format, usize offset) noexcept
{
    return {nullptr, format, offset, location};
}

constexpr std::array kMeshAttributes{
    attribute(0, WGPUVertexFormat_Float32x3, offsetof(gfx::Vertex3D, pos)),
    attribute(1, WGPUVertexFormat_Float32x2, offsetof(gfx::Vertex3D, texCoord)),
    attribute(2, WGPUVertexFormat_Float32x4, offsetof(gfx::Vertex3D, color)),
    attribute(3, WGPUVertexFormat_Float32x3, offsetof(gfx::Vertex3D, normal)),
};
constexpr std::array kBatchAttributes{
    attribute(0, WGPUVertexFormat_Float32x3, offsetof(gfx::BatchVertex, pos)),
    attribute(1, WGPUVertexFormat_Float32x2, offsetof(gfx::BatchVertex, texCoord)),
    attribute(2, WGPUVertexFormat_Float32x4, offsetof(gfx::BatchVertex, color)),
};

} // namespace

Ref<WGPURenderPipeline> createRenderPipeline(WgpuDevice &device, const PipelineRecipe &recipe,
                                             const PassFormats &formats)
{
    const auto has = [&](PipelineState flag)
    {
        return INK_FLAG_CHECK(recipe.state, flag);
    };

    WGPURenderPipelineDescriptor descriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    descriptor.label = text(recipe.label);
    descriptor.layout = recipe.layout;
    descriptor.vertex.module = recipe.vertex;
    descriptor.vertex.entryPoint = text(recipe.vertexEntry);
    WGPUVertexBufferLayout buffer = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
    buffer.stepMode = WGPUVertexStepMode_Vertex;
    if (recipe.input == VertexLayout::Mesh)
    {
        buffer.arrayStride = sizeof(gfx::Vertex3D);
        buffer.attributes = kMeshAttributes.data();
        buffer.attributeCount = kMeshAttributes.size();
    }
    else if (recipe.input == VertexLayout::Batch)
    {
        buffer.arrayStride = sizeof(gfx::BatchVertex);
        buffer.attributes = kBatchAttributes.data();
        buffer.attributeCount = kBatchAttributes.size();
    }
    if (recipe.input != VertexLayout::None)
    {
        descriptor.vertex.buffers = &buffer;
        descriptor.vertex.bufferCount = 1;
    }

    descriptor.primitive.topology = WGPUPrimitiveTopology_TriangleList;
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
    depth.depthCompare = tested ? recipe.depthCompare : WGPUCompareFunction_Always;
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

WGPUBindGroupLayoutEntry uniformEntry(u32 binding, WGPUShaderStage stages, u64 bytes, bool dynamicOffset)
{
    WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    entry.binding = binding;
    entry.visibility = stages;
    entry.buffer.type = WGPUBufferBindingType_Uniform;
    entry.buffer.hasDynamicOffset = dynamicOffset;
    entry.buffer.minBindingSize = bytes;
    return entry;
}

WGPUBindGroupLayoutEntry storageEntry(u32 binding, WGPUShaderStage stages, WGPUBufferBindingType type)
{
    WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    entry.binding = binding;
    entry.visibility = stages;
    entry.buffer.type = type;
    return entry;
}

WGPUBindGroupLayoutEntry textureEntry(u32 binding, WGPUShaderStage stages, bool depth)
{
    WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    entry.binding = binding;
    entry.visibility = stages;
    entry.texture.sampleType = depth ? WGPUTextureSampleType_Depth : WGPUTextureSampleType_Float;
    entry.texture.viewDimension = WGPUTextureViewDimension_2D;
    return entry;
}

WGPUBindGroupLayoutEntry samplerEntry(u32 binding, WGPUShaderStage stages, bool depth)
{
    WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    entry.binding = binding;
    entry.visibility = stages;
    entry.sampler.type = depth ? WGPUSamplerBindingType_NonFiltering : WGPUSamplerBindingType_Filtering;
    return entry;
}

Ref<WGPUBindGroupLayout> createBindGroupLayout(WgpuDevice &device, std::span<const WGPUBindGroupLayoutEntry> entries)
{
    WGPUBindGroupLayoutDescriptor descriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    descriptor.entries = entries.data();
    descriptor.entryCount = entries.size();
    return Ref{wgpuDeviceCreateBindGroupLayout(device.device(), &descriptor)};
}

Ref<WGPUPipelineLayout> createPipelineLayout(WgpuDevice &device, std::span<const WGPUBindGroupLayout> groups)
{
    WGPUPipelineLayoutDescriptor descriptor = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    descriptor.bindGroupLayouts = groups.data();
    descriptor.bindGroupLayoutCount = groups.size();
    return Ref{wgpuDeviceCreatePipelineLayout(device.device(), &descriptor)};
}

WgpuPipelines::WgpuPipelines(WgpuDevice &device) : _device(device)
{
    constexpr WGPUShaderStage kVertex = WGPUShaderStage_Vertex;
    constexpr WGPUShaderStage kFragment = WGPUShaderStage_Fragment;

    _layouts.frame = createBindGroupLayout(
        device, std::array{uniformEntry(0, kVertex | kFragment, sizeof(glm::mat4) + sizeof(glm::vec4), true),
                           uniformEntry(1, kFragment, sizeof(gfx::LightingUBO), true)});
    _layouts.instances =
        createBindGroupLayout(device, std::array{storageEntry(0, kVertex, WGPUBufferBindingType_ReadOnlyStorage)});
    _layouts.material = createBindGroupLayout(
        device, std::array{uniformEntry(0, kFragment, sizeof(gfx::MaterialUniforms), false), textureEntry(1, kFragment),
                           samplerEntry(2, kFragment), textureEntry(3, kFragment), samplerEntry(4, kFragment),
                           textureEntry(5, kFragment), samplerEntry(6, kFragment), textureEntry(7, kFragment),
                           samplerEntry(8, kFragment)});
    _layouts.batch = createBindGroupLayout(device, std::array{uniformEntry(0, kVertex, sizeof(glm::mat4), true)});
    _layouts.texture =
        createBindGroupLayout(device, std::array{textureEntry(0, kFragment), samplerEntry(1, kFragment)});

    _sceneLayout = createPipelineLayout(
        device, std::array{_layouts.frame.get(), _layouts.instances.get(), _layouts.material.get()});
    _batchLayout = createPipelineLayout(device, std::array{_layouts.batch.get(), _layouts.texture.get()});

    _shaders = _compile(wgpu_pbr_wgsl, wgpu_shader3d_wgsl, wgpu_batch_wgsl);
    if (!_shaders.scene || !_shaders.batch)
        throw AuraException("WebGPU: the built-in shaders do not compile on this device");
}

WgpuPipelines::Shaders WgpuPipelines::_compile(std::string_view pbr, std::string_view scene,
                                               std::string_view batch) const
{
    return {_device.createShader("wgpu_shader3d.wgsl", std::string{pbr}.append(scene)),
            _device.createShader("wgpu_batch.wgsl", batch)};
}

WgpuPipelines::Set WgpuPipelines::_build(const Shaders &shaders, const PassFormats &formats) const
{
    //! A depth-only pass has nothing for a fragment shader to write.
    const bool coloured = formats.colour != WGPUTextureFormat_Undefined;
    PipelineRecipe scene;
    scene.label = "Aura3D scene";
    scene.layout = _sceneLayout.get();
    scene.vertex = shaders.scene.get();
    scene.fragment = coloured ? shaders.scene.get() : nullptr;
    scene.state = PipelineState::DepthTest | PipelineState::DepthWrite | PipelineState::CullBackFaces;

    PipelineRecipe batch;
    batch.label = "Aura3D batch";
    batch.layout = _batchLayout.get();
    batch.vertex = shaders.batch.get();
    batch.fragment = coloured ? shaders.batch.get() : nullptr;
    batch.input = VertexLayout::Batch;
    batch.state = PipelineState::DepthTest | PipelineState::AlphaBlend;
    batch.depthCompare = WGPUCompareFunction_LessEqual;
    return {createRenderPipeline(_device, scene, formats), createRenderPipeline(_device, batch, formats)};
}

const WgpuPipelines::Set *WgpuPipelines::find(const PassFormats &formats)
{
    auto made = std::ranges::find(_sets, formats, &std::pair<PassFormats, Set>::first);
    if (made == _sets.end())
    {
        _sets.emplace_back(formats, _build(_shaders, formats));
        made = std::prev(_sets.end());
    }
    return made->second.scene && made->second.batch ? &made->second : nullptr;
}

bool WgpuPipelines::reload(const std::filesystem::path &directory)
{
    const auto read = [&](const char *name)
    {
        const std::filesystem::path path = directory / name;
        const auto bytes = readFileBytes(path);
        if (!bytes)
            INK_ERROR << "WebGPU: cannot read " << path.string();
        return bytes ? std::string(reinterpret_cast<const char *>(bytes->data()), bytes->size()) : std::string{};
    };
    const std::string pbr = read("wgpu_pbr.wgsl"), scene = read("wgpu_shader3d.wgsl"), batch = read("wgpu_batch.wgsl");
    if (pbr.empty() || scene.empty() || batch.empty())
        return false;

    //! Everything is built before anything running is replaced.
    Shaders shaders = _compile(pbr, scene, batch);
    if (!shaders.scene || !shaders.batch)
        return false;
    std::deque<std::pair<PassFormats, Set>> sets;
    for (const auto &[formats, running] : _sets)
    {
        Set &built = sets.emplace_back(formats, _build(shaders, formats)).second;
        if (!built.scene || !built.batch)
            return false;
    }
    _shaders = std::move(shaders);
    _sets = std::move(sets);
    return true;
}

} // namespace webgpu
} // namespace aura3d
