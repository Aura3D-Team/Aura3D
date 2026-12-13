#include "aura/Renderer/WebGPU/WebGpuBackend.h"

#include <algorithm>
#include <array>

#include "aura/Renderer/WebGPU/WgpuAura/WgpuBindings/WgpuBindings.h"
#include "aura/aura.h"

namespace aura3d
{
namespace webgpu
{

namespace
{

constexpr WGPUShaderStage kDrawStages = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;

} // namespace

// Memory

std::unique_ptr<gpu::ArenaBlock> WebGpuBackend::_createBlock(usize bytes) const
{
    auto block = std::make_unique<Block>();
    block->buffer = _device->createBuffer("Aura3D frame", bytes,
                                          WGPUBufferUsage_Uniform | WGPUBufferUsage_Storage | WGPUBufferUsage_Vertex |
                                              WGPUBufferUsage_Index | WGPUBufferUsage_CopySrc |
                                              WGPUBufferUsage_CopyDst);
    if (!block->buffer)
        return nullptr;
    block->copy.resize(bytes);
    block->bytes = block->copy;
    return block;
}

bool WebGpuBackend::createVertexBuffer(VertexBufferHandle at, std::span<const gfx::Vertex3D> vertices)
{
    Ref<WGPUBuffer> buffer = _device->createBuffer("Aura3D vertices", vertices.size_bytes(),
                                                   WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst,
                                                   std::as_bytes(vertices));
    if (!buffer)
        return false;
    _vertexBuffers.put(at, std::move(buffer));
    return true;
}

bool WebGpuBackend::createIndexBuffer(IndexBufferHandle at, std::span<const std::byte> indices, u32 indexBytes)
{
    Ref<WGPUBuffer> buffer =
        _device->createBuffer("Aura3D indices", indices.size(), WGPUBufferUsage_Index, indices);
    if (!buffer)
        return false;
    _indexBuffers.put(at, {std::move(buffer), indexBytes == 2 ? WGPUIndexFormat_Uint16 : WGPUIndexFormat_Uint32});
    return true;
}

bool WebGpuBackend::createBuffer(BufferHandle at, usize bytes, std::span<const std::byte> initial)
{
    constexpr WGPUBufferUsage kUsage = WGPUBufferUsage_Storage | WGPUBufferUsage_Uniform | WGPUBufferUsage_Vertex |
                                       WGPUBufferUsage_Indirect | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst;
    Ref<WGPUBuffer> buffer = _device->createBuffer("Aura3D buffer", bytes, kUsage, initial);
    if (!buffer)
        return false;
    _buffers.put(at, {std::move(buffer), bytes, {}});
    return true;
}

void WebGpuBackend::writeBuffer(BufferHandle buffer, usize offset, std::span<const std::byte> bytes)
{
    //! The queue orders it after every frame submitted so far, so nothing waits.
    wgpuQueueWriteBuffer(_device->queue(), _buffers[buffer].buffer.get(), offset, bytes.data(), bytes.size());
}

bool WebGpuBackend::readBuffer(BufferHandle handle, usize offset, std::span<std::byte> out)
{
    if (!WgpuDevice::canWait())
        return false;
    //! Copies start and end at multiples of 4, so take the bytes around the ones asked for as well.
    const usize first = offset / 4 * 4;
    const usize size = static_cast<usize>(alignUp(offset + out.size(), 4)) - first;
    const Ref<WGPUBuffer> readback =
        _device->createBuffer("Aura3D readback", size, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    const Ref encoder{wgpuDeviceCreateCommandEncoder(_device->device(), nullptr)};
    if (!readback || !encoder)
        return false;
    wgpuCommandEncoderCopyBufferToBuffer(encoder.get(), _buffers[handle].buffer.get(), first, readback.get(), 0, size);
    const Ref commands{wgpuCommandEncoderFinish(encoder.get(), nullptr)};
    _device->submit(commands.get());
    std::vector<std::byte> bytes(size);
    if (!_device->read(readback.get(), bytes))
        return false;
    std::ranges::copy(std::span{bytes}.subspan(offset - first, out.size()), out.begin());
    return true;
}

void WebGpuBackend::copyToBuffer(const gpu::Slice &source, BufferHandle buffer, usize offset)
{
    wgpuCommandEncoderCopyBufferToBuffer(_encoder.get(), static_cast<const Block *>(source.block)->buffer.get(),
                                         source.offset, _buffers[buffer].buffer.get(), offset, source.bytes.size());
}

void WebGpuBackend::copyToVertices(const gpu::Slice &source, VertexBufferHandle vertices)
{
    wgpuCommandEncoderCopyBufferToBuffer(_encoder.get(), static_cast<const Block *>(source.block)->buffer.get(),
                                         source.offset, _vertexBuffers[vertices].get(), 0, source.bytes.size());
}

// Textures and targets

bool WebGpuBackend::createTexture(TextureHandle at, const TextureDesc &desc, std::span<const std::byte> pixels)
{
    return _textures->create(at, desc, pixels);
}

void WebGpuBackend::writeTexture(TextureHandle texture, glm::uvec2 at, glm::uvec2 size,
                                 std::span<const std::byte> texels)
{
    _textures->write(texture, at, size, texels);
}

bool WebGpuBackend::readTexture(TextureHandle texture, std::span<std::byte> texels)
{
    return WgpuDevice::canWait() && _textures->read(texture, texels);
}

bool WebGpuBackend::buildTarget(RenderTargetHandle handle, TextureHandle picture, const RenderTargetDesc &desc)
{
    const glm::uvec2 size{desc.width, desc.height};
    const bool depthMap = desc.format == TextureFormat::Depth;
    Target target{.picture = picture,
                  .formats = {.colour = depthMap ? WGPUTextureFormat_Undefined : nativeFormat(desc.format),
                              .depth = depthMap || desc.depth}};
    if (!depthMap && desc.depth)
    {
        target.depth = _createAttachment(size, kDepthFormat, 1);
        if (!target.depth.view)
            return false;
    }
    //! Its pipelines are built now, so the first frame that draws into it does not wait for them.
    if (!_pipelines->find(target.formats) || !_textures->createAttachment(picture, size, desc.format))
        return false;
    for (Pipeline &pipeline : _customPipelines)
        (void)_variant(pipeline, target.formats);

    if (Target *existing = _targets.find(handle))
    {
        *existing = std::move(target);
        //! The texture changed under its handle, so every group that views it is stale.
        _forgetGroups();
    }
    else
        _targets.put(handle, std::move(target));
    return true;
}

void WebGpuBackend::createMaterial(MaterialHandle at, const gfx::MaterialUniforms &uniforms,
                                   const std::array<TextureHandle, 3> &maps)
{
    const usize slot = at.isValid() ? at.slot() : 0;
    if (slot >= _materials.size())
        _materials.resize(slot + 1);
    //! A new buffer rather than a write into the old one, which a frame in flight may still read.
    _materials[slot] = {_device->createBuffer("Aura3D material", sizeof(uniforms), WGPUBufferUsage_Uniform,
                                              std::as_bytes(std::span{&uniforms, 1})),
                        maps};
    _forgetGroups();
}

// Destroying: WebGPU objects stay alive while submitted work uses them, so releasing ours never invalidates a frame.
// https://www.w3.org/TR/webgpu/#buffer-destruction

void WebGpuBackend::_forgetGroups()
{
    _materialGroups.clear();
    _lastMaterial = {};
    _textureGroups.clear();
    for (Pipeline &pipeline : _customPipelines)
    {
        pipeline.textureGroups.clear();
        pipeline.bufferGroups.clear();
    }
    for (Kernel &kernel : _kernels)
        kernel.groups.clear();
    for (Buffer &buffer : _buffers)
        buffer.instances = {};
}

void WebGpuBackend::destroy(VertexBufferHandle handle)
{
    _vertexBuffers.remove(handle);
}

void WebGpuBackend::destroy(IndexBufferHandle handle)
{
    _indexBuffers.remove(handle);
}

void WebGpuBackend::destroy(TextureHandle handle)
{
    _forgetGroups();
    _textures->destroy(handle);
}

void WebGpuBackend::destroy(RenderTargetHandle handle)
{
    _targets.remove(handle);
}

void WebGpuBackend::destroy(MaterialHandle handle)
{
    if (handle.slot() < _materials.size())
        _materials[handle.slot()] = {};
    _forgetGroups();
}

void WebGpuBackend::destroy(BufferHandle handle)
{
    _forgetGroups();
    _buffers.remove(handle);
}

void WebGpuBackend::destroy(PipelineHandle handle)
{
    _customPipelines.remove(handle);
}

void WebGpuBackend::destroy(ComputeHandle handle)
{
    _kernels.remove(handle);
}

// Shaders

bool WebGpuBackend::createPipeline(PipelineHandle at, const PipelineDesc &desc)
{
    Pipeline pipeline;
    pipeline.vertex = _device->createShader("pipeline vertex shader", desc.vertex.wgsl);
    pipeline.fragment = _device->createShader("pipeline fragment shader", desc.fragment.wgsl);
    if (!pipeline.vertex || !pipeline.fragment)
        return false;

    std::vector<WGPUBindGroupLayoutEntry> textures;
    for (u32 i = 0; i < desc.textures; ++i)
    {
        const bool depth = (desc.depthTextures >> i & 1u) != 0;
        textures.push_back(textureEntry(i * 2, kDrawStages, depth));
        textures.push_back(samplerEntry(i * 2 + 1, kDrawStages, depth));
    }
    std::vector<WGPUBindGroupLayoutEntry> buffers;
    for (u32 i = 0; i < desc.buffers; ++i)
        buffers.push_back(uniformEntry(i, kDrawStages, 0, false));
    pipeline.textureLayout = createBindGroupLayout(*_device, textures);
    pipeline.bufferLayout = createBindGroupLayout(*_device, buffers);
    pipeline.layout = createPipelineLayout(
        *_device, std::array{pipeline.textureLayout.get(), pipeline.bufferLayout.get(), _constantLayout.get()});
    pipeline.recipe = {
        .label = "pipeline",
        .layout = pipeline.layout.get(),
        .vertex = pipeline.vertex.get(),
        .fragment = pipeline.fragment.get(),
        .vertexEntry = desc.vertexEntry,
        .fragmentEntry = desc.fragmentEntry,
        .draw = {desc.input == VertexInput::Mesh ? gpu::VertexLayout::Mesh : gpu::VertexLayout::None, desc.state}};

    //! For every kind of pass there is, now, so that no draw waits for a compile and a rejection is known here.
    if (!_variant(pipeline, _windowFormats))
        return false;
    for (const Target &target : _targets)
        if (!_variant(pipeline, target.formats))
            return false;
    _customPipelines.put(at, std::move(pipeline));
    return true;
}

WGPURenderPipeline WebGpuBackend::_variant(Pipeline &pipeline, const PassFormats &formats)
{
    if (const Ref<WGPURenderPipeline> *made = pipeline.variants.find(formats))
        return made->get();
    //! A rejected one is kept too, empty, so it is reported once.
    return pipeline.variants.add(formats, createRenderPipeline(*_device, pipeline.recipe, formats)).get();
}

bool WebGpuBackend::createKernel(ComputeHandle at, const ComputeDesc &desc)
{
    const Ref<WGPUShaderModule> module = _device->createShader("compute kernel", desc.shader.wgsl);
    if (!module)
        return false;
    std::vector<WGPUBindGroupLayoutEntry> entries;
    for (u32 i = 0; i < desc.buffers; ++i)
        entries.push_back(storageEntry(i, WGPUShaderStage_Compute, WGPUBufferBindingType_Storage));

    Kernel kernel;
    const bool accepted =
        _device->accepted("compute kernel",
                          [&]
                          {
                              kernel.bufferLayout = createBindGroupLayout(*_device, entries);
                              const Ref<WGPUPipelineLayout> layout = createPipelineLayout(
                                  *_device, std::array{kernel.bufferLayout.get(), _kernelConstantLayout.get()});
                              WGPUComputePipelineDescriptor descriptor = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
                              descriptor.layout = layout.get();
                              descriptor.compute.module = module.get();
                              descriptor.compute.entryPoint = text(desc.entry);
                              kernel.pipeline = Ref{wgpuDeviceCreateComputePipeline(_device->device(), &descriptor)};
                          });
    if (!accepted || !kernel.pipeline)
        return false;
    _kernels.put(at, std::move(kernel));
    return true;
}

bool WebGpuBackend::reload(const gpu::EngineShaders &shaders)
{
    return _pipelines->reload(shaders);
}

} // namespace webgpu
} // namespace aura3d
