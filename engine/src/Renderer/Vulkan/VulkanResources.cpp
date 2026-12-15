#include "aura/Renderer/Vulkan/VulkanBackend.h"

#include <algorithm>
#include <cstring>

#include "aura/Core/AuraException/AuraException.h"
#include "aura/Renderer/Vulkan/VulkanArenaBlock.h"
#include "aura/aura.h"

namespace aura3d
{
namespace vk
{

namespace
{

// NOLINTBEGIN(bugprone-signed-bitwise): Vulkan flag bits are C enums.
//! Read by the GPU where it lies, so write-combined device memory where there is any: a draw that fetches its vertices
//! from system RAM waits on PCIe for every one. Measured with `benchmark_runtime vulkan arena` (12.8 MB a frame, RTX
//! 4060 laptop): system RAM writes 3.3x faster on the CPU, but the frame takes 24% longer. Measure again before
//! changing it.
//! https://gpuopen-librariesandsdks.github.io/VulkanMemoryAllocator/html/usage_patterns.html#usage_patterns_advanced_data_uploading
constexpr VmaAllocationCreateFlags kStreamed =
    VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
constexpr VkBufferUsageFlags kArenaUsage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                           VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                                           VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
constexpr VkBufferUsageFlags kBufferUsage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
                                            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                            VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
// NOLINTEND(bugprone-signed-bitwise)

constexpr SyncScope kVertexReads{VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT, VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT};

[[nodiscard]] PipelineRecipe recipeOf(const PipelineDesc &desc)
{
    return {.label = "a pipeline",
            .vertexEntry = desc.vertexEntry,
            .fragmentEntry = desc.fragmentEntry,
            .draw = {desc.input == VertexInput::Mesh ? gpu::VertexLayout::Mesh : gpu::VertexLayout::None, desc.state}};
}

} // namespace

// Memory

std::unique_ptr<gpu::ArenaBlock> VulkanBackend::_createBlock(usize bytes)
{
    try
    {
        return std::make_unique<Block>(*_memory, _device,
                                       _memory->createBuffer(bytes, kArenaUsage, VK_SHARING_MODE_EXCLUSIVE,
                                                             VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, kStreamed),
                                       bytes);
    }
    catch (const AuraException &error)
    {
        INK_ERROR << "Vulkan: no memory for " << bytes << " bytes of a frame: " << error.what();
        return nullptr;
    }
}

void VulkanBackend::_flush(const gpu::FrameArena &arena) const
{
    for (const std::unique_ptr<gpu::ArenaBlock> &block : arena.blocks())
        if (block->used > 0)
            VK_RESULT_CHECK(vmaFlushAllocation(_memory->getAllocator(),
                                               static_cast<const Block &>(*block).memory.allocation, 0, block->used));
}

//! Allocation fails with VK_ERROR_OUT_OF_DEVICE_MEMORY or _HOST_MEMORY, which VK_RESULT_CHECK throws; IGpuBackend makes
//! that a logged failure, so an app sees an invalid handle.
//! https://docs.vulkan.org/spec/latest/chapters/memory.html#vkAllocateMemory
template <typename Create> bool VulkanBackend::_created(const char *what, usize bytes, Create &&create)
{
    try
    {
        create();
        return true;
    }
    catch (const AuraException &error)
    {
        INK_ERROR << "Vulkan: no memory for " << what << " of " << bytes << " bytes: " << error.what();
        return false;
    }
}

bool VulkanBackend::createVertexBuffer(VertexBufferHandle at, std::span<const gfx::Vertex3D> vertices)
{
    return _created("a vertex buffer", vertices.size_bytes(),
                    [&]
                    {
                        _vertexBuffers.put(
                            at, _uploads->createBuffer(std::as_bytes(vertices), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT));
                    });
}

bool VulkanBackend::createIndexBuffer(IndexBufferHandle at, std::span<const std::byte> indices, u32 indexBytes)
{
    return _created("an index buffer", indices.size(),
                    [&]
                    {
                        _indexBuffers.put(at, {_uploads->createBuffer(indices, VK_BUFFER_USAGE_INDEX_BUFFER_BIT),
                                               indexBytes == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32});
                    });
}

bool VulkanBackend::createBuffer(BufferHandle at, usize bytes, std::span<const std::byte> initial)
{
    //! Device-local: kernels write it and draws read it, many times a frame, and over PCIe from system memory each
    //! access would cross the bus. The CPU reaches it through copies, as for any GPU-only resource:
    //! https://gpuopen-librariesandsdks.github.io/VulkanMemoryAllocator/html/usage_patterns.html#usage_patterns_gpu_only
    return _created("a buffer", bytes,
                    [&]
                    {
                        //! Whole words, so the fill below reaches the last byte as well.
                        AllocatedBuffer memory = _memory->createDeviceLocalBuffer(gpu::alignUp(bytes, 4), kBufferUsage);
                        try
                        {
                            //! Zeroed first, then the given bytes over it: a fill takes whole words only.
                            //! https://docs.vulkan.org/spec/latest/chapters/copies.html#vkCmdFillBuffer
                            const VkCommandBuffer cmd = _uploads->commands();
                            vkCmdFillBuffer(cmd, memory.buffer, 0, VK_WHOLE_SIZE, 0);
                            if (!initial.empty())
                            {
                                recordMemoryBarrier(cmd, kCopyWrites, kCopyWrites);
                                _copyIn(memory.buffer, 0, initial);
                            }
                            recordMemoryBarrier(_uploads->commands(), kCopyWrites, kBufferUses);
                        }
                        catch (...)
                        {
                            _memory->destroyBuffer(memory);
                            throw;
                        }
                        _buffers.put(at, {.memory = memory, .bytes = bytes});
                    });
}

void VulkanBackend::_copyIn(VkBuffer buffer, usize offset, std::span<const std::byte> bytes)
{
    //! Staged first: staging can submit the batch to make room, and the copy belongs in the batch after that.
    const VkUploadQueue::Staged source = _uploads->stage(bytes);
    const VkBufferCopy region{source.offset, offset, bytes.size()};
    vkCmdCopyBuffer(_uploads->commands(), source.buffer, buffer, 1, &region);
}

void VulkanBackend::writeBuffer(BufferHandle handle, usize offset, std::span<const std::byte> bytes)
{
    //! Through the upload batch, which is submitted ahead of the next frame: after every use already submitted, by
    //! queue order and the barrier, and before every later one, without the CPU waiting for the GPU.
    //! https://docs.vulkan.org/spec/latest/chapters/synchronization.html#synchronization-submission-order
    const Buffer &buffer = _buffers[handle];
    const VkCommandBuffer cmd = _uploads->commands();
    recordMemoryBarrier(cmd, {kBufferUses.stages, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT}, kCopyWrites);
    _copyIn(buffer.memory.buffer, offset, bytes);
    recordMemoryBarrier(_uploads->commands(), kCopyWrites, kBufferUses);
}

bool VulkanBackend::readBuffer(BufferHandle handle, usize offset, std::span<std::byte> out)
{
    //! Copied out after everything submitted and staged so far, as VkTextureStore::read() does for an image.
    const Buffer &buffer = _buffers[handle];
    AllocatedBuffer readback;
    if (!_created("a readback", out.size(),
                  [&]
                  {
                      readback = _memory->createBuffer(out.size(), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                                       VK_SHARING_MODE_EXCLUSIVE, VMA_MEMORY_USAGE_AUTO,
                                                       VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT |
                                                           VMA_ALLOCATION_CREATE_MAPPED_BIT);
                  }))
        return false;
    INK_DEFER
    {
        _memory->destroyBuffer(readback);
    };
    const VkCommandBuffer cmd = _uploads->commands();
    recordMemoryBarrier(cmd,
                        {kBufferUses.stages, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT},
                        {VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT});
    const VkBufferCopy region{offset, 0, out.size()};
    vkCmdCopyBuffer(cmd, buffer.memory.buffer, readback.buffer, 1, &region);
    recordMemoryBarrier(cmd, kCopyWrites, {VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT});
    _uploads->flush();
    _queue->waitSubmitted();
    VK_RESULT_CHECK(vmaInvalidateAllocation(_memory->getAllocator(), readback.allocation, 0, VK_WHOLE_SIZE));
    std::memcpy(out.data(), readback.mappedData, out.size());
    return true;
}

void VulkanBackend::copyToBuffer(const gpu::Slice &source, BufferHandle buffer, usize offset)
{
    const VkCommandBuffer cmd = _frames[_slot].commands;
    const VkBufferCopy region{source.offset, offset, source.bytes.size()};
    recordMemoryBarrier(cmd, {kBufferUses.stages, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT}, kCopyWrites);
    vkCmdCopyBuffer(cmd, _blockBuffer(*source.block), _buffers[buffer].memory.buffer, 1, &region);
    recordMemoryBarrier(cmd, kCopyWrites, kBufferUses);
}

void VulkanBackend::copyToVertices(const gpu::Slice &source, VertexBufferHandle vertices)
{
    //! Earlier frames finish reading before the copy overwrites them, and it lands before this frame's draws.
    const VkCommandBuffer cmd = _frames[_slot].commands;
    const VkBufferCopy region{source.offset, 0, source.bytes.size()};
    recordMemoryBarrier(cmd, {kVertexReads.stages, VK_ACCESS_2_NONE}, kCopyWrites);
    vkCmdCopyBuffer(cmd, _blockBuffer(*source.block), _vertexBuffers[vertices].buffer, 1, &region);
    recordMemoryBarrier(cmd, kCopyWrites, kVertexReads);
}

// Textures and targets

bool VulkanBackend::createTexture(TextureHandle at, const TextureDesc &desc, std::span<const std::byte> pixels)
{
    return _textures->create(at, desc, pixels);
}

void VulkanBackend::writeTexture(TextureHandle texture, glm::uvec2 at, glm::uvec2 size,
                                 std::span<const std::byte> texels)
{
    _textures->write(texture, at, size, texels);
}

bool VulkanBackend::readTexture(TextureHandle texture, std::span<std::byte> texels)
{
    return _textures->read(texture, texels);
}

bool VulkanBackend::buildTarget(RenderTargetHandle handle, TextureHandle picture, const RenderTargetDesc &desc)
{
    const bool depthMap = desc.format == TextureFormat::Depth;
    Target target{.picture = picture,
                  .extent = {desc.width, desc.height},
                  .formats = {.colour = depthMap ? VK_FORMAT_UNDEFINED : nativeFormat(desc.format),
                              .depth = depthMap || desc.depth ? kDepthFormat : VK_FORMAT_UNDEFINED}};
    const auto discard = [&](Target &old)
    {
        vkDestroyImageView(_device, old.depthView, nullptr);
        _memory->destroyImage(old.depth);
    };
    if (!depthMap && desc.depth)
    {
        try
        {
            target.depth = _memory->createImage2D(kDepthFormat, target.extent, VK_SAMPLE_COUNT_1_BIT,
                                                  VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                                      VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT);
            target.depthView = createImageView(_device, target.depth.image, kDepthFormat, VK_IMAGE_ASPECT_DEPTH_BIT);
        }
        catch (const AuraException &error)
        {
            INK_ERROR << "Vulkan: no memory for a depth buffer of " << desc.width << "x" << desc.height << ": "
                      << error.what();
            discard(target);
            return false;
        }
    }

    Target *existing = _targets.find(handle);
    if (existing)
    {
        //! Earlier frames may still draw into the old images or sample them, from the same slot of the bindless table
        //! as the new one; this frame must not have used them yet.
        _uploads->flush();
        _queue->waitSubmitted();
    }
    //! Its pipelines are built now, so the first frame that draws into it does not wait for them.
    if (!_pipelines->find(target.formats) ||
        !_textures->createAttachment(picture, {desc.width, desc.height}, desc.format))
    {
        discard(target);
        return false;
    }
    for (Pipeline &pipeline : _customPipelines)
        (void)_variant(pipeline, target.formats);

    if (!existing)
    {
        _targets.put(handle, target);
        return true;
    }
    discard(*existing);
    *existing = target;
    //! The image changed under its handle, so every set that views it is stale. A frame being recorded may have bound
    //! others of them, so they live until its slot comes round again.
    for (Pipeline &pipeline : _customPipelines)
        pipeline.textureSets.clear();
    _frames[_slot].retired.push_back(std::exchange(*_textureSets, VkDescriptorPools{_device}));
    return true;
}

void VulkanBackend::createMaterial(MaterialHandle at, const gfx::MaterialUniforms &uniforms,
                                   const std::array<TextureHandle, 3> &maps)
{
    gfx::MaterialUniforms material = uniforms;
    material.normalRef = (*_textures)[maps[0]].reference;
    material.metallicRoughnessRef = (*_textures)[maps[1]].reference;
    material.emissiveRef = (*_textures)[maps[2]].reference;
    _table->setMaterial(at.isValid() ? at.slot() : 0, material);
}

// Shaders

bool VulkanBackend::createPipeline(PipelineHandle at, const PipelineDesc &desc)
{
    Pipeline pipeline;
    pipeline.vertex = createShaderModule(_device, desc.vertex.spirv);
    pipeline.fragment = createShaderModule(_device, desc.fragment.spirv);
    if (!pipeline.vertex || !pipeline.fragment)
        return false;

    std::vector<VkDescriptorSetLayoutBinding> textures;
    for (u32 i = 0; i < desc.textures; ++i)
    {
        textures.push_back({i * 2, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, kDrawStages, nullptr});
        textures.push_back({i * 2 + 1, VK_DESCRIPTOR_TYPE_SAMPLER, 1, kDrawStages, nullptr});
    }
    std::vector<VkDescriptorSetLayoutBinding> buffers;
    buffers.reserve(desc.buffers);
    for (u32 i = 0; i < desc.buffers; ++i)
        buffers.push_back({i, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, kDrawStages, nullptr});
    pipeline.textureLayout = createSetLayout(_device, textures);
    pipeline.bufferLayout = createSetLayout(_device, buffers);
    const std::array layouts{pipeline.textureLayout.get(), pipeline.bufferLayout.get(), _constantLayout.get()};
    pipeline.layout = createPipelineLayout(_device, layouts);
    pipeline.recipe = recipeOf(desc);
    pipeline.recipe.layout = pipeline.layout.get();
    pipeline.recipe.vertex = pipeline.vertex.get();
    pipeline.recipe.fragment = pipeline.fragment.get();

    //! For every kind of pass there is, now, so that no draw waits for a compile and a rejection is known here.
    if (_variant(pipeline, _windowFormats) == VK_NULL_HANDLE)
        return false;
    for (const Target &target : _targets)
        if (_variant(pipeline, target.formats) == VK_NULL_HANDLE)
            return false;
    _customPipelines.put(at, std::move(pipeline));
    return true;
}

VkPipeline VulkanBackend::_variant(Pipeline &pipeline, const PassFormats &formats)
{
    if (const PipelineObject *made = pipeline.variants.find(formats))
        return made->get();
    //! A rejected one is kept too, empty, so it is reported once.
    return pipeline.variants
        .add(formats, createGraphicsPipeline(_device, _pipelineCache->handle(), pipeline.recipe, formats))
        .get();
}

bool VulkanBackend::createKernel(ComputeHandle at, const ComputeDesc &desc)
{
    const ShaderModuleObject module = createShaderModule(_device, desc.shader.spirv);
    if (!module)
        return false;
    std::vector<VkDescriptorSetLayoutBinding> buffers;
    buffers.reserve(desc.buffers);
    for (u32 i = 0; i < desc.buffers; ++i)
        buffers.push_back({i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});

    Kernel kernel;
    kernel.bufferLayout = createSetLayout(_device, buffers);
    const std::array layouts{kernel.bufferLayout.get(), _kernelConstantLayout.get()};
    kernel.layout = createPipelineLayout(_device, layouts);
    kernel.pipeline =
        createComputePipeline(_device, _pipelineCache->handle(), kernel.layout.get(), module.get(), desc.entry);
    if (!kernel.pipeline)
        return false;
    _kernels.put(at, std::move(kernel));
    return true;
}

// Destroying

void VulkanBackend::_sweep(u64 reached)
{
    while (!_graveyard.empty() && _graveyard.front().first <= reached)
    {
        _graveyard.pop_front(); //!< The grave's destructor frees it.
    }
}

void VulkanBackend::_retireBindingSets()
{
    //! Every cached set that may name the object goes, with the pools behind them; the sets a frame in flight bound
    //! live in the graveyard until it is done. A Buffer's own instance set is in the buffer pool, so it goes too.
    for (Pipeline &pipeline : _customPipelines)
    {
        pipeline.textureSets.clear();
        pipeline.bufferSets.clear();
    }
    for (Kernel &kernel : _kernels)
        kernel.sets.clear();
    for (Buffer &buffer : _buffers)
        buffer.instances = VK_NULL_HANDLE;
    _bury(
        [pools = std::exchange(*_bufferSets, VkDescriptorPools{_device})]() mutable
        {
        });
    _bury(
        [pools = std::exchange(*_textureSets, VkDescriptorPools{_device})]() mutable
        {
        });
}

void VulkanBackend::destroy(VertexBufferHandle handle)
{
    AllocatedBuffer memory = _vertexBuffers[handle];
    _vertexBuffers.remove(handle);
    _bury(
        [this, memory]() mutable
        {
            _memory->destroyBuffer(memory);
        });
}

void VulkanBackend::destroy(IndexBufferHandle handle)
{
    AllocatedBuffer memory = _indexBuffers[handle].memory;
    _indexBuffers.remove(handle);
    _bury(
        [this, memory]() mutable
        {
            _memory->destroyBuffer(memory);
        });
}

void VulkanBackend::destroy(TextureHandle handle)
{
    _retireBindingSets();
    _bury(
        [this, entry = _textures->take(handle)]() mutable
        {
            _textures->free(entry);
        });
}

void VulkanBackend::destroy(RenderTargetHandle handle)
{
    Target target = _targets[handle];
    _targets.remove(handle);
    _bury(
        [this, target]() mutable
        {
            vkDestroyImageView(_device, target.depthView, nullptr);
            _memory->destroyImage(target.depth);
        });
}

void VulkanBackend::destroy(MaterialHandle)
{
    //! Its slot keeps the old values until a new material takes it, which waits for the frames that read them.
}

void VulkanBackend::destroy(BufferHandle handle)
{
    _retireBindingSets();
    AllocatedBuffer memory = _buffers[handle].memory;
    _buffers.remove(handle);
    _bury(
        [this, memory]() mutable
        {
            _memory->destroyBuffer(memory);
        });
}

void VulkanBackend::destroy(PipelineHandle handle)
{
    _bury(
        [pipeline = std::move(_customPipelines[handle])]() mutable
        {
        });
    _customPipelines.remove(handle);
}

void VulkanBackend::destroy(ComputeHandle handle)
{
    _bury(
        [kernel = std::move(_kernels[handle])]() mutable
        {
        });
    _kernels.remove(handle);
}

bool VulkanBackend::reload(const gpu::EngineShaders &shaders)
{
    _queue->waitSubmitted();
    return _pipelines->reload(shaders);
}

} // namespace vk
} // namespace aura3d
