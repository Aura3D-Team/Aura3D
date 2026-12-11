#include "aura/Renderer/WebGPU/WebGpuRenderer.h"

#include <algorithm>
#include <array>
#include <cstring>

#include "aura/Core/AuraException/AuraException.h"
#include "aura/Core/AuraMath.h"
#include "aura/Core/Profiling/FrameProfiler.h"
#include "aura/aura.h"

namespace aura3d
{
namespace webgpu
{

namespace
{

//! Camera of wgpu_shader3d.wgsl.
struct CameraUniforms
{
    glm::mat4 viewProj;
    glm::vec4 position;
};

} // namespace

WebGpuRenderer::WebGpuRenderer(const wma::WindowDetails &windowDetails) : IRenderer(windowDetails)
{
    INK_INFO << "Renderer - WEBGPU";
}

WebGpuRenderer::~WebGpuRenderer()
{
    cleanup();
}

void WebGpuRenderer::initialize(AuraSettings *settings, const JobSystem *)
{
    if (_isInitialized)
        return;
    if (!settings)
        throw AuraException("WebGpuRenderer: settings are null");

    _presentMode = settings->presentMode();
    _createWindow(settings->windowTitle(), settings->windowBackend());
    if (!_windowManagerApi->waitUntilWindowReady())
        throw AuraException("WebGpuRenderer: the window never became ready for a surface");
    _device = std::make_unique<WgpuDevice>(nativeWindowOf(*_windowManagerApi));
    _surface = std::make_unique<WgpuSurface>(_device->instance(), *_windowManagerApi);
    _device->open(_surface->get());

    _arena = std::make_unique<WgpuFrameArena>(*_device);
    _textures = std::make_unique<WgpuTextureStore>(*_device);
    _pipelines = std::make_unique<WgpuPipelines>(*_device);
    constexpr WGPUShaderStage kDrawStages = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    _constantLayout = createBindGroupLayout(*_device, std::array{uniformEntry(0, kDrawStages, 0, true)});
    _kernelConstantLayout =
        createBindGroupLayout(*_device, std::array{uniformEntry(0, WGPUShaderStage_Compute, 0, true)});

    //! The standard has 1 and 4 samples, nothing between or above: https://www.w3.org/TR/webgpu/#texture-creation
    _windowFormats.samples = settings->get(setting::rendererMsaa) >= 4 ? 4 : 1;
    _windowFormats.depth = true;
    _configureSurface();
    if (!_pipelines->find(_windowFormats))
        throw AuraException("WebGpuRenderer: the device rejected the built-in pipelines");

    _whiteTexture = createSolidColorTexture(255, 255, 255, 255);
    _farDepthTexture = _textures->createAttachment(1, 1, TextureFormat::Depth);
    if (!isValidHandle(_whiteTexture) || !isValidHandle(_farDepthTexture))
        throw AuraException("WebGpuRenderer: the device has no memory for a texture");

    _isInitialized = true;
    INK_INFO << "WebGPU renderer initialized (" << _windowSize.x << "x" << _windowSize.y << " px, "
             << _windowFormats.samples << "x MSAA)";
}

void WebGpuRenderer::_createWindow(const std::string &title, wma::WindowBackend backend)
{
    const wma::GraphicsAPI api = windowApiFor(backend);
    wma::WindowDetails details = _windowDetails;
    //! The surface paces presents; a software window asked for vsync would be paced by wma on top.
    if (api == wma::GraphicsAPI::CPU)
        details.vsync = false;
    _windowManagerApi = makeWindow(backend, details, api);
    _windowManagerApi->createWindow(title.c_str());
}

void WebGpuRenderer::_configureSurface()
{
    _surface->configure(*_device, _presentMode, _windowManagerApi->transparentFramebuffer());
    _windowFormats.colour = _surface->format();
    _createWindowAttachments();
}

WebGpuRenderer::Attachment WebGpuRenderer::_createAttachment(glm::uvec2 size, WGPUTextureFormat format,
                                                             u32 samples) const
{
    WGPUTextureDescriptor descriptor = WGPU_TEXTURE_DESCRIPTOR_INIT;
    descriptor.label = text("Aura3D attachment");
    descriptor.usage = WGPUTextureUsage_RenderAttachment;
    descriptor.dimension = WGPUTextureDimension_2D;
    descriptor.size = {size.x, size.y, 1};
    descriptor.format = format;
    descriptor.mipLevelCount = 1;
    descriptor.sampleCount = samples;
    Attachment attachment;
    attachment.texture = Ref{wgpuDeviceCreateTexture(_device->device(), &descriptor)};
    if (attachment.texture)
        attachment.view = Ref{wgpuTextureCreateView(attachment.texture.get(), nullptr)};
    return attachment;
}

void WebGpuRenderer::_createWindowAttachments()
{
    _windowSize = _surface->size();
    _windowDepth = _createAttachment(_windowSize, kDepthFormat, _windowFormats.samples);
    _windowColour = _windowFormats.samples > 1
                        ? _createAttachment(_windowSize, _windowFormats.colour, _windowFormats.samples)
                        : Attachment{};
}

void WebGpuRenderer::handleWindowChanges()
{
    if (!_surface)
        return;
    _surface->resize();
    if (_surface->size() != _windowSize)
        _createWindowAttachments();
}

bool WebGpuRenderer::_readyWindow()
{
    wma::WindowFlags *flags = _windowManagerApi->getWindowFlags();
    if (flags->surfaceLost)
    {
        //! Cleared only once there is a surface again; until then each frame tries anew.
        if (!_windowManagerApi->waitUntilWindowReady())
            return false;
        try
        {
            _surface.reset();
            _surface = std::make_unique<WgpuSurface>(_device->instance(), *_windowManagerApi);
            _configureSurface();
        }
        catch (const AuraException &error)
        {
            INK_ERROR << "WebGpuRenderer: no surface yet, trying again: " << error.what();
            return false;
        }
        flags->surfaceLost = false;
    }
    if (consumeResize())
        handleWindowChanges();
    return _surface != nullptr;
}

void WebGpuRenderer::cleanup()
{
    if (!_isInitialized && !_windowManagerApi)
        return;
    //! Possibly mid-frame, from an input callback: what was recorded is dropped, never submitted.
    _pass.open(nullptr);
    _encoder.reset();
    _recordState = RecordState::Idle;
    if (_surface)
        _surface->discard();
    if (_device && _device->device())
        _device->waitIdle();

    clearSharedResources();
    _currentVertexBuffer = {};
    _currentIndexBuffer = {};
    _currentTexture = {};
    _currentMaterialHandle = {};

    _passPipelines = nullptr;
    _frameUniforms = {};
    _materialGroups.clear();
    _textureGroups.clear();
    _customPipelines.clear();
    _kernels.clear();
    _buffers.clear();
    _renderTargets.clear();
    _indexBuffers.clear();
    _vertexBuffers.clear();
    _windowColour = {};
    _windowDepth = {};
    _constantLayout.reset();
    _kernelConstantLayout.reset();
    _whiteTexture = {};
    _farDepthTexture = {};
#ifdef AURA_PROFILE_FRAME
    _timestamps.reset();
#endif
    _pipelines.reset();
    _textures.reset();
    _arena.reset();
    //! The surface goes before the window it shows in, and before the instance that made it.
    _surface.reset();
    _device.reset();
    _windowManagerApi.reset();
    _isInitialized = false;
}

RendererCaps WebGpuRenderer::caps() const noexcept
{
    return RendererCaps::Pbr | RendererCaps::Instancing | RendererCaps::RenderTargets | RendererCaps::Compute |
           RendererCaps::CustomPipelines;
}

bool WebGpuRenderer::reloadShaders(const std::filesystem::path &directory)
{
    return _isInitialized && _recordState == RecordState::Idle && _pipelines->reload(directory / "webgpu");
}

// Geometry and textures

VertexBufferHandle WebGpuRenderer::createVertexBuffer(std::vector<gfx::Vertex3D> &&vertices)
{
    if (!_device || vertices.empty())
        return {};
    const std::vector<gfx::Vertex3D> owned = std::move(vertices);
    Ref<WGPUBuffer> buffer =
        _device->createBuffer("Aura3D vertices", owned.size() * sizeof(gfx::Vertex3D),
                              WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst, std::as_bytes(std::span{owned}));
    if (!buffer)
        return {};
    _vertexBuffers.push_back({std::move(buffer), static_cast<u32>(owned.size())});
    return VertexBufferHandle{static_cast<u32>(_vertexBuffers.size())};
}

template <typename Index>
IndexBufferHandle WebGpuRenderer::_createIndexBuffer(const std::vector<Index> &indices, WGPUIndexFormat format)
{
    if (!_device || indices.empty())
        return {};
    Ref<WGPUBuffer> buffer = _device->createBuffer("Aura3D indices", indices.size() * sizeof(Index),
                                                   WGPUBufferUsage_Index, std::as_bytes(std::span{indices}));
    if (!buffer)
        return {};
    _indexBuffers.push_back({std::move(buffer), format, static_cast<u32>(indices.size())});
    return IndexBufferHandle{static_cast<u32>(_indexBuffers.size())};
}

IndexBufferHandle WebGpuRenderer::createIndexBuffer(std::vector<u16> &&indices)
{
    return _createIndexBuffer(std::vector{std::move(indices)}, WGPUIndexFormat_Uint16);
}

IndexBufferHandle WebGpuRenderer::createIndexBuffer(std::vector<u32> &&indices)
{
    return _createIndexBuffer(std::vector{std::move(indices)}, WGPUIndexFormat_Uint32);
}

bool WebGpuRenderer::_updateVertexBuffer(VertexBufferHandle handle, std::span<const gfx::Vertex3D> vertices)
{
    //! A copy between passes, so draws recorded earlier in this frame still see the old vertices.
    const VertexBuffer *target = _vertexBuffer(handle);
    if (!target || _recordState != RecordState::Recording || vertices.size() > target->count)
        return false;
    const WgpuFrameArena::Slice staged = _arena->store(std::as_bytes(vertices), 4);
    if (!staged)
        return false;
    wgpuCommandEncoderCopyBufferToBuffer(_encoder.get(), staged.buffer(), staged.offset, target->buffer.get(), 0,
                                         vertices.size_bytes());
    return true;
}

const WebGpuRenderer::VertexBuffer *WebGpuRenderer::_vertexBuffer(VertexBufferHandle handle) const noexcept
{
    return isValidHandle(handle) && handle.value() <= _vertexBuffers.size() ? &_vertexBuffers[handle.value() - 1]
                                                                            : nullptr;
}

const WebGpuRenderer::IndexBuffer *WebGpuRenderer::_indexBuffer(IndexBufferHandle handle) const noexcept
{
    return isValidHandle(handle) && handle.value() <= _indexBuffers.size() ? &_indexBuffers[handle.value() - 1]
                                                                           : nullptr;
}

TextureHandle WebGpuRenderer::createTexture(const TextureDesc &desc, std::span<const std::byte> pixels)
{
    return _textures && !pixels.empty() ? _textures->create(desc, pixels) : TextureHandle{};
}

TextureHandle WebGpuRenderer::createTextureFromPixels(const u8 *rgbaPixels, u32 width, u32 height)
{
    if (!rgbaPixels)
        return {};
    return createTexture({.width = width, .height = height, .format = TextureFormat::Rgba8Unorm, .mipmaps = false},
                         std::as_bytes(std::span{rgbaPixels, static_cast<usize>(width) * height * 4}));
}

TextureHandle WebGpuRenderer::createDynamicTexture(u32 width, u32 height)
{
    if (!_textures)
        return {};
    return _textures->create({.width = width, .height = height, .format = TextureFormat::Rgba8Unorm, .mipmaps = false},
                             {});
}

void WebGpuRenderer::updateTextureRegion(TextureHandle handle, u32 x, u32 y, u32 width, u32 height,
                                         const u8 *rgbaPixels)
{
    if (_textures)
        (void)_textures->updateRegion(handle, x, y, width, height, rgbaPixels);
}

const WgpuTextureStore::Entry &WebGpuRenderer::_colourTexture(TextureHandle handle)
{
    const WgpuTextureStore::Entry *entry = _textures->find(handle);
    if (entry && entry->format == TextureFormat::Depth && !std::exchange(_warnedDepthTexture, true))
        INK_WARN << "WebGpuRenderer: the built-in shaders cannot sample a depth map, so it shows white; read it in a "
                    "pipeline of your own (PipelineDesc::depthTextures)";
    return entry && entry->format != TextureFormat::Depth ? *entry : *_textures->find(_whiteTexture);
}

// The frame

IRenderer::FrameReach WebGpuRenderer::_acquireFrame()
{
    _recordState = RecordState::Idle;
    if (!_isInitialized || _device->lost())
        return FrameReach::None;
    const bool window = windowShowable() && _readyWindow();
    _encoder = Ref{wgpuDeviceCreateCommandEncoder(_device->device(), nullptr)};
    if (!_encoder)
        return FrameReach::None;
#ifdef AURA_PROFILE_FRAME
    if (_gpuTimingEnabled && !_timestamps && _device->has(WGPUFeatureName_TimestampQuery))
        _timestamps = std::make_unique<WgpuTimestamps>(*_device);
#endif
    _recordState = RecordState::Recording;
    _windowPassRecorded = false;
    return window ? FrameReach::WindowReady : FrameReach::Offscreen;
}

bool WebGpuRenderer::_acquireWindowTarget()
{
    if (_recordState != RecordState::Recording || !_surface)
        return false;
    AURA_FRAME_SCOPE(FramePhase::Acquire);
    if (!_surface->acquire())
        return false;
    //! An outdated surface came back at another size.
    if (_surface->size() != _windowSize)
        _createWindowAttachments();
    return true;
}

void WebGpuRenderer::_openRenderPass()
{
    if (!_surface || !_surface->view())
        return;
    const bool multisampled = _windowFormats.samples > 1;
    (void)_openPass({.colour = multisampled ? _windowColour.view.get() : _surface->view(),
                     .resolve = multisampled ? _surface->view() : nullptr,
                     .depth = _windowDepth.view.get(),
                     .formats = _windowFormats,
                     .size = _windowSize});
    _windowPassRecorded = true;
}

bool WebGpuRenderer::_openPass(const PassTarget &target)
{
    AURA_FRAME_SCOPE(FramePhase::BeginPass);
    //! cleanup() can run mid-frame, leaving nothing to record into.
    if (_recordState != RecordState::Recording)
        return false;

    WGPURenderPassColorAttachment colour = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    colour.view = target.colour;
    colour.resolveTarget = target.resolve;
    colour.loadOp = WGPULoadOp_Clear;
    //! What was resolved, and a depth nobody samples, need never reach memory on a tiled GPU.
    colour.storeOp = target.resolve ? WGPUStoreOp_Discard : WGPUStoreOp_Store;
    colour.clearValue = {static_cast<f64>(_clearR), static_cast<f64>(_clearG), static_cast<f64>(_clearB),
                         static_cast<f64>(_clearA)};
    WGPURenderPassDepthStencilAttachment depth = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    depth.view = target.depth;
    depth.depthLoadOp = WGPULoadOp_Clear;
    depth.depthStoreOp = target.keepDepth ? WGPUStoreOp_Store : WGPUStoreOp_Discard;
    depth.depthClearValue = 1.0f;

    WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    descriptor.colorAttachments = &colour;
    descriptor.colorAttachmentCount = target.colour ? 1 : 0;
    descriptor.depthStencilAttachment = target.depth ? &depth : nullptr;
#ifdef AURA_PROFILE_FRAME
    if (_gpuTimingEnabled && _timestamps)
        descriptor.timestampWrites = _timestamps->nextPass();
#endif
    _pass.open(wgpuCommandEncoderBeginRenderPass(_encoder.get(), &descriptor));
    if (!_pass)
        return false;
    _passPipelines = _pipelines->find(target.formats);
    _passFormats = target.formats;
    _passSize = target.size;
    _recordState = RecordState::InPass;
    return true;
}

void WebGpuRenderer::endRenderPass()
{
    AURA_FRAME_SCOPE(FramePhase::EndPass);
    if (_recordState != RecordState::InPass)
        return;
    _pass.close();
    _passPipelines = nullptr;
    _recordState = RecordState::Recording;
}

bool WebGpuRenderer::_presentFrame()
{
    if (_recordState == RecordState::InPass)
        endRenderPass();
    if (_recordState != RecordState::Recording)
        return false;

    const bool presents = frameBegun() && _surface && _surface->view();
    //! An acquired image is shown whatever it holds, so one nobody drew into is at least cleared.
    if (presents && !_windowPassRecorded)
    {
        _openRenderPass();
        endRenderPass();
    }
    {
        AURA_FRAME_SCOPE(FramePhase::Submit);
#ifdef AURA_PROFILE_FRAME
        if (_timestamps)
            _timestamps->resolve(_encoder.get());
#endif
        const Ref commands{wgpuCommandEncoderFinish(_encoder.get(), nullptr)};
        _encoder.reset();
        _arena->flush();
        if (commands)
            _device->submitFrame(commands.get());
        _arena->reset();
        _frameUniforms = {};
#ifdef AURA_PROFILE_FRAME
        if (_timestamps)
        {
            _timestamps->submitted();
            if (const u64 resolved = _timestamps->resolved(); std::exchange(_timedFrames, resolved) != resolved)
                AURA_FRAME_GPU(static_cast<i64>(_timestamps->latest().frameMillis * 1.0e6));
        }
#endif
    }
    if (presents)
    {
        AURA_FRAME_SCOPE(FramePhase::Present);
        _surface->present();
        _windowManagerApi->framePresented(_surface->waitsForDisplay() ? wma::PresentPacing::Display
                                                                      : wma::PresentPacing::Free);
    }
    _recordState = RecordState::Idle;
    AURA_FRAME_END();
    return presents && !_device->lost();
}

#ifdef AURA_PROFILE_FRAME
GpuTimingStats WebGpuRenderer::gpuTiming() const noexcept
{
    return _gpuTimingEnabled && _timestamps ? _timestamps->latest() : GpuTimingStats{};
}
#endif

glm::uvec2 WebGpuRenderer::renderTargetSize() const noexcept
{
    return _recordState == RecordState::InPass ? _passSize : _windowSize;
}

// Drawing

void WebGpuRenderer::setTransform(const gfx::TransformUBO &ubo)
{
    if (ubo.view != _currentTransform.view || ubo.proj != _currentTransform.proj)
        _frameUniforms = {};
    _currentTransform = ubo;
}

void WebGpuRenderer::setLights(std::span<const gfx::Light> lights)
{
    IRenderer::setLights(lights);
    _frameUniforms = {};
}

Ref<WGPUBindGroup> WebGpuRenderer::_createBindGroup(WGPUBindGroupLayout layout,
                                                    std::span<const WGPUBindGroupEntry> entries) const
{
    WGPUBindGroupDescriptor descriptor = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    descriptor.layout = layout;
    descriptor.entries = entries.data();
    descriptor.entryCount = entries.size();
    return Ref{wgpuDeviceCreateBindGroup(_device->device(), &descriptor)};
}

WGPUBindGroup WebGpuRenderer::_blockGroup(WgpuFrameArena::Block &block, WGPUBindGroupLayout layout, u64 bytes) const
{
    //! A layout outlives every block, so its address names the group's kind; the size tells constants apart.
    const u64 key = reinterpret_cast<uintptr_t>(layout) * 31 + bytes;
    for (const auto &[made, group] : block.bindGroups)
        if (made == key)
            return group.get();
    std::array<WGPUBindGroupEntry, 2> entries{WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
    entries[0].buffer = block.buffer.get();
    entries[0].size = bytes;
    entries[1].binding = 1;
    entries[1].buffer = block.buffer.get();
    entries[1].size = sizeof(gfx::LightingUBO);
    const usize count = layout == _pipelines->layouts().frame.get() ? 2 : 1;
    return block.bindGroups.emplace_back(key, _createBindGroup(layout, std::span{entries}.first(count))).second.get();
}

WGPUBindGroup WebGpuRenderer::_materialGroup()
{
    const u32 albedo = isValidHandle(_currentTexture) ? _currentTexture.value() : 0;
    const u32 material = isValidHandle(_currentMaterialHandle) ? _currentMaterialHandle.value() : 0;
    MaterialGroup &made = _materialGroups[(u64{material} << 32U) | albedo];
    if (made.group)
        return made.group.get();

    const gfx::MaterialUniforms uniforms = materialUniforms(_currentMaterial);
    made.uniforms = _device->createBuffer("Aura3D material", sizeof(uniforms), WGPUBufferUsage_Uniform,
                                          std::as_bytes(std::span{&uniforms, 1}));
    std::array<WGPUBindGroupEntry, 9> entries;
    entries.fill(WGPU_BIND_GROUP_ENTRY_INIT);
    entries[0].buffer = made.uniforms.get();
    const std::array maps{_currentTexture, _currentMaterial.normalMap, _currentMaterial.metallicRoughness,
                          _currentMaterial.emissiveMap};
    for (u32 i = 0; i < maps.size(); ++i)
    {
        //! An absent map samples white, which its flag tells the shader to ignore.
        const WgpuTextureStore::Entry &texture = _colourTexture(maps[i]);
        entries[1 + i * 2].binding = 1 + i * 2;
        entries[1 + i * 2].textureView = texture.view.get();
        entries[2 + i * 2].binding = 2 + i * 2;
        entries[2 + i * 2].sampler = texture.sampler;
    }
    made.group = _createBindGroup(_pipelines->layouts().material.get(), entries);
    return made.group.get();
}

WGPUBindGroup WebGpuRenderer::_textureGroup(TextureHandle handle)
{
    Ref<WGPUBindGroup> &group = _textureGroups[isValidHandle(handle) ? handle.value() : 0];
    if (!group)
    {
        const WgpuTextureStore::Entry &texture = _colourTexture(handle);
        std::array<WGPUBindGroupEntry, 2> entries{WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
        entries[0].textureView = texture.view.get();
        entries[1].binding = 1;
        entries[1].sampler = texture.sampler;
        group = _createBindGroup(_pipelines->layouts().texture.get(), entries);
    }
    return group.get();
}

void WebGpuRenderer::_forgetTextureGroups()
{
    _materialGroups.clear();
    _textureGroups.clear();
    for (CustomPipeline &pipeline : _customPipelines)
        pipeline.textureGroups.clear();
}

bool WebGpuRenderer::_bindScene()
{
    if (_recordState != RecordState::InPass || !_passPipelines)
        return false;
    const u32 alignment = _device->limits().minUniformBufferOffsetAlignment;
    const u32 lightingAt = static_cast<u32>(alignUp(sizeof(CameraUniforms), alignment));
    if (!_frameUniforms)
    {
        _frameUniforms = _arena->allocate(lightingAt + sizeof(gfx::LightingUBO), alignment);
        if (!_frameUniforms)
            return false;
        const glm::mat4 &view = _currentTransform.view;
        //! The view matrix is rigid, so its inverse rotation undoes the translation.
        const CameraUniforms camera{_currentTransform.proj * view,
                                    glm::vec4{-glm::transpose(glm::mat3{view}) * glm::vec3{view[3]}, 1.0f}};
        const gfx::LightingUBO lights = lighting();
        std::memcpy(_frameUniforms.bytes.data(), &camera, sizeof(camera));
        std::memcpy(_frameUniforms.bytes.data() + lightingAt, &lights, sizeof(lights));
    }
    _pass.setPipeline(_passPipelines->scene.get());
    _pass.setGroup(0, _blockGroup(*_frameUniforms.block, _pipelines->layouts().frame.get(), sizeof(CameraUniforms)),
                   {_frameUniforms.offset, _frameUniforms.offset + lightingAt});
    _pass.setGroup(2, _materialGroup());
    return true;
}

WgpuFrameArena::Slice WebGpuRenderer::_allocateInstances(usize count)
{
    //! Whole records from the block's start: instance_index then counts them, with no offset to bind.
    return _arena->allocate(count * sizeof(InstanceTransform), sizeof(InstanceTransform));
}

void WebGpuRenderer::_bindInstances(const WgpuFrameArena::Slice &instances)
{
    _pass.setGroup(1, _blockGroup(*instances.block, _pipelines->layouts().instances.get(), WGPU_WHOLE_SIZE));
}

void WebGpuRenderer::drawIndexed(u32 indexCount, u32 instanceCount)
{
    const VertexBuffer *vertices = _vertexBuffer(_currentVertexBuffer);
    const IndexBuffer *indices = _indexBuffer(_currentIndexBuffer);
    if (!vertices || !indices || instanceCount == 0 || !_bindScene())
        return;
    WgpuFrameArena::Slice instances = _allocateInstances(instanceCount);
    if (!instances)
        return;
    const InstanceTransform transform{_currentTransform.model, glm::mat4{gfx::normalMatrixOf(_currentTransform.model)}};
    for (u32 i = 0; i < instanceCount; ++i)
        std::memcpy(instances.bytes.data() + i * sizeof(transform), &transform, sizeof(transform));
    _bindInstances(instances);
    _pass.setVertices(vertices->buffer.get());
    _pass.setIndices(indices->buffer.get(), indices->format);
    wgpuRenderPassEncoderDrawIndexed(_pass.get(), std::min(indexCount, indices->count), instanceCount, 0, 0,
                                     instances.offset / static_cast<u32>(sizeof(InstanceTransform)));
}

void WebGpuRenderer::draw(u32 vertexCount, u32 instanceCount)
{
    const VertexBuffer *vertices = _vertexBuffer(_currentVertexBuffer);
    if (!vertices || instanceCount == 0 || !_bindScene())
        return;
    WgpuFrameArena::Slice instances = _allocateInstances(instanceCount);
    if (!instances)
        return;
    const InstanceTransform transform{_currentTransform.model, glm::mat4{gfx::normalMatrixOf(_currentTransform.model)}};
    for (u32 i = 0; i < instanceCount; ++i)
        std::memcpy(instances.bytes.data() + i * sizeof(transform), &transform, sizeof(transform));
    _bindInstances(instances);
    _pass.setVertices(vertices->buffer.get());
    wgpuRenderPassEncoderDraw(_pass.get(), std::min(vertexCount, vertices->count), instanceCount, 0,
                              instances.offset / static_cast<u32>(sizeof(InstanceTransform)));
}

void WebGpuRenderer::drawMeshes(std::span<const DrawItem> items)
{
    AURA_FRAME_SCOPE(FramePhase::RecordScene);
    if (items.empty())
        return;
    WgpuFrameArena::Slice instances =
        _recordState == RecordState::InPass ? _allocateInstances(items.size()) : WgpuFrameArena::Slice{};
    if (!instances)
    {
        bindMaterial(items.back().material);
        return;
    }

    const Frustum frustum = viewFrustum();
    u32 written = 0;
    const u32 base = instances.offset / static_cast<u32>(sizeof(InstanceTransform));
    const auto flush = [&](const DrawItem &item, const MeshRecord &mesh, u32 first)
    {
        const VertexBuffer *vertices = _vertexBuffer(mesh.vertexBuffer);
        const IndexBuffer *indices = _indexBuffer(mesh.indexBuffer);
        bindMaterial(item.material);
        if (first == written || !vertices || !indices || !_bindScene())
            return;
        _bindInstances(instances);
        _pass.setVertices(vertices->buffer.get());
        _pass.setIndices(indices->buffer.get(), indices->format);
        wgpuRenderPassEncoderDrawIndexed(_pass.get(), indices->count, written - first, 0, 0, base + first);
    };

    //! A run of items that differ only in where they stand is one draw, which draws its instances in order too:
    //! https://www.w3.org/TR/webgpu/#primitive-assembly
    for (usize at = 0; at < items.size();)
    {
        const DrawItem &lead = items[at];
        const MeshRecord *mesh = getMesh(lead.mesh);
        const u32 first = written;
        for (; at < items.size() && items[at].mesh == lead.mesh && items[at].material == lead.material; ++at)
        {
            const glm::mat4 &model = items[at].model;
            if (!mesh || culled(*mesh, model, frustum))
                continue;
            const InstanceTransform transform{model, glm::mat4{gfx::normalMatrixOf(model)}};
            std::memcpy(instances.bytes.data() + written * sizeof(transform), &transform, sizeof(transform));
            ++written;
        }
        if (mesh)
            flush(lead, *mesh, first);
        else
            bindMaterial(lead.material);
    }
}

void WebGpuRenderer::drawMeshInstanced(MeshHandle mesh, MaterialHandle material, std::span<const glm::mat4> models)
{
    AURA_FRAME_SCOPE(FramePhase::RecordScene);
    bindMaterial(material);
    const MeshRecord *record = getMesh(mesh);
    const VertexBuffer *vertices = record ? _vertexBuffer(record->vertexBuffer) : nullptr;
    const IndexBuffer *indices = record ? _indexBuffer(record->indexBuffer) : nullptr;
    if (!vertices || !indices || models.empty() || !_bindScene())
        return;
    const WgpuFrameArena::Slice instances = _allocateInstances(models.size());
    if (!instances)
        return;
    const Frustum frustum = viewFrustum();
    u32 written = 0;
    for (const glm::mat4 &model : models)
    {
        if (culled(*record, model, frustum))
            continue;
        const InstanceTransform transform{model, glm::mat4{gfx::normalMatrixOf(model)}};
        std::memcpy(instances.bytes.data() + written * sizeof(transform), &transform, sizeof(transform));
        ++written;
    }
    if (written == 0)
        return;
    _bindInstances(instances);
    _pass.setVertices(vertices->buffer.get());
    _pass.setIndices(indices->buffer.get(), indices->format);
    wgpuRenderPassEncoderDrawIndexed(_pass.get(), indices->count, written, 0, 0,
                                     instances.offset / static_cast<u32>(sizeof(InstanceTransform)));
}

void WebGpuRenderer::drawBatch(std::span<const gfx::BatchVertex> vertices, std::span<const u32> indices,
                               TextureHandle texture, gfx::BatchSpace space)
{
    AURA_FRAME_SCOPE(space == gfx::BatchSpace::Screen ? FramePhase::RecordOverlay : FramePhase::RecordScene);
    if (_recordState != RecordState::InPass || !_passPipelines || vertices.empty() || indices.empty())
        return;
    const WgpuFrameArena::Slice vertexData = _arena->store(std::as_bytes(vertices), sizeof(gfx::BatchVertex));
    const WgpuFrameArena::Slice indexData = _arena->store(std::as_bytes(indices), sizeof(u32));
    const glm::mat4 transform = batchTransform(space);
    const WgpuFrameArena::Slice uniforms =
        _arena->store(std::as_bytes(std::span{&transform, 1}), _device->limits().minUniformBufferOffsetAlignment);
    if (!vertexData || !indexData || !uniforms)
        return;

    _pass.setPipeline(_passPipelines->batch.get());
    _pass.setGroup(0, _blockGroup(*uniforms.block, _pipelines->layouts().batch.get(), sizeof(transform)),
                   {uniforms.offset});
    _pass.setGroup(1, _textureGroup(texture));
    //! Bound once per block: each batch addresses its own slice by index, not by a binding of its own.
    _pass.setVertices(vertexData.buffer());
    _pass.setIndices(indexData.buffer(), WGPUIndexFormat_Uint32);
    wgpuRenderPassEncoderDrawIndexed(_pass.get(), static_cast<u32>(indices.size()), 1,
                                     indexData.offset / static_cast<u32>(sizeof(u32)),
                                     static_cast<i32>(vertexData.offset / sizeof(gfx::BatchVertex)), 0);
}

} // namespace webgpu
} // namespace aura3d
