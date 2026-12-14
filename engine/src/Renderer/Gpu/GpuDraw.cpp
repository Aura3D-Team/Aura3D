#include "aura/Renderer/Gpu/GpuRenderer.h"

#include <algorithm>
#include <cstring>
#include <functional>

#include "aura/Core/AuraMath.h"
#include "aura/Core/Profiling/FrameProfiler.h"
#include "aura/aura.h"

namespace aura3d
{
namespace gpu
{

namespace
{

//! @p model and the matrix its normals take: an inverse, so worth computing once per model.
[[nodiscard]] InstanceTransform instanceOf(const glm::mat4 &model) noexcept
{
    return {model, glm::mat4{gfx::normalMatrixOf(model)}};
}

//! Instance @p index of @p instances. In order, as the memory can be write-combined:
//! https://docs.vulkan.org/guide/latest/memory_allocation.html
void writeInstance(const Slice &instances, usize index, const InstanceTransform &transform) noexcept
{
    std::memcpy(instances.bytes.data() + index * sizeof(transform), &transform, sizeof(transform));
}

} // namespace

void GpuRenderer::setTransform(const gfx::TransformUBO &ubo)
{
    if (ubo.view != _currentTransform.view || ubo.proj != _currentTransform.proj)
        _frameUniforms = {};
    _currentTransform = ubo;
}

void GpuRenderer::setLights(std::span<const gfx::Light> lights)
{
    IRenderer::setLights(lights);
    _frameUniforms = {};
}

const FrameUniforms *GpuRenderer::_scene()
{
    if (_frameUniforms.block)
        return &_frameUniforms;
    const u32 alignment = _backend->limits().uniformAlignment;
    const auto lightingAt = static_cast<u32>(alignUp(sizeof(CameraUniforms), alignment));
    const Slice slice = _backend->arena().allocate(lightingAt + sizeof(gfx::LightingUBO), alignment);
    if (!slice)
        return nullptr;
    const glm::mat4 &view = _currentTransform.view;
    //! The view matrix is rigid, so its inverse rotation undoes the translation.
    const CameraUniforms camera{_currentTransform.proj * view,
                                glm::vec4{-glm::transpose(glm::mat3{view}) * glm::vec3{view[3]}, 1.0f}};
    const gfx::LightingUBO lights = lighting();
    std::memcpy(slice.bytes.data(), &camera, sizeof(camera));
    std::memcpy(slice.bytes.data() + lightingAt, &lights, sizeof(lights));
    _frameUniforms = {slice.block, slice.offset, slice.offset + lightingAt};
    return &_frameUniforms;
}

Slice GpuRenderer::_allocateInstances(usize count)
{
    return _backend->arena().allocate(count * sizeof(InstanceTransform), sizeof(InstanceTransform));
}

void GpuRenderer::_pushDraw(const MeshRecord &mesh, TextureHandle texture, u32 material, const Slice &instances,
                            u32 first, u32 end)
{
    if (first == end)
        return;
    _draws.push_back({.vertices = mesh.vertexBuffer,
                      .indices = mesh.indexBuffer,
                      .texture = texture,
                      .material = material,
                      .count = mesh.indexCount,
                      .firstInstance = instances.offset / static_cast<u32>(sizeof(InstanceTransform)) + first,
                      .instances = end - first});
}

void GpuRenderer::drawMeshes(std::span<const DrawItem> items)
{
    AURA_FRAME_SCOPE(FramePhase::RecordScene);
    if (items.empty())
        return;
    bindMaterial(items.back().material);
    const FrameUniforms *frame = _state == State::InPass ? _scene() : nullptr;
    Slice instances = frame ? _allocateInstances(items.size()) : Slice{};
    if (!instances)
        return;

    _draws.clear();
    const Frustum frustum = viewFrustum();
    u32 written = 0;
    //! A run of items that differ only in where they stand is one draw, which draws its instances in order too:
    //! https://docs.vulkan.org/spec/latest/chapters/drawing.html#drawing-primitive-order
    for (usize at = 0; at < items.size();)
    {
        const DrawItem &lead = items[at];
        const MeshRecord *mesh = getMesh(lead.mesh);
        const u32 first = written;
        for (; at < items.size() && items[at].mesh == lead.mesh && items[at].material == lead.material; ++at)
            if (mesh && !culled(*mesh, items[at].model, frustum))
                writeInstance(instances, written++, instanceOf(items[at].model));
        if (first == written)
            continue;
        const Material *material = getMaterial(lead.material);
        _pushDraw(*mesh, _colour(material ? material->albedo : TextureHandle{}), _materialIndex(lead.material),
                  instances, first, written);
    }
    FrameArena::shrink(instances, written * sizeof(InstanceTransform));
    if (!_draws.empty())
        _backend->drawScene(*frame, *instances.block, _draws);
}

void GpuRenderer::drawMeshInstanced(MeshHandle handle, MaterialHandle material, std::span<const glm::mat4> models)
{
    AURA_FRAME_SCOPE(FramePhase::RecordScene);
    bindMaterial(material);
    const MeshRecord *mesh = getMesh(handle);
    const FrameUniforms *frame = _state == State::InPass && mesh && !models.empty() ? _scene() : nullptr;
    Slice instances = frame ? _allocateInstances(models.size()) : Slice{};
    if (!instances)
        return;
    const Frustum frustum = viewFrustum();
    u32 written = 0;
    for (const glm::mat4 &model : models)
        if (!culled(*mesh, model, frustum))
            writeInstance(instances, written++, instanceOf(model));
    FrameArena::shrink(instances, written * sizeof(InstanceTransform));
    _draws.clear();
    _pushDraw(*mesh, _colour(_currentTexture), _materialIndex(material), instances, 0, written);
    if (!_draws.empty())
        _backend->drawScene(*frame, *instances.block, _draws);
}

void GpuRenderer::drawMeshInstancedIndirect(MeshHandle handle, MaterialHandle material, BufferHandle instances,
                                            BufferHandle arguments, usize argumentOffset)
{
    AURA_FRAME_SCOPE(FramePhase::RecordScene);
    const MeshRecord *mesh = getMesh(handle);
    const usize *argumentBytes = _buffers.find(arguments);
    if (_state != State::InPass || !mesh || !_buffers.find(instances) || !argumentBytes || argumentOffset % 4 != 0 ||
        argumentOffset + sizeof(DrawIndexedIndirect) > *argumentBytes)
        return;
    bindMaterial(material);
    if (const FrameUniforms *frame = _scene())
        _backend->drawSceneIndirect(*frame, instances,
                                    {.vertices = mesh->vertexBuffer,
                                     .indices = mesh->indexBuffer,
                                     .texture = _colour(_currentTexture),
                                     .material = _materialIndex(material),
                                     .count = mesh->indexCount},
                                    arguments, argumentOffset);
}

void GpuRenderer::_drawBound(u32 count, IndexBufferHandle indices, u32 instanceCount)
{
    if (_state != State::InPass || !_vertexCounts.find(_currentVertexBuffer) || count == 0 || instanceCount == 0)
        return;
    const FrameUniforms *frame = _scene();
    const Slice instances = frame ? _allocateInstances(instanceCount) : Slice{};
    if (!instances)
        return;
    const InstanceTransform transform = instanceOf(_currentTransform.model);
    for (u32 i = 0; i < instanceCount; ++i)
        writeInstance(instances, i, transform);
    const SceneDraw draw{.vertices = _currentVertexBuffer,
                         .indices = indices,
                         .texture = _colour(_currentTexture),
                         .material = _materialIndex(_currentMaterialHandle),
                         .count = count,
                         .firstInstance = instances.offset / static_cast<u32>(sizeof(InstanceTransform)),
                         .instances = instanceCount};
    _backend->drawScene(*frame, *instances.block, {&draw, 1});
}

void GpuRenderer::drawIndexed(u32 indexCount, u32 instanceCount)
{
    if (const u32 *indices = _indexCounts.find(_currentIndexBuffer))
        _drawBound(std::min(indexCount, *indices), _currentIndexBuffer, instanceCount);
}

void GpuRenderer::draw(u32 vertexCount, u32 instanceCount)
{
    if (const u32 *vertices = _vertexCounts.find(_currentVertexBuffer))
        _drawBound(std::min(vertexCount, *vertices), {}, instanceCount);
}

void GpuRenderer::drawBatch(std::span<const gfx::BatchVertex> vertices, std::span<const u32> indices,
                            TextureHandle texture, gfx::BatchSpace space)
{
    AURA_FRAME_SCOPE(space == gfx::BatchSpace::Screen ? FramePhase::RecordOverlay : FramePhase::RecordScene);
    if (_state != State::InPass || vertices.empty() || indices.empty())
        return;
    FrameArena &arena = _backend->arena();
    const BatchDraw draw{.vertices = arena.store(std::as_bytes(vertices), sizeof(gfx::BatchVertex)),
                         .indices = arena.store(std::as_bytes(indices), sizeof(u32)),
                         .transform = batchTransform(space),
                         .texture = _colour(texture),
                         .count = static_cast<u32>(indices.size())};
    if (draw.vertices && draw.indices)
        _backend->drawBatch(draw);
}

std::span<gfx::Quad> GpuRenderer::allocateQuads(usize count)
{
    //! The arena lives from beginFrame() to submit(); outside that the base's scratch is copied by drawQuads().
    if (_state != State::Recording && _state != State::InPass)
        return IRenderer::allocateQuads(count);
    //! At a whole Quad from the block's start, so the backend addresses it by firstInstance alone.
    const Slice slice = _backend->arena().allocate(count * sizeof(gfx::Quad), sizeof(gfx::Quad));
    if (!slice)
        return IRenderer::allocateQuads(count);
    //! Quad is an implicit-lifetime type, so the mapped bytes hold Quads once written:
    //! https://eel.is/c++draft/intro.object#10
    return {reinterpret_cast<gfx::Quad *>(slice.bytes.data()), count};
}

Slice GpuRenderer::_quadSlice(std::span<const gfx::Quad> quads)
{
    //! Quads from allocateQuads() already lie in a block: drawn where they are, they cost no copy. Anything else, or a
    //! span that does not start on a whole Quad, is copied in.
    const auto bytes = std::as_bytes(quads);
    //! std::less_equal: a total order even over pointers into different objects.
    //! https://eel.is/c++draft/comparisons.general#2
    const std::less_equal<const std::byte *> notAfter;
    for (const std::unique_ptr<ArenaBlock> &block : _backend->arena().blocks())
    {
        const std::byte *base = block->bytes.data();
        if (!notAfter(base, bytes.data()) || !notAfter(bytes.data() + bytes.size(), base + block->used))
            continue;
        const auto offset = static_cast<usize>(bytes.data() - base);
        if (offset % sizeof(gfx::Quad) != 0)
            break;
        return {block.get(), static_cast<u32>(offset), block->bytes.subspan(offset, bytes.size())};
    }
    return _backend->arena().store(bytes, sizeof(gfx::Quad));
}

void GpuRenderer::drawQuads(std::span<const gfx::Quad> quads, TextureHandle texture, gfx::BatchSpace space)
{
    AURA_FRAME_SCOPE(space == gfx::BatchSpace::Screen ? FramePhase::RecordOverlay : FramePhase::RecordScene);
    if (_state != State::InPass || quads.empty())
        return;
    const QuadDraw draw{.quads = _quadSlice(quads),
                        .transform = batchTransform(space),
                        .texture = _colour(texture),
                        .count = static_cast<u32>(quads.size())};
    if (draw.quads)
        _backend->drawQuads(draw);
}

Slice GpuRenderer::_constants(std::span<const std::byte> given, usize bytes)
{
    const Slice slice = _backend->arena().allocate(bytes, _backend->limits().uniformAlignment);
    if (slice)
    {
        std::ranges::copy(given, slice.bytes.begin());
        std::ranges::fill(slice.bytes.subspan(given.size()), std::byte{0});
    }
    return slice;
}

void GpuRenderer::drawPipeline(const PipelineDraw &draw)
{
    AURA_FRAME_SCOPE(FramePhase::RecordScene);
    const Pipeline *pipeline = _pipelines.find(draw.pipeline);
    if (_state != State::InPass || !pipeline)
        return;
    if (draw.constants.size() > pipeline->constantBytes)
    {
        INK_ERROR << "drawPipeline: given " << draw.constants.size() << " bytes of constants; the pipeline has "
                  << pipeline->constantBytes;
        return;
    }
    for (u32 i = 0; i < pipeline->buffers; ++i)
        if (i >= draw.buffers.size() || !_buffers.find(draw.buffers[i]))
        {
            INK_ERROR << "drawPipeline: needs buffer " << i << " (createBuffer)";
            return;
        }

    PipelineCall call{.pipeline = draw.pipeline, .count = draw.vertexCount, .instances = draw.instanceCount};
    if (pipeline->input == VertexInput::Mesh)
    {
        const MeshRecord *mesh = getMesh(draw.mesh);
        if (!mesh)
            return;
        call.vertices = mesh->vertexBuffer;
        call.indices = mesh->indexBuffer;
        call.count = mesh->indexCount;
    }
    //! A block even for a pipeline without constants, so that every pipeline binds the same way.
    call.constants = _constants(draw.constants, std::max(pipeline->constantBytes, 16u));
    if (!call.constants)
        return;

    _boundTextures.clear();
    for (u32 i = 0; i < pipeline->textures; ++i)
    {
        const bool depth = i < 32 && (pipeline->depthTextures >> i & 1u) != 0;
        const TextureHandle given = i < draw.textures.size() ? draw.textures[i] : TextureHandle{};
        const Texture *texture = _textures.find(given);
        const bool fits = texture && (texture->format == TextureFormat::Depth) == depth;
        if (texture && !fits && !std::exchange(_warnedDepthTexture, true))
            INK_WARN << "drawPipeline: tex" << i
                     << (depth ? " takes a depth map (PipelineDesc::depthTextures)"
                               : " was given a depth map but is not in PipelineDesc::depthTextures");
        _boundTextures.push_back(fits ? given : depth ? _farDepth : _white);
    }
    call.textures = _boundTextures;
    call.buffers = draw.buffers.first(pipeline->buffers);
    _backend->drawPipeline(call);
}

void GpuRenderer::dispatch(ComputeHandle kernel, std::span<const BufferHandle> buffers, glm::uvec3 groups,
                           std::span<const std::byte> constants)
{
    ensureFrame();
    AURA_FRAME_SCOPE(FramePhase::RecordScene);
    const u32 *count = _kernels.find(kernel);
    if (_state != State::Recording || !count || buffers.size() < *count || constants.size() > kComputeConstantBytes)
        return;
    buffers = buffers.first(*count);
    if (!std::ranges::all_of(buffers,
                             [&](BufferHandle buffer)
                             {
                                 return _buffers.find(buffer) != nullptr;
                             }))
        return;
    if (const Slice block = _constants(constants, kComputeConstantBytes))
        _backend->dispatch({kernel, buffers, block, groups});
}

} // namespace gpu
} // namespace aura3d
