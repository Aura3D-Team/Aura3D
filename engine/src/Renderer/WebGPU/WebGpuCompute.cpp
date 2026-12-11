#include "aura/Renderer/WebGPU/WebGpuRenderer.h"

#include <algorithm>
#include <array>
#include <cstring>

#include "aura/Core/Profiling/FrameProfiler.h"
#include "aura/aura.h"

namespace aura3d
{
namespace webgpu
{

namespace
{

constexpr u32 kConstantBytes = 128;

} // namespace

WebGpuRenderer::Buffer *WebGpuRenderer::_buffer(BufferHandle handle) noexcept
{
    return isValidHandle(handle) && handle.value() <= _buffers.size() ? &_buffers[handle.value() - 1] : nullptr;
}

BufferHandle WebGpuRenderer::createBuffer(usize bytes, std::span<const std::byte> initial)
{
    if (!_isInitialized || bytes == 0 || initial.size() > bytes)
        return {};
    constexpr WGPUBufferUsage kUsage = WGPUBufferUsage_Storage | WGPUBufferUsage_Uniform | WGPUBufferUsage_Vertex |
                                       WGPUBufferUsage_Indirect | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst;
    Ref<WGPUBuffer> buffer = _device->createBuffer("Aura3D buffer", bytes, kUsage, initial);
    if (!buffer)
        return {};
    _buffers.push_back({std::move(buffer), bytes, {}});
    return BufferHandle{static_cast<u32>(_buffers.size())};
}

bool WebGpuRenderer::updateBuffer(BufferHandle handle, usize offset, std::span<const std::byte> bytes)
{
    ensureFrame();
    const Buffer *buffer = _buffer(handle);
    if (!buffer || offset > buffer->bytes || bytes.size() > buffer->bytes - offset ||
        _recordState == RecordState::InPass)
        return false;
    if (offset % 4 != 0 || bytes.size() % 4 != 0)
    {
        //! https://www.w3.org/TR/webgpu/#dom-gpuqueue-writebuffer
        INK_ERROR << "WebGpuRenderer: updateBuffer writes multiples of 4 bytes, at multiples of 4";
        return false;
    }
    if (bytes.empty())
        return true;
    if (_recordState == RecordState::Idle)
    {
        //! The queue orders it after every frame submitted so far, so nothing waits.
        wgpuQueueWriteBuffer(_device->queue(), buffer->buffer.get(), offset, bytes.data(), bytes.size());
        return true;
    }
    const WgpuFrameArena::Slice staged = _arena->store(bytes, 4);
    if (!staged)
        return false;
    wgpuCommandEncoderCopyBufferToBuffer(_encoder.get(), staged.buffer(), staged.offset, buffer->buffer.get(), offset,
                                         bytes.size());
    return true;
}

bool WebGpuRenderer::readBuffer(BufferHandle handle, usize offset, std::span<std::byte> out)
{
    const Buffer *buffer = _buffer(handle);
    if (!buffer || offset > buffer->bytes || out.size() > buffer->bytes - offset || !WgpuDevice::canWait())
        return false;
    if (out.empty())
        return true;
    //! Copies start and end at multiples of 4, so take the bytes around the ones asked for as well.
    const usize first = offset / 4 * 4;
    const usize size = static_cast<usize>(alignUp(offset + out.size(), 4)) - first;
    const Ref<WGPUBuffer> readback =
        _device->createBuffer("Aura3D readback", size, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    const Ref encoder{wgpuDeviceCreateCommandEncoder(_device->device(), nullptr)};
    if (!readback || !encoder)
        return false;
    wgpuCommandEncoderCopyBufferToBuffer(encoder.get(), buffer->buffer.get(), first, readback.get(), 0, size);
    const Ref commands{wgpuCommandEncoderFinish(encoder.get(), nullptr)};
    _device->submit(commands.get());
    std::vector<std::byte> bytes(size);
    if (!_device->read(readback.get(), bytes))
        return false;
    std::memcpy(out.data(), bytes.data() + (offset - first), out.size());
    return true;
}

ComputeHandle WebGpuRenderer::createCompute(const ComputeDesc &desc)
{
    if (!_isInitialized || desc.wgsl.empty() || desc.buffers == 0)
    {
        INK_ERROR << "WebGpuRenderer: createCompute needs ComputeDesc::wgsl and at least one buffer";
        return {};
    }
    const Ref<WGPUShaderModule> module = _device->createShader("compute kernel", desc.wgsl);
    if (!module)
        return {};
    std::vector<WGPUBindGroupLayoutEntry> entries;
    entries.reserve(desc.buffers);
    for (u32 i = 0; i < desc.buffers; ++i)
        entries.push_back(storageEntry(i, WGPUShaderStage_Compute, WGPUBufferBindingType_Storage));

    Kernel kernel;
    kernel.buffers = desc.buffers;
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
                              descriptor.compute.entryPoint = text(desc.wgslEntry);
                              kernel.pipeline = Ref{wgpuDeviceCreateComputePipeline(_device->device(), &descriptor)};
                          });
    if (!accepted || !kernel.pipeline)
        return {};
    _kernels.push_back(std::move(kernel));
    return ComputeHandle{static_cast<u32>(_kernels.size())};
}

void WebGpuRenderer::dispatch(ComputeHandle handle, std::span<const BufferHandle> buffers, glm::uvec3 groups,
                              std::span<const std::byte> constants)
{
    ensureFrame();
    AURA_FRAME_SCOPE(FramePhase::RecordScene);
    if (_recordState != RecordState::Recording || !isValidHandle(handle) || handle.value() > _kernels.size() ||
        constants.size() > kConstantBytes)
        return;
    Kernel &kernel = _kernels[handle.value() - 1];
    if (buffers.size() < kernel.buffers)
        return;
    for (u32 i = 0; i < kernel.buffers; ++i)
        if (!_buffer(buffers[i]))
            return;
    const WgpuFrameArena::Slice block =
        _arena->allocate(kConstantBytes, _device->limits().minUniformBufferOffsetAlignment);
    if (!block)
        return;
    std::ranges::fill(block.bytes, std::byte{0});
    std::ranges::copy(constants, block.bytes.begin());

    //! Within a pass every dispatch already sees what the one before it wrote; a pass each keeps timestamps simple.
    //! https://www.w3.org/TR/webgpu/#programming-model-synchronization
    WGPUComputePassDescriptor descriptor = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
#ifdef AURA_PROFILE_FRAME
    if (_gpuTimingEnabled && _timestamps)
        descriptor.timestampWrites = _timestamps->nextPass();
#endif
    const Ref pass{wgpuCommandEncoderBeginComputePass(_encoder.get(), &descriptor)};
    wgpuComputePassEncoderSetPipeline(pass.get(), kernel.pipeline.get());
    wgpuComputePassEncoderSetBindGroup(pass.get(), 0,
                                       _bufferGroup(kernel.groups, kernel.bufferLayout.get(),
                                                    buffers.first(kernel.buffers),
                                                    _device->limits().maxStorageBufferBindingSize),
                                       0, nullptr);
    wgpuComputePassEncoderSetBindGroup(
        pass.get(), 1, _blockGroup(*block.block, _kernelConstantLayout.get(), kConstantBytes), 1, &block.offset);
    wgpuComputePassEncoderDispatchWorkgroups(pass.get(), groups.x, groups.y, groups.z);
    wgpuComputePassEncoderEnd(pass.get());
}

void WebGpuRenderer::drawMeshInstancedIndirect(MeshHandle mesh, MaterialHandle material, BufferHandle instances,
                                               BufferHandle arguments, usize argumentOffset)
{
    AURA_FRAME_SCOPE(FramePhase::RecordScene);
    Buffer *instanceBuffer = _buffer(instances);
    const Buffer *argumentBuffer = _buffer(arguments);
    const MeshRecord *record = getMesh(mesh);
    const VertexBuffer *vertices = record ? _vertexBuffer(record->vertexBuffer) : nullptr;
    const IndexBuffer *indices = record ? _indexBuffer(record->indexBuffer) : nullptr;
    if (_recordState != RecordState::InPass || !instanceBuffer || !argumentBuffer || !vertices || !indices ||
        argumentOffset % 4 != 0 || argumentOffset + sizeof(DrawIndexedIndirect) > argumentBuffer->bytes)
        return;
    bindMaterial(material);
    if (!_bindScene())
        return;
    if (!instanceBuffer->instances)
    {
        WGPUBindGroupEntry entry = WGPU_BIND_GROUP_ENTRY_INIT;
        entry.buffer = instanceBuffer->buffer.get();
        entry.size = WGPU_WHOLE_SIZE;
        instanceBuffer->instances = _createBindGroup(_pipelines->layouts().instances.get(), std::span{&entry, 1});
    }
    _pass.setGroup(1, instanceBuffer->instances.get());
    _pass.setVertices(vertices->buffer.get());
    _pass.setIndices(indices->buffer.get(), indices->format);
    wgpuRenderPassEncoderDrawIndexedIndirect(_pass.get(), argumentBuffer->buffer.get(), argumentOffset);
}

} // namespace webgpu
} // namespace aura3d
