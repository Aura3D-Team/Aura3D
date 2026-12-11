#include "aura/Renderer/WebGPU/WebGpuRenderer.h"

#include <algorithm>
#include <array>
#include <cstring>

#include "aura/Core/Profiling/FrameProfiler.h"
#include "aura/aura.h"

/**
 * @file WebGpuPipeline.cpp
 * @brief Pipelines of your own. The groups a shader declares, which PipelineDesc documents for its callers:
 *
 *   - group 0: texN at binding 2N, its sampler samN at 2N + 1;
 *   - group 1: BufferN, a uniform buffer, at binding N;
 *   - group 2: the Constants, a uniform buffer, at binding 0. WebGPU has no push constants.
 *
 * Grouped by how often they change, least first, as a change of group 0 can cost rebinding the later ones:
 * https://toji.dev/webgpu-best-practices/bind-groups.html
 */

namespace aura3d
{
namespace webgpu
{

namespace
{

constexpr WGPUShaderStage kStages = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
//! Plenty for what changes with every draw; past it the data belongs in a buffer, which is uploaded once.
constexpr u32 kConstantBytes = 4096;

} // namespace

PipelineLimits WebGpuRenderer::pipelineLimits() const noexcept
{
    if (!_isInitialized)
        return {};
    const WGPULimits &limits = _device->limits();
    return {.textures = std::min({limits.maxSampledTexturesPerShaderStage, limits.maxSamplersPerShaderStage,
                                  limits.maxBindingsPerBindGroup / 2, 32u}),
            .buffers = limits.maxUniformBuffersPerShaderStage - 1, //!< One is the Constants.
            .constantBytes = kConstantBytes,
            .bufferBytes = static_cast<usize>(limits.maxUniformBufferBindingSize)};
}

PipelineHandle WebGpuRenderer::createPipeline(const PipelineDesc &desc)
{
    if (!_isInitialized)
    {
        INK_ERROR << "WebGpuRenderer: createPipeline needs an initialised renderer";
        return {};
    }
    if (desc.vertexWgsl.empty() || desc.fragmentWgsl.empty())
    {
        INK_ERROR << "WebGpuRenderer: createPipeline needs PipelineDesc::vertexWgsl and fragmentWgsl";
        return {};
    }
    const PipelineLimits limits = pipelineLimits();
    if (desc.textures > limits.textures || desc.buffers > limits.buffers || desc.constantBytes > limits.constantBytes ||
        desc.constantBytes % 16 != 0)
    {
        INK_ERROR << "WebGpuRenderer: this device lets a pipeline read " << limits.textures << " textures, "
                  << limits.buffers << " uniform buffers and " << limits.constantBytes
                  << " bytes of constants (a multiple of 16)";
        return {};
    }

    CustomPipeline pipeline;
    pipeline.textures = desc.textures;
    pipeline.depthTextures = desc.depthTextures;
    pipeline.buffers = desc.buffers;
    pipeline.constantBytes = desc.constantBytes;
    pipeline.vertex = _device->createShader("pipeline vertex shader", desc.vertexWgsl);
    pipeline.fragment = _device->createShader("pipeline fragment shader", desc.fragmentWgsl);
    if (!pipeline.vertex || !pipeline.fragment)
        return {};

    std::vector<WGPUBindGroupLayoutEntry> textures;
    for (u32 i = 0; i < desc.textures; ++i)
    {
        const bool depth = (desc.depthTextures >> i & 1u) != 0;
        textures.push_back(textureEntry(i * 2, kStages, depth));
        textures.push_back(samplerEntry(i * 2 + 1, kStages, depth));
    }
    std::vector<WGPUBindGroupLayoutEntry> buffers;
    buffers.reserve(desc.buffers);
    for (u32 i = 0; i < desc.buffers; ++i)
        buffers.push_back(uniformEntry(i, kStages, 0, false));
    pipeline.textureLayout = createBindGroupLayout(*_device, textures);
    pipeline.bufferLayout = createBindGroupLayout(*_device, buffers);
    pipeline.layout = createPipelineLayout(
        *_device, std::array{pipeline.textureLayout.get(), pipeline.bufferLayout.get(), _constantLayout.get()});

    pipeline.recipe = {.label = "pipeline",
                       .layout = pipeline.layout.get(),
                       .vertex = pipeline.vertex.get(),
                       .fragment = pipeline.fragment.get(),
                       .vertexEntry = desc.wgslVertexEntry,
                       .fragmentEntry = desc.wgslFragmentEntry,
                       .input = desc.input == VertexInput::Mesh ? VertexLayout::Mesh : VertexLayout::None,
                       .state = desc.state};
    //! For every kind of pass there is, now, so that no draw waits for a compile and a rejection is known here.
    if (!_variant(pipeline, _windowFormats))
        return {};
    for (const RenderTarget &target : _renderTargets)
        if (!_variant(pipeline, target.formats))
            return {};
    _customPipelines.push_back(std::move(pipeline));
    return PipelineHandle{static_cast<u32>(_customPipelines.size())};
}

WGPURenderPipeline WebGpuRenderer::_variant(CustomPipeline &pipeline, const PassFormats &formats)
{
    for (const auto &[made, variant] : pipeline.variants)
        if (made == formats)
            return variant.get();
    //! A rejected one is kept too, empty, so it is reported once.
    return pipeline.variants.emplace_back(formats, createRenderPipeline(*_device, pipeline.recipe, formats))
        .second.get();
}

WGPUBindGroup WebGpuRenderer::_customTextures(CustomPipeline &pipeline, std::span<const TextureHandle> textures)
{
    _groupKey.clear();
    for (u32 i = 0; i < pipeline.textures; ++i)
        _groupKey.push_back(i < textures.size() && isValidHandle(textures[i]) ? textures[i].value() : 0);
    const auto [made, isNew] = pipeline.textureGroups.try_emplace(_groupKey);
    if (!isNew)
        return made->second.get();

    std::vector<WGPUBindGroupEntry> entries(usize{pipeline.textures} * 2, WGPU_BIND_GROUP_ENTRY_INIT);
    for (u32 i = 0; i < pipeline.textures; ++i)
    {
        const bool depth = (pipeline.depthTextures >> i & 1u) != 0;
        const TextureHandle handle = i < textures.size() ? textures[i] : TextureHandle{};
        const WgpuTextureStore::Entry *texture = _textures->find(handle);
        if (!texture || (texture->format == TextureFormat::Depth) != depth)
        {
            if (texture)
                INK_WARN << "WebGpuRenderer: tex" << i
                         << (depth ? " takes a depth map (PipelineDesc::depthTextures)"
                                   : " was given a depth map but is not in PipelineDesc::depthTextures");
            texture = _textures->find(depth ? _farDepthTexture : _whiteTexture);
        }
        WGPUBindGroupEntry *entry = &entries[usize{i} * 2];
        entry[0].binding = i * 2;
        entry[0].textureView = texture->view.get();
        entry[1].binding = i * 2 + 1;
        entry[1].sampler = texture->sampler;
    }
    made->second = _createBindGroup(pipeline.textureLayout.get(), entries);
    return made->second.get();
}

WGPUBindGroup WebGpuRenderer::_bufferGroup(GroupCache &cache, WGPUBindGroupLayout layout,
                                           std::span<const BufferHandle> buffers, u64 maxBytes)
{
    _groupKey.clear();
    for (const BufferHandle buffer : buffers)
        _groupKey.push_back(buffer.value());
    const auto [made, isNew] = cache.try_emplace(_groupKey);
    if (!isNew)
        return made->second.get();

    std::vector<WGPUBindGroupEntry> entries(buffers.size(), WGPU_BIND_GROUP_ENTRY_INIT);
    for (u32 i = 0; i < buffers.size(); ++i)
    {
        const Buffer &buffer = *_buffer(buffers[i]);
        entries[i].binding = i;
        entries[i].buffer = buffer.buffer.get();
        entries[i].size = std::min<u64>(alignUp(buffer.bytes, 4), maxBytes);
    }
    made->second = _createBindGroup(layout, entries);
    return made->second.get();
}

void WebGpuRenderer::drawPipeline(const PipelineDraw &draw)
{
    AURA_FRAME_SCOPE(FramePhase::RecordScene);
    if (_recordState != RecordState::InPass || !isValidHandle(draw.pipeline) ||
        draw.pipeline.value() > _customPipelines.size())
        return;
    CustomPipeline &pipeline = _customPipelines[draw.pipeline.value() - 1];
    if (draw.constants.size() > pipeline.constantBytes)
    {
        INK_ERROR << "WebGpuRenderer: drawPipeline given " << draw.constants.size()
                  << " bytes of constants; the pipeline has " << pipeline.constantBytes;
        return;
    }
    for (u32 i = 0; i < pipeline.buffers; ++i)
        if (i >= draw.buffers.size() || !_buffer(draw.buffers[i]))
        {
            INK_ERROR << "WebGpuRenderer: drawPipeline needs buffer " << i << " (createBuffer)";
            return;
        }

    const VertexBuffer *vertices = nullptr;
    const IndexBuffer *indices = nullptr;
    const bool mesh = pipeline.recipe.input == VertexLayout::Mesh;
    if (mesh)
    {
        const MeshRecord *record = getMesh(draw.mesh);
        vertices = record ? _vertexBuffer(record->vertexBuffer) : nullptr;
        indices = record ? _indexBuffer(record->indexBuffer) : nullptr;
        if (!vertices || !indices)
            return;
    }
    const WGPURenderPipeline variant = _variant(pipeline, _passFormats);
    if (!variant)
        return;
    //! The group exists even for a pipeline without constants: 16 bytes nobody reads.
    const u32 constantBytes = std::max(pipeline.constantBytes, 16u);
    const WgpuFrameArena::Slice constants =
        _arena->allocate(constantBytes, _device->limits().minUniformBufferOffsetAlignment);
    if (!constants)
        return;
    std::ranges::fill(constants.bytes, std::byte{0});
    std::ranges::copy(draw.constants, constants.bytes.begin());

    _pass.setPipeline(variant);
    _pass.setGroup(0, _customTextures(pipeline, draw.textures));
    _pass.setGroup(1,
                   _bufferGroup(pipeline.bufferGroups, pipeline.bufferLayout.get(),
                                draw.buffers.first(pipeline.buffers), _device->limits().maxUniformBufferBindingSize));
    _pass.setGroup(2, _blockGroup(*constants.block, _constantLayout.get(), constantBytes), {constants.offset});
    if (!mesh)
    {
        wgpuRenderPassEncoderDraw(_pass.get(), draw.vertexCount, draw.instanceCount, 0, 0);
        return;
    }
    _pass.setVertices(vertices->buffer.get());
    _pass.setIndices(indices->buffer.get(), indices->format);
    wgpuRenderPassEncoderDrawIndexed(_pass.get(), indices->count, draw.instanceCount, 0, 0, 0);
}

} // namespace webgpu
} // namespace aura3d
