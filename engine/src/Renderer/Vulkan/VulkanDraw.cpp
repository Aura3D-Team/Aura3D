#include "aura/Renderer/Vulkan/VulkanBackend.h"

#include <algorithm>

#include "aura/Core/JobSystem/JobSystem.h"
#include "aura/Renderer/Vulkan/VulkanArenaBlock.h"
#include "aura/aura.h"

/**
 * @file VulkanDraw.cpp
 * @brief Descriptor sets, and the draws that bind them.
 *
 * Grouped by how often they change, least first, as binding a set can disturb the later ones:
 * https://docs.vulkan.org/spec/latest/chapters/descriptorsets.html#descriptorsets-compatibility
 */

namespace aura3d
{
namespace vk
{

VkBuffer VulkanBackend::_blockBuffer(const gpu::ArenaBlock &block) noexcept
{
    return static_cast<const Block &>(block).memory.buffer;
}

VkDescriptorSet VulkanBackend::_blockSet(gpu::ArenaBlock &arenaBlock, BlockUse use) const
{
    auto &block = static_cast<Block &>(arenaBlock);
    VkDescriptorSet &set = block.sets[static_cast<usize>(use)];
    if (set != VK_NULL_HANDLE)
        return set;
    const VkBuffer buffer = block.memory.buffer;
    const auto dynamic = [&](VkDescriptorSetLayout layout, VkDeviceSize range)
    {
        set = block.pools.allocate(layout, 1);
        VkDescriptorWriter(set)
            .buffer(0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, buffer, range)
            .write(_device);
    };
    switch (use)
    {
    case BlockUse::Frame:
        set = block.pools.allocate(_pipelines->frameLayout(), 2);
        VkDescriptorWriter(set)
            .buffer(0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, buffer, sizeof(gpu::CameraUniforms))
            .buffer(1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, buffer, sizeof(gfx::LightingUBO))
            .write(_device);
        break;
    case BlockUse::Instances:
        set = block.pools.allocate(_pipelines->instanceLayout(), 1);
        VkDescriptorWriter(set).buffer(0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, buffer).write(_device);
        break;
    case BlockUse::Constants:
        dynamic(_constantLayout.get(), gpu::kConstantWindow);
        break;
    case BlockUse::KernelConstants:
        dynamic(_kernelConstantLayout.get(), kComputeConstantBytes);
        break;
    case BlockUse::Count:
        break;
    }
    return set;
}

VkDescriptorSet VulkanBackend::_bufferSet(Sets &cache, VkDescriptorSetLayout layout, VkDescriptorType type,
                                          std::span<const BufferHandle> buffers, VkDeviceSize maxBytes)
{
    std::vector<u32> &key = cache.key();
    for (const BufferHandle buffer : buffers)
        key.push_back(buffer.value());
    return cache.find(
        [&]
        {
            const VkDescriptorSet set = _bufferSets->allocate(layout, static_cast<u32>(buffers.size()));
            VkDescriptorWriter writer(set);
            for (u32 i = 0; i < buffers.size(); ++i)
            {
                const Buffer &buffer = _buffers[buffers[i]];
                writer.buffer(i, type, buffer.memory.buffer, std::min<VkDeviceSize>(buffer.bytes, maxBytes));
            }
            writer.write(_device);
            return set;
        });
}

VkDescriptorSet VulkanBackend::_customTextures(Pipeline &pipeline, std::span<const TextureHandle> textures)
{
    std::vector<u32> &key = pipeline.textureSets.key();
    for (const TextureHandle texture : textures)
        key.push_back(texture.value());
    return pipeline.textureSets.find(
        [&]
        {
            const VkDescriptorSet set =
                _textureSets->allocate(pipeline.textureLayout.get(), static_cast<u32>(textures.size()));
            VkDescriptorWriter writer(set);
            for (u32 i = 0; i < textures.size(); ++i)
            {
                const VkTextureStore::Entry &texture = (*_textures)[textures[i]];
                writer.texture(i * 2, texture.view).sampler(i * 2 + 1, texture.sampler);
            }
            writer.write(_device);
            return set;
        });
}

// The scene

void VulkanBackend::_bindScene(VkPassRecorder &pass, const SceneSets &sets) const
{
    pass.setPipeline(_passPipelines->scene.get(), _pipelines->layout());
    pass.setGroup(0, sets.frame, {sets.camera, sets.lighting});
    pass.setGroup(1, _table->set());
    pass.setGroup(2, sets.instances);
}

void VulkanBackend::_bindGeometry(VkPassRecorder &pass, const gpu::SceneDraw &draw) const
{
    pass.setVertices(_vertexBuffers[draw.vertices].buffer);
    if (const IndexBuffer *indices = _indexBuffers.find(draw.indices))
        pass.setIndices(indices->memory.buffer, indices->type);
}

void VulkanBackend::_recordScene(VkPassRecorder &pass, const SceneSets &sets,
                                 std::span<const gpu::SceneDraw> draws) const
{
    _bindScene(pass, sets);
    const gpu::SceneDraw *last = nullptr;
    for (const gpu::SceneDraw &draw : draws)
    {
        if (!last || last->texture != draw.texture || last->material != draw.material)
            pass.setSurface((*_textures)[draw.texture].reference, draw.material);
        last = &draw;
        _bindGeometry(pass, draw);
        if (isValidHandle(draw.indices))
            vkCmdDrawIndexed(pass.get(), draw.count, draw.instances, 0, 0, draw.firstInstance);
        else
            vkCmdDraw(pass.get(), draw.count, draw.instances, 0, draw.firstInstance);
    }
}

void VulkanBackend::_recordSceneThreaded(const SceneSets &sets, std::span<const gpu::SceneDraw> draws, usize chunks)
{
    _closeSecondary();
    const usize first = _secondaries.size();
    _secondaries.resize(first + chunks);
    const auto record = [&](i32 begin, i32 end)
    {
        for (auto chunk = static_cast<usize>(begin); chunk < static_cast<usize>(end); ++chunk)
        {
            //! Even slices, so that no worker has a visibly longer one than the rest.
            const usize from = draws.size() * chunk / chunks;
            const usize to = draws.size() * (chunk + 1) / chunks;
            //! From this thread's own pool: https://docs.vulkan.org/guide/latest/threading.html
            const VkCommandBuffer cmd = _commands->acquireSecondaryCommandBuffer(_slot);
            VkCommandManager::beginSecondaryCommandBuffer(cmd, _pass.formats);
            VkPassRecorder pass{cmd, _pass.extent};
            _recordScene(pass, sets, draws.subspan(from, to - from));
            VkCommandManager::endCommandBuffer(cmd);
            _secondaries[first + chunk] = cmd;
        }
    };
    try
    {
        _jobs->dispatch(static_cast<i32>(chunks), record);
    }
    catch (...)
    {
        //! A chunk that was never ended cannot be replayed, so all of them are dropped; the rest of the pass still needs
        //! somewhere to record.
        _secondaries.resize(first);
        _openSecondary();
        throw;
    }
    //! Mixed: executed here, between the inline commands before and after them, which keeps drawing order.
    if (_contents == PassContents::Mixed)
    {
        vkCmdExecuteCommands(_frames[_slot].commands, static_cast<u32>(chunks), _secondaries.data() + first);
        _secondaries.resize(first);
    }
    _openSecondary();
}

void VulkanBackend::drawScene(const gpu::FrameUniforms &frame, gpu::ArenaBlock &instances,
                              std::span<const gpu::SceneDraw> draws)
{
    if (!_passPipelines)
        return;
    const SceneSets sets{.frame = _blockSet(*frame.block, BlockUse::Frame),
                         .camera = frame.camera,
                         .lighting = frame.lighting,
                         .instances = _blockSet(instances, BlockUse::Instances)};
    //! Waking the workers and a buffer each costs more than it saves on a short list.
    const usize chunks = _contents != PassContents::Inline && draws.size() >= _minDrawsToThread
                             ? std::min(static_cast<usize>(_jobs->workerCount()), draws.size() / _minDrawsPerChunk)
                             : 1;
    if (chunks > 1)
        _recordSceneThreaded(sets, draws, chunks);
    else
        _recordScene(_recorder, sets, draws);
}

void VulkanBackend::drawSceneIndirect(const gpu::FrameUniforms &frame, BufferHandle instances,
                                      const gpu::SceneDraw &draw, BufferHandle arguments, usize offset)
{
    if (!_passPipelines)
        return;
    Buffer &buffer = _buffers[instances];
    if (buffer.instances == VK_NULL_HANDLE)
    {
        buffer.instances = _bufferSets->allocate(_pipelines->instanceLayout(), 1);
        VkDescriptorWriter(buffer.instances)
            .buffer(0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, buffer.memory.buffer)
            .write(_device);
    }
    _bindScene(_recorder, {.frame = _blockSet(*frame.block, BlockUse::Frame),
                           .camera = frame.camera,
                           .lighting = frame.lighting,
                           .instances = buffer.instances});
    _recorder.setSurface((*_textures)[draw.texture].reference, draw.material);
    _bindGeometry(_recorder, draw);
    vkCmdDrawIndexedIndirect(_recorder.get(), _buffers[arguments].memory.buffer, offset, 1,
                             sizeof(DrawIndexedIndirect));
}

// Batches and quads

void VulkanBackend::_bindBatch(VkPipeline pipeline, const glm::mat4 &transform, TextureHandle texture,
                               const gpu::ArenaBlock &vertices)
{
    _recorder.setPipeline(pipeline, _pipelines->layout());
    _recorder.setGroup(1, _table->set());
    _recorder.setConstants({.transform = transform, .texture = (*_textures)[texture].reference});
    //! Bound once per block: each draw addresses its own slice by element, not by a binding of its own.
    _recorder.setVertices(_blockBuffer(vertices));
}

void VulkanBackend::drawBatch(const gpu::BatchDraw &draw)
{
    if (!_passPipelines)
        return;
    _bindBatch(_passPipelines->batch.get(), draw.transform, draw.texture, *draw.vertices.block);
    _recorder.setIndices(_blockBuffer(*draw.indices.block), VK_INDEX_TYPE_UINT32);
    vkCmdDrawIndexed(_recorder.get(), draw.count, 1, draw.indices.offset / static_cast<u32>(sizeof(u32)),
                     static_cast<i32>(draw.vertices.offset / sizeof(gfx::BatchVertex)), 0);
}

void VulkanBackend::drawQuads(const gpu::QuadDraw &draw)
{
    if (!_passPipelines)
        return;
    _bindBatch(_passPipelines->quad.get(), draw.transform, draw.texture, *draw.quads.block);
    //! firstInstance addresses the slice inside the block bound at 0:
    //! https://docs.vulkan.org/spec/latest/chapters/drawing.html#vkCmdDraw
    vkCmdDraw(_recorder.get(), gpu::kQuadVertices, draw.count, 0,
              draw.quads.offset / static_cast<u32>(sizeof(gfx::Quad)));
}

// Everything else

void VulkanBackend::drawPipeline(const gpu::PipelineCall &call)
{
    Pipeline &pipeline = _customPipelines[call.pipeline];
    const VkPipeline variant = _variant(pipeline, _pass.formats);
    if (variant == VK_NULL_HANDLE)
        return;
    _recorder.setPipeline(variant, pipeline.layout.get());
    if (!call.textures.empty())
        _recorder.setGroup(0, _customTextures(pipeline, call.textures));
    if (!call.buffers.empty())
        _recorder.setGroup(1, _bufferSet(pipeline.bufferSets, pipeline.bufferLayout.get(),
                                         VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, call.buffers,
                                         _limits.pipeline.bufferBytes));
    _recorder.setGroup(2, _blockSet(*call.constants.block, BlockUse::Constants), {call.constants.offset});
    const IndexBuffer *indices = _indexBuffers.find(call.indices);
    if (!indices)
    {
        vkCmdDraw(_recorder.get(), call.count, call.instances, 0, 0);
        return;
    }
    _recorder.setVertices(_vertexBuffers[call.vertices].buffer);
    _recorder.setIndices(indices->memory.buffer, indices->type);
    vkCmdDrawIndexed(_recorder.get(), call.count, call.instances, 0, 0, 0);
}

void VulkanBackend::dispatch(const gpu::KernelCall &call)
{
    constexpr SyncScope kKernel{VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                // NOLINTNEXTLINE(bugprone-signed-bitwise): Vulkan flag bits are C enums.
                                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT};
    Kernel &kernel = _kernels[call.kernel];
    const std::array sets{_bufferSet(kernel.sets, kernel.bufferLayout.get(), VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                     call.buffers, VK_WHOLE_SIZE),
                          _blockSet(*call.constants.block, BlockUse::KernelConstants)};
    const VkCommandBuffer cmd = _frames[_slot].commands;
    //! After earlier writers (copies, kernels) and readers (draws of the previous use) of the same buffers.
    recordMemoryBarrier(cmd,
                        {kBufferUses.stages, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT},
                        kKernel);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, kernel.pipeline.get());
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, kernel.layout.get(), 0,
                            static_cast<u32>(sets.size()), sets.data(), 1, &call.constants.offset);
    vkCmdDispatch(cmd, call.groups.x, call.groups.y, call.groups.z);
    recordMemoryBarrier(cmd, {kKernel.stages, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT}, kBufferUses);
}

} // namespace vk
} // namespace aura3d
