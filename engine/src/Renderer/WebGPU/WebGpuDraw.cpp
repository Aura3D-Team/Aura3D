#include "aura/Renderer/WebGPU/WebGpuBackend.h"

#include <algorithm>
#include <array>

#include "aura/Renderer/WebGPU/WgpuAura/WgpuBindings/WgpuBindings.h"
#include "aura/aura.h"

/**
 * @file WebGpuDraw.cpp
 * @brief Bind groups, and the draws that set them.
 *
 * Grouped by how often they change, least first, as a change of group 0 can cost rebinding the later ones:
 * https://toji.dev/webgpu-best-practices/bind-groups.html
 */

namespace aura3d
{
namespace webgpu
{

WGPUBindGroup WebGpuBackend::_blockGroup(gpu::ArenaBlock &arenaBlock, BlockUse use) const
{
    auto &block = static_cast<Block &>(arenaBlock);
    Ref<WGPUBindGroup> &group = block.groups[static_cast<usize>(use)];
    if (group)
        return group.get();
    WGPUBuffer buffer = block.buffer.get();
    const WgpuPipelines::Layouts &layouts = _pipelines->layouts();
    const auto create = [&](WGPUBindGroupLayout layout, std::span<const WGPUBindGroupEntry> entries)
    {
        group = createBindGroup(*_device, layout, entries);
    };
    switch (use)
    {
    case BlockUse::Frame:
        create(layouts.frame.get(), std::array{boundBuffer(0, buffer, sizeof(gpu::CameraUniforms)),
                                               boundBuffer(1, buffer, sizeof(gfx::LightingUBO))});
        break;
    case BlockUse::Instances:
        create(layouts.instances.get(), std::array{boundBuffer(0, buffer)});
        break;
    case BlockUse::BatchTransform:
        create(layouts.batch.get(), std::array{boundBuffer(0, buffer, sizeof(glm::mat4))});
        break;
    case BlockUse::Constants:
        create(_constantLayout.get(), std::array{boundBuffer(0, buffer, gpu::kConstantWindow)});
        break;
    case BlockUse::KernelConstants:
        create(_kernelConstantLayout.get(), std::array{boundBuffer(0, buffer, kComputeConstantBytes)});
        break;
    case BlockUse::Count:
        break;
    }
    return group.get();
}

WGPUBindGroup WebGpuBackend::_materialGroup(u32 index, TextureHandle albedo)
{
    //! Neighbouring draws mostly share a surface (drawMeshes() asks for them sorted): the last is kept to skip the
    //! lookup.
    const u64 key = (u64{index} << 32U) | albedo.value();
    if (_lastMaterial.group && _lastMaterial.key == key)
        return _lastMaterial.group;
    Ref<WGPUBindGroup> &group = _materialGroups[key];
    _lastMaterial = {key, nullptr};
    if (group)
        return _lastMaterial.group = group.get();
    const Material &material = _materials[index];
    std::array<WGPUBindGroupEntry, 9> entries{boundBuffer(0, material.uniforms.get())};
    const std::array maps{albedo, material.maps[0], material.maps[1], material.maps[2]};
    for (u32 i = 0; i < maps.size(); ++i)
    {
        const WgpuTextureStore::Entry &texture = (*_textures)[maps[i]];
        entries[1 + i * 2] = boundTexture(1 + i * 2, texture.view.get());
        entries[2 + i * 2] = boundSampler(2 + i * 2, texture.sampler);
    }
    group = createBindGroup(*_device, _pipelines->layouts().material.get(), entries);
    return _lastMaterial.group = group.get();
}

WGPUBindGroup WebGpuBackend::_textureGroup(TextureHandle handle)
{
    Ref<WGPUBindGroup> &group = _textureGroups[handle.value()];
    if (!group)
    {
        const WgpuTextureStore::Entry &texture = (*_textures)[handle];
        group = createBindGroup(*_device, _pipelines->layouts().texture.get(),
                                std::array{boundTexture(0, texture.view.get()), boundSampler(1, texture.sampler)});
    }
    return group.get();
}

WGPUBindGroup WebGpuBackend::_bufferGroup(Groups &cache, WGPUBindGroupLayout layout,
                                          std::span<const BufferHandle> buffers, u64 maxBytes)
{
    std::vector<u32> &key = cache.key();
    for (const BufferHandle buffer : buffers)
        key.push_back(buffer.value());
    return cache
        .find(
            [&]
            {
                std::vector<WGPUBindGroupEntry> entries;
                for (u32 i = 0; i < buffers.size(); ++i)
                {
                    const Buffer &buffer = _buffers[buffers[i]];
                    entries.push_back(
                        boundBuffer(i, buffer.buffer.get(), std::min<u64>(alignUp(buffer.bytes, 4), maxBytes)));
                }
                return createBindGroup(*_device, layout, entries);
            })
        .get();
}

WGPUBindGroup WebGpuBackend::_customTextures(Pipeline &pipeline, std::span<const TextureHandle> textures)
{
    std::vector<u32> &key = pipeline.textureGroups.key();
    for (const TextureHandle texture : textures)
        key.push_back(texture.value());
    return pipeline.textureGroups
        .find(
            [&]
            {
                std::vector<WGPUBindGroupEntry> entries;
                for (u32 i = 0; i < textures.size(); ++i)
                {
                    const WgpuTextureStore::Entry &texture = (*_textures)[textures[i]];
                    entries.push_back(boundTexture(i * 2, texture.view.get()));
                    entries.push_back(boundSampler(i * 2 + 1, texture.sampler));
                }
                return createBindGroup(*_device, pipeline.textureLayout.get(), entries);
            })
        .get();
}

bool WebGpuBackend::_bindScene(const gpu::FrameUniforms &frame)
{
    if (!_passPipelines)
        return false;
    _pass.setPipeline(_passPipelines->scene.get());
    _pass.setGroup(0, _blockGroup(*frame.block, BlockUse::Frame), {frame.camera, frame.lighting});
    return true;
}

void WebGpuBackend::_bindGeometry(const gpu::SceneDraw &draw)
{
    _pass.setGroup(1, _materialGroup(draw.material, draw.texture));
    _pass.setVertices(_vertexBuffers[draw.vertices].get());
    if (const IndexBuffer *indices = _indexBuffers.find(draw.indices))
        _pass.setIndices(indices->buffer.get(), indices->format);
}

void WebGpuBackend::drawScene(const gpu::FrameUniforms &frame, gpu::ArenaBlock &instances,
                              std::span<const gpu::SceneDraw> draws)
{
    if (!_bindScene(frame))
        return;
    _pass.setGroup(2, _blockGroup(instances, BlockUse::Instances));
    for (const gpu::SceneDraw &draw : draws)
    {
        _bindGeometry(draw);
        if (isValidHandle(draw.indices))
            wgpuRenderPassEncoderDrawIndexed(_pass.get(), draw.count, draw.instances, 0, 0, draw.firstInstance);
        else
            wgpuRenderPassEncoderDraw(_pass.get(), draw.count, draw.instances, 0, draw.firstInstance);
    }
}

void WebGpuBackend::drawSceneIndirect(const gpu::FrameUniforms &frame, BufferHandle instances,
                                      const gpu::SceneDraw &draw, BufferHandle arguments, usize offset)
{
    if (!_bindScene(frame))
        return;
    Buffer &buffer = _buffers[instances];
    if (!buffer.instances)
        buffer.instances = createBindGroup(*_device, _pipelines->layouts().instances.get(),
                                           std::array{boundBuffer(0, buffer.buffer.get())});
    _pass.setGroup(2, buffer.instances.get());
    _bindGeometry(draw);
    wgpuRenderPassEncoderDrawIndexedIndirect(_pass.get(), _buffers[arguments].buffer.get(), offset);
}

// Batches and quads

bool WebGpuBackend::_bindBatch(WGPURenderPipeline pipeline, const glm::mat4 &transform, TextureHandle texture,
                               const gpu::ArenaBlock &vertices)
{
    if (!pipeline)
        return false;
    if (!_batchTransform.slice || _batchTransform.value != transform)
    {
        _batchTransform.slice = _arena->store(std::as_bytes(std::span{&transform, 1}), _limits.uniformAlignment);
        _batchTransform.value = transform;
        if (!_batchTransform.slice)
            return false;
    }
    const gpu::Slice &uniform = _batchTransform.slice;
    _pass.setPipeline(pipeline);
    _pass.setGroup(0, _blockGroup(*uniform.block, BlockUse::BatchTransform), {uniform.offset});
    _pass.setGroup(1, _textureGroup(texture));
    //! Bound once per block: each draw addresses its own slice by element, not by a binding of its own.
    _pass.setVertices(static_cast<const Block &>(vertices).buffer.get());
    return true;
}

void WebGpuBackend::drawBatch(const gpu::BatchDraw &draw)
{
    if (!_passPipelines ||
        !_bindBatch(_passPipelines->batch.get(), draw.transform, draw.texture, *draw.vertices.block))
        return;
    _pass.setIndices(static_cast<const Block *>(draw.indices.block)->buffer.get(), WGPUIndexFormat_Uint32);
    wgpuRenderPassEncoderDrawIndexed(_pass.get(), draw.count, 1, draw.indices.offset / static_cast<u32>(sizeof(u32)),
                                     static_cast<i32>(draw.vertices.offset / sizeof(gfx::BatchVertex)), 0);
}

void WebGpuBackend::drawQuads(const gpu::QuadDraw &draw)
{
    if (!_passPipelines || !_bindBatch(_passPipelines->quad.get(), draw.transform, draw.texture, *draw.quads.block))
        return;
    //! firstInstance addresses the slice inside the block bound at 0:
    //! https://www.w3.org/TR/webgpu/#dom-gpurendercommandsmixin-draw
    wgpuRenderPassEncoderDraw(_pass.get(), gpu::kQuadVertices, draw.count, 0,
                              draw.quads.offset / static_cast<u32>(sizeof(gfx::Quad)));
}

// Everything else

void WebGpuBackend::drawPipeline(const gpu::PipelineCall &call)
{
    Pipeline &pipeline = _customPipelines[call.pipeline];
    const WGPURenderPipeline variant = _variant(pipeline, _passFormats);
    if (!variant)
        return;
    _pass.setPipeline(variant);
    _pass.setGroup(0, _customTextures(pipeline, call.textures));
    _pass.setGroup(1, _bufferGroup(pipeline.bufferGroups, pipeline.bufferLayout.get(), call.buffers,
                                   _limits.pipeline.bufferBytes));
    _pass.setGroup(2, _blockGroup(*call.constants.block, BlockUse::Constants), {call.constants.offset});
    const IndexBuffer *indices = _indexBuffers.find(call.indices);
    if (!indices)
    {
        wgpuRenderPassEncoderDraw(_pass.get(), call.count, call.instances, 0, 0);
        return;
    }
    _pass.setVertices(_vertexBuffers[call.vertices].get());
    _pass.setIndices(indices->buffer.get(), indices->format);
    wgpuRenderPassEncoderDrawIndexed(_pass.get(), call.count, call.instances, 0, 0, 0);
}

void WebGpuBackend::dispatch(const gpu::KernelCall &call)
{
    Kernel &kernel = _kernels[call.kernel];
    //! Within a pass every dispatch already sees what the one before it wrote; a pass each keeps timestamps simple.
    //! https://www.w3.org/TR/webgpu/#programming-model-synchronization
    WGPUComputePassDescriptor descriptor = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
    descriptor.timestampWrites = _passTimestamps();
    const Ref pass{wgpuCommandEncoderBeginComputePass(_encoder.get(), &descriptor)};
    wgpuComputePassEncoderSetPipeline(pass.get(), kernel.pipeline.get());
    wgpuComputePassEncoderSetBindGroup(pass.get(), 0,
                                       _bufferGroup(kernel.groups, kernel.bufferLayout.get(), call.buffers,
                                                    _device->limits().maxStorageBufferBindingSize),
                                       0, nullptr);
    wgpuComputePassEncoderSetBindGroup(pass.get(), 1, _blockGroup(*call.constants.block, BlockUse::KernelConstants), 1,
                                       &call.constants.offset);
    wgpuComputePassEncoderDispatchWorkgroups(pass.get(), call.groups.x, call.groups.y, call.groups.z);
    wgpuComputePassEncoderEnd(pass.get());
}

} // namespace webgpu
} // namespace aura3d
