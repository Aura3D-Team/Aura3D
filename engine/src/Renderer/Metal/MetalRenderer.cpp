#include "aura/Renderer/Metal/MetalRenderer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>

#include "aura/Core/AuraException/AuraException.h"
#include "aura/Core/AuraMath.h"
#include "aura/Core/Files.h"
#include "aura/Core/Profiling/FrameProfiler.h"
#include "aura/aura.h"

/*
 * This backend cannot work against a libwma without Metal support: no window
 * backend would honour wma::GraphicsAPI::Metal, so _createWindow() would throw on
 * every platform. Caught at compile time rather than as a runtime
 * GraphicsException on someone's Mac.
 *
 * Spelled as #if/#error rather than static_assert deliberately: an *older* wma
 * does not define WMA_HAS_METAL at all, and an undefined identifier inside a
 * static_assert is a hard error naming the macro rather than the problem.
 */
#if !defined(WMA_HAS_METAL) || !WMA_HAS_METAL
#error "AURA_ENABLE_METAL requires a libwma built with Metal support: an Apple \
target with the SDL3 or GLFW backend enabled. See WMA_HAS_METAL in \
wma::wma's compile definitions."
#endif

namespace aura3d
{
namespace mtl
{

MetalRenderer::MetalRenderer(const wma::WindowDetails &windowDetails) : IRenderer(windowDetails)
{
    INK_INFO << "Renderer - METAL";
}

MetalRenderer::~MetalRenderer()
{
    cleanup();
}

void MetalRenderer::initialize(AuraSettings *settings, const JobSystem *jobs)
{
    if (_isInitialized)
        return;

    //! Unused here: Metal's own frame-pacing semaphore (_frameSlots) already
    //! covers this backend's CPU/GPU overlap; nothing on its draw path wants
    //! a generic band dispatch.
    (void)jobs;

    if (!settings)
        throw AuraException("MetalRenderer: settings are null");

    _createWindow(settings->windowTitle().c_str(), settings->windowBackend());

    _frameSlots = std::make_shared<FrameSlots>(MTL_MAX_FRAMES_IN_FLIGHT);
#ifdef AURA_PROFILE_FRAME
    _gpuClock = std::make_shared<GpuClock>();
#endif
    _deviceManager = std::make_unique<MtlDeviceManager>();

    _layerManager = std::make_unique<MtlLayerManager>(_deviceManager->getDevice(), _windowManagerApi.get(),
                                                      VSyncModeSyncsToDisplay(settings->presentMode()));

    _drawableManager = std::make_unique<MtlDrawableManager>(_deviceManager->getDevice(), _layerManager.get());

    _shaderLibrary = std::make_unique<MtlShaderLibraryManager>(_deviceManager->getDevice());

    _bufferManager = std::make_unique<MtlBufferManager>(_deviceManager->getDevice(), _deviceManager->hasUnifiedMemory(),
                                                        _deviceManager->maxBufferLength());

    _vertexManager = std::make_unique<MtlVertexBufferManager>(_bufferManager.get());
    _indexManager = std::make_unique<MtlIndexBufferManager>(_bufferManager.get());
    _textureManager = std::make_unique<MtlTextureManager>(_deviceManager->getDevice());

    _createPipelines();

    /*
     * Created up front rather than lazily on the first untextured draw: it is 4
     * bytes, and doing it here keeps texture creation out of the encode path
     * entirely.
     */
    _fallbackTexture = createSolidColorTexture(255, 255, 255, 255);
    if (!isValidHandle(_fallbackTexture))
        throw AuraException("MetalRenderer: failed to create the fallback white texture");

    _isInitialized = true;
    INK_INFO << "Metal renderer initialized (" << _layerManager->getWidth() << "x" << _layerManager->getHeight()
             << " px, " << MTL_MAX_FRAMES_IN_FLIGHT << " frames in flight)";
}

void MetalRenderer::_createWindow(const char *title, const wma::WindowBackend &wBackend)
{
    /*
     * wma opens the window with a CAMetalLayer already hosted in the right kind
     * of view and refuses the request outright on a backend that has no route to
     * one -- so an unsupported window backend fails here, with wma's own
     * diagnostic, rather than surviving to confuse the renderer later.
     */
    _windowManagerApi = makeWindow(wBackend, _windowDetails, wma::GraphicsAPI::Metal);
    _windowManagerApi->createWindow(title);
}

void MetalRenderer::_createPipelines()
{
    _buildPipelines(kColorFormat, kDepthFormat, _scenePipeline, _batchPipeline, _quadPipeline, _instancedPipeline);
}

bool MetalRenderer::reloadShaders(const std::filesystem::path &directory)
{
    if (!_isInitialized || _recordState != RecordState::Idle)
        return false;
    //! Every .metal file in name order, one library, as cmake/EmbedShaderHeader.cmake builds it.
    std::vector<std::filesystem::path> files;
    std::error_code error;
    for (const auto &entry : std::filesystem::directory_iterator(directory / "metal", error))
        if (entry.path().extension() == ".metal")
            files.push_back(entry.path());
    std::ranges::sort(files);
    std::string source;
    for (const std::filesystem::path &file : files)
    {
        const auto bytes = readFileBytes(file);
        if (!bytes)
        {
            INK_ERROR << "MetalRenderer: cannot read " << file.string();
            return false;
        }
        source.append(reinterpret_cast<const char *>(bytes->data()), bytes->size());
        source.push_back('\n');
    }
    if (files.empty())
        return false;

    //! Everything is built from the new library before anything running is replaced.
    std::unique_ptr<MtlShaderLibraryManager> library;
    try
    {
        library = std::make_unique<MtlShaderLibraryManager>(_deviceManager->getDevice(), source);
    }
    catch (const std::exception &failure)
    {
        INK_ERROR << "MetalRenderer: shader reload failed, keeping the running shaders: " << failure.what();
        return false;
    }
    std::swap(library, _shaderLibrary);
    std::unique_ptr<MtlPipelineManager> scene, batch, quad, instanced;
    std::vector<std::array<std::unique_ptr<MtlPipelineManager>, 4>> targets(_targetPipelines.size());
    try
    {
        _buildPipelines(kColorFormat, kDepthFormat, scene, batch, quad, instanced);
        for (usize i = 0; i < targets.size(); ++i)
        {
            const MTL::PixelFormat depth = _targetPipelines[i].depth ? kDepthFormat : MTL::PixelFormatInvalid;
            _buildPipelines(_targetPipelines[i].colour, depth, targets[i][0], targets[i][1], targets[i][2],
                            targets[i][3]);
        }
    }
    catch (const std::exception &failure)
    {
        std::swap(library, _shaderLibrary);
        INK_ERROR << "MetalRenderer: shader reload failed, keeping the running shaders: " << failure.what();
        return false;
    }
    _scenePipeline = std::move(scene);
    _batchPipeline = std::move(batch);
    _quadPipeline = std::move(quad);
    _instancedPipeline = std::move(instanced);
    //! In place: render targets point at these entries.
    for (usize i = 0; i < targets.size(); ++i)
    {
        _targetPipelines[i].scene = std::move(targets[i][0]);
        _targetPipelines[i].batch = std::move(targets[i][1]);
        _targetPipelines[i].quad = std::move(targets[i][2]);
        _targetPipelines[i].instanced = std::move(targets[i][3]);
    }
    _activeScene = _activeBatch = _activeQuad = _activeInstanced = nullptr;
    _boundPipeline = nullptr;
    return true;
}

NS::SharedPtr<MTL::Texture> MetalRenderer::_newDepthTexture(u32 width, u32 height, MTL::TextureUsage usage) const
{
    NS::SharedPtr<MTL::TextureDescriptor> descriptor = adopt(MTL::TextureDescriptor::alloc()->init());
    descriptor->setTextureType(MTL::TextureType2D);
    descriptor->setPixelFormat(kDepthFormat);
    descriptor->setWidth(width);
    descriptor->setHeight(height);
    descriptor->setUsage(usage);
    descriptor->setStorageMode(MTL::StorageModePrivate);
    return adopt(_deviceManager->getDevice()->newTexture(descriptor.get()));
}

void MetalRenderer::_buildPipelines(MTL::PixelFormat colour, MTL::PixelFormat depth,
                                    std::unique_ptr<MtlPipelineManager> &scene,
                                    std::unique_ptr<MtlPipelineManager> &batch,
                                    std::unique_ptr<MtlPipelineManager> &quad,
                                    std::unique_ptr<MtlPipelineManager> &instanced) const
{
    MtlPipelineManager::Options sceneOptions;
    sceneOptions.vertexFunction = kVertexFunction3D;
    sceneOptions.fragmentFunction = kFragmentFunction3D;
    sceneOptions.state = PipelineState::DepthTest | PipelineState::DepthWrite | PipelineState::CullBackFaces;
    sceneOptions.label = "Aura3D scene 3D";
    sceneOptions.colorFormat = colour;
    sceneOptions.depthFormat = depth;
    scene = std::make_unique<MtlPipelineManager>(_deviceManager->getDevice(), *_shaderLibrary, sceneOptions);
    sceneOptions.vertexFunction = kVertexFunction3DInstanced;
    sceneOptions.label = "Aura3D scene 3D instanced";
    instanced = std::make_unique<MtlPipelineManager>(_deviceManager->getDevice(), *_shaderLibrary, sceneOptions);

    MtlPipelineManager::Options batchOptions;
    batchOptions.vertexFunction = kVertexFunctionBatch;
    batchOptions.fragmentFunction = kFragmentFunctionBatch;
    batchOptions.state = PipelineState::DepthTest | PipelineState::AlphaBlend;
    batchOptions.depthCompare = MTL::CompareFunctionLessEqual;
    batchOptions.label = "Aura3D batch";
    batchOptions.colorFormat = colour;
    batchOptions.depthFormat = depth;
    batch = std::make_unique<MtlPipelineManager>(_deviceManager->getDevice(), *_shaderLibrary, batchOptions);
    batchOptions.vertexFunction = kVertexFunctionQuad;
    batchOptions.label = "Aura3D quads";
    quad = std::make_unique<MtlPipelineManager>(_deviceManager->getDevice(), *_shaderLibrary, batchOptions);
}

MetalRenderer::TargetPipelines &MetalRenderer::_pipelinesFor(MTL::PixelFormat colour, bool depth)
{
    for (TargetPipelines &cached : _targetPipelines)
        if (cached.colour == colour && cached.depth == depth)
            return cached;
    TargetPipelines &built = _targetPipelines.emplace_back();
    built.colour = colour;
    built.depth = depth;
    _buildPipelines(colour, depth ? kDepthFormat : MTL::PixelFormatInvalid, built.scene, built.batch, built.quad,
                    built.instanced);
    return built;
}

RenderTargetHandle MetalRenderer::createRenderTarget(const RenderTargetDesc &desc)
{
    if (!_textureManager || !_shaderLibrary)
        return {};
    if (desc.format == TextureFormat::Depth)
    {
        INK_ERROR << "MetalRenderer: depth-only render targets are not supported yet";
        return {};
    }
    RenderTarget target;
    target.colour = _textureManager->createAttachment(desc.width, desc.height, desc.format);
    if (!isValidHandle(target.colour))
        return {};
    target.width = desc.width;
    target.height = desc.height;
    if (desc.depth)
    {
        target.depth = _newDepthTexture(desc.width, desc.height, MTL::TextureUsageRenderTarget);
        if (!target.depth)
            return {};
    }
    target.pipelines = &_pipelinesFor(_textureManager->resolve(target.colour)->pixelFormat(), desc.depth);
    _renderTargets.push_back(std::move(target));
    return RenderTargetHandle{static_cast<u32>(_renderTargets.size())};
}

glm::uvec2 MetalRenderer::targetSize(RenderTargetHandle target) const
{
    return isValidHandle(target) && target.value() <= _renderTargets.size()
               ? glm::uvec2{_renderTargets[target.value() - 1].width, _renderTargets[target.value() - 1].height}
               : glm::uvec2{0};
}

bool MetalRenderer::resizeRenderTarget(RenderTargetHandle handle, u32 width, u32 height)
{
    if (!_textureManager || !isValidHandle(handle) || handle.value() > _renderTargets.size() || width == 0 ||
        height == 0 || _recordState == RecordState::InPass)
        return false;
    RenderTarget &target = _renderTargets[handle.value() - 1];
    MTL::Texture *current = _textureManager->resolve(target.colour);
    if (!current)
        return false;
    const TextureFormat format = current->pixelFormat() == MTL::PixelFormatRGBA16Float  ? TextureFormat::Rgba16Float
                                 : current->pixelFormat() == MTL::PixelFormatRGBA8Unorm ? TextureFormat::Rgba8Unorm
                                                                                        : TextureFormat::Rgba8Srgb;
    if (!isValidHandle(_textureManager->createAttachment(width, height, format, target.colour)))
        return false;
    if (target.depth)
        target.depth = _newDepthTexture(width, height, MTL::TextureUsageRenderTarget);
    target.width = width;
    target.height = height;
    return !target.depth || target.depth->width() == width;
}

TextureHandle MetalRenderer::renderTargetTexture(RenderTargetHandle target) const
{
    return isValidHandle(target) && target.value() <= _renderTargets.size() ? _renderTargets[target.value() - 1].colour
                                                                            : TextureHandle{};
}

bool MetalRenderer::_openRenderPass(RenderTargetHandle target)
{
    AURA_FRAME_SCOPE(FramePhase::BeginPass);
    if (_recordState != RecordState::Recording || !isValidHandle(target) || target.value() > _renderTargets.size())
        return false;
    const RenderTarget &chosen = _renderTargets[target.value() - 1];

    NS::SharedPtr<MTL::RenderPassDescriptor> pass = adopt(MTL::RenderPassDescriptor::alloc()->init());
    MTL::RenderPassColorAttachmentDescriptor *colour = pass->colorAttachments()->object(0);
    colour->setTexture(_textureManager->resolve(chosen.colour));
    colour->setLoadAction(MTL::LoadActionClear);
    colour->setStoreAction(MTL::StoreActionStore);
    colour->setClearColor(MTL::ClearColor(static_cast<double>(_clearR), static_cast<double>(_clearG),
                                          static_cast<double>(_clearB), static_cast<double>(_clearA)));
    if (chosen.depth)
    {
        MTL::RenderPassDepthAttachmentDescriptor *depth = pass->depthAttachment();
        depth->setTexture(chosen.depth.get());
        depth->setLoadAction(MTL::LoadActionClear);
        depth->setStoreAction(MTL::StoreActionDontCare);
        depth->setClearDepth(1.0);
    }
    _encoder = _commandBuffer->renderCommandEncoder(pass.get());
    if (!_encoder)
    {
        INK_WARN << "MetalRenderer: failed to open a render target encoder";
        return false;
    }
    _activeScene = chosen.pipelines->scene.get();
    _activeBatch = chosen.pipelines->batch.get();
    _activeQuad = chosen.pipelines->quad.get();
    _activeInstanced = chosen.pipelines->instanced.get();
    _boundPipeline = nullptr;
    _usePipeline(_activeScene);
    _passColour = chosen.pipelines->colour;
    _passDepth = chosen.pipelines->depth;
    _passTarget = target.value();
    _recordState = RecordState::InPass;
    return true;
}

bool MetalRenderer::readPixels(RenderTargetHandle target, std::span<u8> rgba)
{
    if (!isValidHandle(target) || target.value() > _renderTargets.size() || !_textureManager)
        return false;
    const RenderTarget &chosen = _renderTargets[target.value() - 1];
    if (rgba.size() != static_cast<usize>(chosen.width) * chosen.height * 4)
        return false;
    MTL::Texture *texture = _textureManager->resolve(chosen.colour);
    const bool half = texture->pixelFormat() == MTL::PixelFormatRGBA16Float;
    const NS::UInteger rowBytes = static_cast<NS::UInteger>(chosen.width) * (half ? 8u : 4u);
    const NS::UInteger bytes = rowBytes * chosen.height;
    NS::SharedPtr<MTL::Buffer> readback =
        adopt(_deviceManager->getDevice()->newBuffer(bytes, MTL::ResourceStorageModeShared));
    if (!readback)
        return false;

    //! On the same queue as the frames, after them: waiting for this command buffer waits for those too.
    MTL::CommandBuffer *commands = _deviceManager->getCommandQueue()->commandBuffer();
    MTL::BlitCommandEncoder *blit = commands->blitCommandEncoder();
    blit->copyFromTexture(texture, 0, 0, MTL::Origin(0, 0, 0), MTL::Size(chosen.width, chosen.height, 1),
                          readback.get(), 0, rowBytes, bytes);
    blit->endEncoding();
    commands->commit();
    commands->waitUntilCompleted();

    const auto *source = static_cast<const u8 *>(readback->contents());
    if (!half)
    {
        std::memcpy(rgba.data(), source, rgba.size());
        return true;
    }
    for (usize i = 0; i < rgba.size(); ++i)
    {
        u16 value = 0;
        std::memcpy(&value, source + i * 2, sizeof(value));
        const f32 linear = halfToFloat(value);
        rgba[i] = linear > 0.0f ? static_cast<u8>(std::lround(std::min(linear, 1.0f) * 255.0f)) : u8{0};
    }
    return true;
}

void MetalRenderer::handleWindowChanges()
{
    if (!_layerManager || !_drawableManager)
        return;

    //! The depth attachment only needs rebuilding when the size actually moved,
    //! which is precisely what resizeToWindow() reports.
    if (_layerManager->resizeToWindow())
        _drawableManager->handleResize();
}

void MetalRenderer::cleanup()
{
    if (!_isInitialized && !_windowManagerApi)
        return;

    /*
     * cleanup() can run mid-frame: the ESC key action above calls it from inside
     * the window manager's event pump, which happens between beginFrame() and
     * endFrame(). This frame therefore has to be abandoned before anything else,
     * both to give its encoder an end and to hand back the frame slot it holds --
     * without which the drain below would wait on a permit only this thread could
     * release.
     */
    if (_recordState != RecordState::Idle)
    {
        if (_recordState == RecordState::InPass)
        {
            _encoder->endEncoding();
            _encoder = nullptr;
        }

        //! Dropped without commit: an uncommitted command buffer is simply
        //! released, and nothing this frame recorded needs to reach the screen.
        _commandBuffer = nullptr;
        _drawableManager->release();
        _framePool.reset();

        if (_frameSlots)
            _frameSlots->release();

        _recordState = RecordState::Idle;
    }

    /*
     * Wait for every committed frame to complete before tearing the device down.
     * Taking every permit can only succeed once each in-flight frame's completion
     * handler has run, which makes this the Metal equivalent of vkDeviceWaitIdle.
     */
    if (_frameSlots)
    {
        for (u32 slot = 0; slot < MTL_MAX_FRAMES_IN_FLIGHT; ++slot)
            _frameSlots->acquire();

        for (u32 slot = 0; slot < MTL_MAX_FRAMES_IN_FLIGHT; ++slot)
            _frameSlots->release();
    }

    clearSharedResources();

    for (u32 slot = 0; slot < MTL_MAX_FRAMES_IN_FLIGHT; ++slot)
    {
        _batchVertexBuffers[slot].reset();
        _batchIndexBuffers[slot].reset();
        _batchVertexCapacity[slot] = 0;
        _batchIndexCapacity[slot] = 0;
        _batchVertexUsed[slot] = 0;
        _batchIndexUsed[slot] = 0;
    }

    //! The texture pool dies with _textureManager, so drop the cached handle.
    _fallbackTexture = {};
    _currentVertexBuffer = {};
    _currentIndexBuffer = {};
    _currentTexture = {};

    /*
     * Reverse construction order: the pipelines and pools reference the device,
     * the drawable manager references the layer, and the layer references the
     * window that wma owns.
     */
    _activeScene = _activeBatch = _activeQuad = _activeInstanced = nullptr;
    _buffers.clear();
    _kernels.clear();
    _customPipelines.clear();
    _instancedPipeline.reset();
    _renderTargets.clear();
    _targetPipelines.clear();
    _quadPipeline.reset();
    _batchPipeline.reset();
    _scenePipeline.reset();
    _textureManager.reset();
    _indexManager.reset();
    _vertexManager.reset();
    _bufferManager.reset();
    _shaderLibrary.reset();
    _drawableManager.reset();
    _layerManager.reset();
    _deviceManager.reset();
    _frameSlots.reset();
    _windowManagerApi.reset();

    _currentFrame = 0;
    _isInitialized = false;
}

VertexBufferHandle MetalRenderer::createVertexBuffer(std::vector<gfx::Vertex3D> &&vertices)
{
    if (!_vertexManager)
        return {};

    /*
     * The rvalue reference cannot be honoured, and could not be by any Metal
     * backend: newBuffer() copies into device-visible memory it allocated
     * itself, so there is no way to adopt the vector's storage. The parameter
     * stays an rvalue reference because IRenderer's interface is shared with
     * backends that *can* take ownership (the software rasteriser keeps the
     * vector verbatim).
     */
    const std::vector<gfx::Vertex3D> owned = std::move(vertices);
    return _vertexManager->create(owned);
}

bool MetalRenderer::_updateVertexBuffer(VertexBufferHandle handle, std::span<const gfx::Vertex3D> vertices)
{
    //! A blit in this frame's command buffer, so no render encoder may be open; Metal orders it against
    //! earlier frames' reads of the buffer and this frame's.
    MTL::Buffer *target = _vertexManager ? _vertexManager->resolve(handle) : nullptr;
    if (!target || _recordState != RecordState::Recording || vertices.size_bytes() > target->length())
        return false;
    NS::SharedPtr<MTL::Buffer> staging = adopt(
        _deviceManager->getDevice()->newBuffer(vertices.data(), vertices.size_bytes(), MTL::ResourceStorageModeShared));
    if (!staging)
        return false;
    MTL::BlitCommandEncoder *blit = _commandBuffer->blitCommandEncoder();
    blit->copyFromBuffer(staging.get(), 0, target, 0, vertices.size_bytes());
    blit->endEncoding();
    return true;
}

IndexBufferHandle MetalRenderer::createIndexBuffer(std::vector<u16> &&indices)
{
    if (!_indexManager)
        return {};

    const std::vector<u16> owned = std::move(indices);
    return _indexManager->create(owned);
}

IndexBufferHandle MetalRenderer::createIndexBuffer(std::vector<u32> &&indices)
{
    if (!_indexManager)
        return {};

    const std::vector<u32> owned = std::move(indices);
    return _indexManager->create(owned);
}

TextureHandle MetalRenderer::createTexture(const TextureDesc &desc, std::span<const std::byte> pixels)
{
    if (!_textureManager || desc.format == TextureFormat::Depth)
        return {};
    return _textureManager->createTexture(desc, pixels, _deviceManager->getCommandQueue());
}

TextureHandle MetalRenderer::createTextureFromPixels(const u8 *rgbaPixels, u32 width, u32 height)
{
    if (!_textureManager)
        return {};

    return _textureManager->createFromPixels(rgbaPixels, width, height);
}

TextureHandle MetalRenderer::createDynamicTexture(u32 width, u32 height)
{
    if (!_textureManager)
        return {};

    return _textureManager->createDynamic(width, height);
}

TextureHandle MetalRenderer::createCoverageTexture(u32 width, u32 height)
{
    return _textureManager ? _textureManager->createCoverage(width, height) : TextureHandle{};
}

void MetalRenderer::updateCoverageTextureRegion(TextureHandle handle, u32 x, u32 y, u32 width, u32 height,
                                                const u8 *coverage)
{
    if (_textureManager)
        (void)_textureManager->updateCoverageRegion(handle, x, y, width, height, coverage);
}

void MetalRenderer::updateTextureRegion(TextureHandle handle, u32 x, u32 y, u32 width, u32 height, const u8 *rgbaPixels)
{
    if (!_textureManager)
        return;

    //! The manager logs whichever precondition failed; there is nothing further
    //! for the renderer to say about it.
    (void)_textureManager->updateRegion(handle, x, y, width, height, rgbaPixels);
}

IRenderer::FrameReach MetalRenderer::_acquireFrame()
{
    if (!_isInitialized)
        return FrameReach::None;

    _recordState = RecordState::Idle;

    //! IRenderer has already turned away a window with no surface (an iOS app in the background).
    if (windowShowable() && consumeResize())
        handleWindowChanges();

    /*
     * Take a frame slot before touching anything per-frame: this is what bounds
     * the CPU to MTL_MAX_FRAMES_IN_FLIGHT frames ahead of the GPU and what makes
     * the batch buffers at index _currentFrame safe to overwrite. This is
     * this backend's counterpart to Vulkan's fence wait -- a semaphore-style
     * throttle rather than a fence, but the same "block until the GPU has
     * caught up enough" cost, and scoped the same way so it is not silently
     * folded into `unscoped`.
     */
    {
        AURA_FRAME_SCOPE(FramePhase::WaitFence);
        _frameSlots->acquire();
    }

    //! Past the throttle, so this slot's batch buffers are the GPU's no
    //! longer and the frame's batches can start appending from the top again.
    _batchVertexUsed[_currentFrame] = 0;
    _batchIndexUsed[_currentFrame] = 0;

    _framePool.emplace();

    _commandBuffer = _deviceManager->getCommandQueue()->commandBuffer();
    if (!_commandBuffer)
    {
        INK_WARN << "MetalRenderer: the command queue produced no command buffer; skipping frame";
        _framePool.reset();
        _frameSlots->release();
        return FrameReach::None;
    }

    _recordState = RecordState::Recording;
    return windowShowable() ? FrameReach::WindowReady : FrameReach::Offscreen;
}

bool MetalRenderer::_acquireWindowTarget()
{
    //! At the window's pass rather than in _acquireFrame(): a frame that records only offscreen work holds no
    //! drawable, so it presents nothing and the window keeps what it shows.
    if (_recordState != RecordState::Recording || !_drawableManager)
        return false;
    AURA_FRAME_SCOPE(FramePhase::Acquire);
    //! No drawable is an ordinary condition (an occluded or minimised window): the frame keeps its offscreen work.
    return _drawableManager->acquire();
}

void MetalRenderer::_openRenderPass()
{
    AURA_FRAME_SCOPE(FramePhase::BeginPass);

    //! cleanup() can run mid-frame (the ESC key action calls it), which drops the
    //! managers while the application's frame callback is still executing.
    if (_recordState != RecordState::Recording || !_drawableManager)
        return;

    MTL::RenderPassDescriptor *pass = _drawableManager->buildRenderPass(_clearR, _clearG, _clearB, _clearA);

    if (!pass)
        return;

    _encoder = _commandBuffer->renderCommandEncoder(pass);
    if (!_encoder)
    {
        INK_WARN << "MetalRenderer: failed to open a render command encoder";
        return;
    }

    /*
     * The scene pipeline is bound up front so an application that draws 3D
     * without an intervening batch needs no bind of its own. drawBatch() and
     * _bindDrawState() switch pipelines only when the draw kind changes, so a
     * run of batches binds once.
     *
     * No setViewport() call: Metal's default viewport is the whole attachment
     * with a [0,1] depth range, which is exactly what is wanted. Vulkan needs an
     * explicit one only because it flips Y through a negative height there.
     */
    _activeScene = _scenePipeline.get();
    _activeBatch = _batchPipeline.get();
    _activeQuad = _quadPipeline.get();
    _activeInstanced = _instancedPipeline.get();
    _boundPipeline = nullptr;
    _usePipeline(_activeScene);
    _passColour = kColorFormat;
    _passDepth = true;
    _passTarget = 0;
    _recordState = RecordState::InPass;
}

void MetalRenderer::endRenderPass()
{
    AURA_FRAME_SCOPE(FramePhase::EndPass);

    if (_recordState != RecordState::InPass)
        return;

    _encoder->endEncoding();
    _encoder = nullptr;
    _recordState = RecordState::Recording;
}

#ifdef AURA_PROFILE_FRAME
GpuTimingStats MetalRenderer::gpuTiming() const noexcept
{
    if (!_gpuTimingEnabled || !_gpuClock)
        return {};

    GpuTimingStats timing;
    timing.available = _gpuClock->resolved.load(std::memory_order_acquire) > 0;
    timing.frameMillis = static_cast<f64>(_gpuClock->frameNanos.load(std::memory_order_relaxed)) / 1.0e6;
    timing.droppedSamples = _gpuClock->dropped.load(std::memory_order_relaxed);

    return timing;
}
#endif

bool MetalRenderer::_presentFrame()
{
    //! Only for a frame _acquireFrame() began, so a skipped frame records no
    //! samples for any phase and biases no average.
    //! Tolerate a caller that never closed its pass: an encoder still open when
    //! the command buffer is committed is a hard Metal error, not a warning.
    //! endRenderPass() opens its own EndPass scope, so this is not double-timed
    //! by wrapping it in one here too.
    if (_recordState == RecordState::InPass)
        endRenderPass();

    //! frameBegun() exactly when the window's pass acquired one.
    const bool presents = _drawableManager && _drawableManager->getDrawable();
    {
        AURA_FRAME_SCOPE(FramePhase::Present);

        if (presents)
            _commandBuffer->presentDrawable(_drawableManager->getDrawable());

        /*
         * The completion handler captures the semaphore itself, by shared_ptr,
         * rather than `this`. It runs on a Metal-internal thread at an
         * unspecified time, so a captured `this` would be a use-after-free the
         * moment a frame outlived the renderer -- exactly what switchBackend()
         * does.
         */
        const std::shared_ptr<FrameSlots> slots = _frameSlots;
#ifdef AURA_PROFILE_FRAME
        //! Null while timing is off, so the handler then only releases the slot.
        const std::shared_ptr<GpuClock> clock = _gpuTimingEnabled ? _gpuClock : nullptr;
        _commandBuffer->addCompletedHandler(
            [slots, clock](MTL::CommandBuffer *buffer)
            {
                if (clock && buffer->status() == MTL::CommandBufferStatusCompleted)
                {
                    const f64 seconds = buffer->GPUEndTime() - buffer->GPUStartTime();
                    clock->frameNanos.store(static_cast<i64>(seconds * 1.0e9), std::memory_order_relaxed);
                    clock->resolved.fetch_add(1, std::memory_order_release);
                }
                else if (clock)
                    clock->dropped.fetch_add(1, std::memory_order_relaxed);
                slots->release();
            });
#else
        _commandBuffer->addCompletedHandler(
            [slots](MTL::CommandBuffer *)
            {
                slots->release();
            });
#endif

        _commandBuffer->commit();
        //! WindowDetails::vsync comes from the same present mode the layer's displaySyncEnabled was set from.
        if (presents && _windowManagerApi)
            _windowManagerApi->framePresented(_windowDetails.vsync ? wma::PresentPacing::Display
                                                                   : wma::PresentPacing::Free);
    }

#ifdef AURA_PROFILE_FRAME
    if (const u64 resolved = _gpuClock->resolved.load(std::memory_order_acquire); resolved != _gpuReported)
    {
        _gpuReported = resolved;
        AURA_FRAME_GPU(_gpuClock->frameNanos.load(std::memory_order_relaxed));
    }
#endif

    /*
     * Metal keeps its own reference to the drawable and to every resource the
     * command buffer touched, so releasing them here cannot pull anything out
     * from under the GPU.
     */
    if (_drawableManager)
        _drawableManager->release();
    _commandBuffer = nullptr;
    _framePool.reset();

    _currentFrame = (_currentFrame + 1) % MTL_MAX_FRAMES_IN_FLIGHT;
    _recordState = RecordState::Idle;

    //! Outside the Present scope so it is closed and counted before the frame
    //! is.
    AURA_FRAME_END();
    //! Metal reports a failed present only to the completion handler, long after; the drawable is queued.
    return presents;
}

MTL::Texture *MetalRenderer::_resolveSampledTexture(TextureHandle handle)
{
    if (MTL::Texture *texture = _textureManager->resolve(handle))
        return texture;

    return _textureManager->resolve(_fallbackTexture);
}

void MetalRenderer::_bindDrawState()
{
    _usePipeline(_activeScene);

    TransformUniforms transform;
    transform.model = _currentTransform.model;
    transform.view = _currentTransform.view;
    transform.proj = _currentTransform.proj;
    transform.normalMatrix = glm::mat4(gfx::normalMatrixOf(_currentTransform.model));

    /*
     * setVertexBytes/setFragmentBytes rather than a uniform buffer: Metal copies
     * these into the command buffer, so successive draws in a frame each get
     * their own snapshot with no double-buffering or per-frame descriptor on this
     * side. 256 + 48 bytes is well inside the 4 KB the API allows.
     */
    _encoder->setVertexBytes(&transform, sizeof(transform), kVertexUniformSlot);
    _bindSceneMaterial();

    _encoder->setFragmentTexture(_resolveSampledTexture(_currentTexture), kFragmentAlbedoSlot);
    _encoder->setFragmentSamplerState(_textureManager->samplerFor(_currentTexture), kFragmentAlbedoSlot);

    if (MTL::Buffer *vertexBuffer = _vertexManager->resolve(_currentVertexBuffer))
        _encoder->setVertexBuffer(vertexBuffer, 0, kVertexGeometrySlot);
}

void MetalRenderer::_bindSceneMaterial()
{
    const gfx::LightingUBO block = lighting();
    _encoder->setFragmentBytes(&block, sizeof(block), kFragmentLightSlot);
    const gfx::MaterialUniforms material = materialUniforms(_currentMaterial);
    _encoder->setFragmentBytes(&material, sizeof(material), kFragmentMaterialSlot);
    //! An absent map samples the fallback texture, which its flag tells the shader to ignore.
    const std::array<TextureHandle, 3> maps{_currentMaterial.normalMap, _currentMaterial.metallicRoughness,
                                            _currentMaterial.emissiveMap};
    for (NS::UInteger i = 0; i < maps.size(); ++i)
    {
        _encoder->setFragmentTexture(_resolveSampledTexture(maps[i]), kFragmentFirstMapSlot + i);
        _encoder->setFragmentSamplerState(_textureManager->samplerFor(maps[i]), kFragmentFirstMapSlot + i);
    }
}

RendererCaps MetalRenderer::caps() const noexcept
{
    return RendererCaps::Pbr | RendererCaps::Instancing | RendererCaps::RenderTargets | RendererCaps::Compute |
           RendererCaps::CustomPipelines;
}

void MetalRenderer::_usePipeline(MtlPipelineManager *pipeline)
{
    if (_boundPipeline == pipeline)
        return;
    pipeline->bind(_encoder);
    _boundPipeline = pipeline;
}

void MetalRenderer::drawMeshInstanced(MeshHandle mesh, MaterialHandle material, std::span<const glm::mat4> models)
{
    AURA_FRAME_SCOPE(FramePhase::RecordScene);
    if (_recordState != RecordState::InPass || !_activeInstanced)
        return;
    bindMaterial(material);
    const MeshRecord *record = getMesh(mesh);
    const IndexBufferRecord *indices = record ? _indexManager->resolve(record->indexBuffer) : nullptr;
    MTL::Buffer *vertices = record ? _vertexManager->resolve(record->vertexBuffer) : nullptr;
    if (!indices || !indices->buffer || !vertices)
        return;

    const Frustum frustum = viewFrustum();
    _instanceScratch.clear();
    for (const glm::mat4 &model : models)
        if (!culled(*record, model, frustum))
            _instanceScratch.push_back({model, glm::mat4(gfx::normalMatrixOf(model))});
    if (_instanceScratch.empty())
        return;

    _usePipeline(_activeInstanced);
    TransformUniforms transform;
    transform.view = _currentTransform.view;
    transform.proj = _currentTransform.proj;
    _encoder->setVertexBytes(&transform, sizeof(transform), kVertexUniformSlot);
    _bindSceneMaterial();
    _encoder->setFragmentTexture(_resolveSampledTexture(_currentTexture), kFragmentAlbedoSlot);
    _encoder->setFragmentSamplerState(_textureManager->samplerFor(_currentTexture), kFragmentAlbedoSlot);
    _encoder->setVertexBuffer(vertices, 0, kVertexGeometrySlot);

    const NS::UInteger bytes = _instanceScratch.size() * sizeof(InstanceUniforms);
    //! setVertexBytes() copies up to 4 KB into the command buffer; more goes through a buffer it retains.
    constexpr NS::UInteger kInlineLimit = 4096;
    if (bytes <= kInlineLimit)
        _encoder->setVertexBytes(_instanceScratch.data(), bytes, kVertexInstanceSlot);
    else
    {
        const NS::SharedPtr<MTL::Buffer> buffer = adopt(
            _deviceManager->getDevice()->newBuffer(_instanceScratch.data(), bytes, MTL::ResourceStorageModeShared));
        if (!buffer)
            return;
        _encoder->setVertexBuffer(buffer.get(), 0, kVertexInstanceSlot);
    }
    _encoder->drawIndexedPrimitives(MTL::PrimitiveTypeTriangle, static_cast<NS::UInteger>(indices->indexCount),
                                    indices->indexType, indices->buffer, 0,
                                    static_cast<NS::UInteger>(_instanceScratch.size()));
}

void MetalRenderer::_waitForFrames()
{
    //! Every committed frame's completion handler hands its permit back; this frame, if open, holds one.
    if (!_frameSlots)
        return;
    const u32 committed = MTL_MAX_FRAMES_IN_FLIGHT - (_recordState == RecordState::Idle ? 0u : 1u);
    for (u32 slot = 0; slot < committed; ++slot)
        _frameSlots->acquire();
    for (u32 slot = 0; slot < committed; ++slot)
        _frameSlots->release();
}

BufferHandle MetalRenderer::createBuffer(usize bytes, std::span<const std::byte> initial)
{
    if (!_deviceManager || bytes == 0 || initial.size() > bytes)
        return {};
    NS::SharedPtr<MTL::Buffer> buffer =
        adopt(_deviceManager->getDevice()->newBuffer(bytes, MTL::ResourceStorageModeShared));
    if (!buffer)
        return {};
    std::memset(buffer->contents(), 0, bytes);
    std::memcpy(buffer->contents(), initial.data(), initial.size());
    _buffers.push_back(std::move(buffer));
    return BufferHandle{static_cast<u32>(_buffers.size())};
}

MTL::Buffer *MetalRenderer::_bufferOf(BufferHandle handle) const noexcept
{
    return isValidHandle(handle) && handle.value() <= _buffers.size() ? _buffers[handle.value() - 1].get() : nullptr;
}

bool MetalRenderer::updateBuffer(BufferHandle handle, usize offset, std::span<const std::byte> bytes)
{
    ensureFrame();
    MTL::Buffer *buffer = _bufferOf(handle);
    if (!buffer || offset > buffer->length() || bytes.size() > buffer->length() - offset ||
        _recordState == RecordState::InPass)
        return false;
    if (_recordState == RecordState::Idle)
    {
        _waitForFrames();
        std::memcpy(static_cast<std::byte *>(buffer->contents()) + offset, bytes.data(), bytes.size());
        return true;
    }
    //! A blit in this frame's command buffer, ordered by Metal against the buffer's other uses.
    NS::SharedPtr<MTL::Buffer> staging =
        adopt(_deviceManager->getDevice()->newBuffer(bytes.data(), bytes.size(), MTL::ResourceStorageModeShared));
    if (!staging)
        return false;
    MTL::BlitCommandEncoder *blit = _commandBuffer->blitCommandEncoder();
    blit->copyFromBuffer(staging.get(), 0, buffer, offset, bytes.size());
    blit->endEncoding();
    return true;
}

bool MetalRenderer::readBuffer(BufferHandle handle, usize offset, std::span<std::byte> out)
{
    MTL::Buffer *buffer = _bufferOf(handle);
    if (!buffer || offset > buffer->length() || out.size() > buffer->length() - offset)
        return false;
    _waitForFrames();
    std::memcpy(out.data(), static_cast<const std::byte *>(buffer->contents()) + offset, out.size());
    return true;
}

ComputeHandle MetalRenderer::createCompute(const ComputeDesc &desc)
{
    if (!_deviceManager || desc.msl.empty())
    {
        INK_ERROR << "MetalRenderer: createCompute needs ComputeDesc::msl";
        return {};
    }
    MTL::Device *device = _deviceManager->getDevice();
    const NS::SharedPtr<NS::String> source = makeString(desc.msl.c_str());
    NS::SharedPtr<MTL::CompileOptions> options = adopt(MTL::CompileOptions::alloc()->init());
    options->setLanguageVersion(MTL::LanguageVersion3_0);
    NS::Error *error = nullptr;
    const NS::SharedPtr<MTL::Library> library = adopt(device->newLibrary(source.get(), options.get(), &error));
    const NS::SharedPtr<NS::String> entry = makeString(desc.mslEntry.c_str());
    const NS::SharedPtr<MTL::Function> function =
        library ? adopt(library->newFunction(entry.get())) : NS::SharedPtr<MTL::Function>{};
    NS::SharedPtr<MTL::ComputePipelineState> pipeline =
        function ? adopt(device->newComputePipelineState(function.get(), &error))
                 : NS::SharedPtr<MTL::ComputePipelineState>{};
    if (!pipeline)
    {
        INK_ERROR << "MetalRenderer: compute kernel rejected"
                  << (error ? std::string(": ") + error->localizedDescription()->utf8String() : std::string{});
        return {};
    }
    _kernels.push_back({std::move(pipeline), desc.buffers, desc.mslThreadsPerGroup});
    return ComputeHandle{static_cast<u32>(_kernels.size())};
}

void MetalRenderer::dispatch(ComputeHandle handle, std::span<const BufferHandle> buffers, glm::uvec3 groups,
                             std::span<const std::byte> constants)
{
    ensureFrame();
    AURA_FRAME_SCOPE(FramePhase::RecordScene);
    //! An encoder of its own, so no render pass may be open.
    if (_recordState != RecordState::Recording || !isValidHandle(handle) || handle.value() > _kernels.size())
        return;
    const Kernel &kernel = _kernels[handle.value() - 1];
    if (buffers.size() < kernel.buffers)
        return;
    MTL::ComputeCommandEncoder *encoder = _commandBuffer->computeCommandEncoder();
    if (!encoder)
        return;
    encoder->setComputePipelineState(kernel.pipeline.get());
    for (NS::UInteger i = 0; i < kernel.buffers; ++i)
        encoder->setBuffer(_bufferOf(buffers[i]), 0, i);
    if (!constants.empty())
        encoder->setBytes(constants.data(), constants.size(), kernel.buffers);
    encoder->dispatchThreadgroups(MTL::Size(groups.x, groups.y, groups.z),
                                  MTL::Size(kernel.threads.x, kernel.threads.y, kernel.threads.z));
    encoder->endEncoding();
}

void MetalRenderer::drawMeshInstancedIndirect(MeshHandle mesh, MaterialHandle material, BufferHandle instances,
                                              BufferHandle arguments, usize argumentOffset)
{
    AURA_FRAME_SCOPE(FramePhase::RecordScene);
    MTL::Buffer *instanceBuffer = _bufferOf(instances);
    MTL::Buffer *argumentBuffer = _bufferOf(arguments);
    const MeshRecord *record = getMesh(mesh);
    if (_recordState != RecordState::InPass || !_activeInstanced || !instanceBuffer || !argumentBuffer || !record ||
        argumentOffset % 4 != 0 || argumentOffset + sizeof(DrawIndexedIndirect) > argumentBuffer->length())
        return;
    bindMaterial(material);
    MTL::Buffer *vertices = _vertexManager->resolve(record->vertexBuffer);
    const IndexBufferRecord *indices = _indexManager->resolve(record->indexBuffer);
    if (!vertices || !indices || !indices->buffer)
        return;
    _usePipeline(_activeInstanced);
    TransformUniforms transform;
    transform.view = _currentTransform.view;
    transform.proj = _currentTransform.proj;
    _encoder->setVertexBytes(&transform, sizeof(transform), kVertexUniformSlot);
    _bindSceneMaterial();
    _encoder->setFragmentTexture(_resolveSampledTexture(_currentTexture), kFragmentAlbedoSlot);
    _encoder->setFragmentSamplerState(_textureManager->samplerFor(_currentTexture), kFragmentAlbedoSlot);
    _encoder->setVertexBuffer(vertices, 0, kVertexGeometrySlot);
    static_assert(sizeof(InstanceUniforms) == sizeof(InstanceTransform));
    _encoder->setVertexBuffer(instanceBuffer, 0, kVertexInstanceSlot);
    _encoder->drawIndexedPrimitives(MTL::PrimitiveTypeTriangle, indices->indexType, indices->buffer, 0, argumentBuffer,
                                    argumentOffset);
}

namespace
{

//! What the hardware gives a function: 16 sampler states, 31 buffer slots (the last is the mesh stream, the first the
//! constants) and 4 KB through setBytes().
constexpr u32 kMaxSamplers = 16;
constexpr u32 kMaxPipelineBuffers = static_cast<u32>(kCustomVertexSlot - kCustomFirstBufferSlot);
constexpr u32 kMaxPipelineConstantBytes = 4096;
constexpr usize kPipelineBufferBytes = 64 * 1024;

//! gfx::Vertex3D as location 0 position, 1 uv, 2 colour and 3 normal, one interleaved stream.
NS::SharedPtr<MTL::VertexDescriptor> meshVertexDescriptor()
{
    struct Attribute
    {
        MTL::VertexFormat format;
        usize offset;
    };
    const std::array<Attribute, 4> attributes{{{MTL::VertexFormatFloat3, offsetof(gfx::Vertex3D, pos)},
                                               {MTL::VertexFormatFloat2, offsetof(gfx::Vertex3D, texCoord)},
                                               {MTL::VertexFormatFloat4, offsetof(gfx::Vertex3D, color)},
                                               {MTL::VertexFormatFloat3, offsetof(gfx::Vertex3D, normal)}}};
    NS::SharedPtr<MTL::VertexDescriptor> descriptor = adopt(MTL::VertexDescriptor::alloc()->init());
    for (NS::UInteger i = 0; i < attributes.size(); ++i)
    {
        MTL::VertexAttributeDescriptor *attribute = descriptor->attributes()->object(i);
        attribute->setFormat(attributes[i].format);
        attribute->setOffset(attributes[i].offset);
        attribute->setBufferIndex(kCustomVertexSlot);
    }
    MTL::VertexBufferLayoutDescriptor *layout = descriptor->layouts()->object(kCustomVertexSlot);
    layout->setStride(sizeof(gfx::Vertex3D));
    layout->setStepFunction(MTL::VertexStepFunctionPerVertex);
    return descriptor;
}

} // namespace

PipelineLimits MetalRenderer::pipelineLimits() const noexcept
{
    if (!_deviceManager)
        return {};
    return {kMaxSamplers, kMaxPipelineBuffers, kMaxPipelineConstantBytes, kPipelineBufferBytes};
}

MtlPipelineManager &MetalRenderer::_customVariant(CustomPipeline &pipeline, MTL::PixelFormat colour, bool depth) const
{
    for (const CustomPipeline::Variant &variant : pipeline.variants)
        if (variant.colour == colour && variant.depth == depth)
            return *variant.pipeline;
    MtlPipelineManager::Options options;
    options.vertexFunction = pipeline.vertexEntry.c_str();
    options.fragmentFunction = pipeline.fragmentEntry.c_str();
    options.fragmentLibrary = pipeline.fragment.get();
    options.vertexDescriptor = pipeline.vertexDescriptor.get();
    options.state = pipeline.state;
    options.label = "Aura3D custom pipeline";
    options.colorFormat = colour;
    options.depthFormat = depth ? kDepthFormat : MTL::PixelFormatInvalid;
    pipeline.variants.push_back(
        {colour, depth, std::make_unique<MtlPipelineManager>(_deviceManager->getDevice(), *pipeline.vertex, options)});
    return *pipeline.variants.back().pipeline;
}

PipelineHandle MetalRenderer::createPipeline(const PipelineDesc &desc)
{
    if (!_deviceManager || desc.vertexMsl.empty() || desc.fragmentMsl.empty())
    {
        INK_ERROR << "MetalRenderer: createPipeline needs an initialised renderer and PipelineDesc::vertexMsl and "
                     "fragmentMsl";
        return {};
    }
    const PipelineLimits limits = pipelineLimits();
    if (desc.textures > limits.textures || desc.buffers > limits.buffers || desc.constantBytes > limits.constantBytes ||
        desc.constantBytes % 16 != 0)
    {
        INK_ERROR << "MetalRenderer: this device lets a pipeline read " << limits.textures << " textures, "
                  << limits.buffers << " uniform buffers and " << limits.constantBytes
                  << " bytes of constants (a multiple of 16)";
        return {};
    }
    CustomPipeline pipeline;
    pipeline.vertexEntry = desc.mslVertexEntry;
    pipeline.fragmentEntry = desc.mslFragmentEntry;
    pipeline.state = desc.state;
    pipeline.input = desc.input;
    pipeline.textures = desc.textures;
    pipeline.buffers = desc.buffers;
    pipeline.constantBytes = desc.constantBytes;
    try
    {
        pipeline.vertex = std::make_unique<MtlShaderLibraryManager>(_deviceManager->getDevice(), desc.vertexMsl);
        pipeline.fragment = std::make_unique<MtlShaderLibraryManager>(_deviceManager->getDevice(), desc.fragmentMsl);
        if (desc.input == VertexInput::Mesh)
            pipeline.vertexDescriptor = meshVertexDescriptor();
        //! The window and every render target made so far; one made later gets its variant at its first draw.
        _customVariant(pipeline, kColorFormat, true);
        for (const TargetPipelines &target : _targetPipelines)
            _customVariant(pipeline, target.colour, target.depth);
    }
    catch (const std::exception &error)
    {
        INK_ERROR << "MetalRenderer: pipeline rejected: " << error.what();
        return {};
    }
    _customPipelines.push_back(std::move(pipeline));
    return PipelineHandle{static_cast<u32>(_customPipelines.size())};
}

void MetalRenderer::drawPipeline(const PipelineDraw &draw)
{
    AURA_FRAME_SCOPE(FramePhase::RecordScene);
    if (_recordState != RecordState::InPass || !isValidHandle(draw.pipeline) ||
        draw.pipeline.value() > _customPipelines.size())
        return;
    CustomPipeline &pipeline = _customPipelines[draw.pipeline.value() - 1];
    if (draw.constants.size() > pipeline.constantBytes)
    {
        INK_ERROR << "MetalRenderer: drawPipeline given " << draw.constants.size()
                  << " bytes of constants; the pipeline has " << pipeline.constantBytes;
        return;
    }
    for (u32 i = 0; i < pipeline.buffers; ++i)
        if (i >= draw.buffers.size() || !_bufferOf(draw.buffers[i]))
        {
            INK_ERROR << "MetalRenderer: drawPipeline needs buffer " << i << " (createBuffer)";
            return;
        }

    const MeshRecord *record = nullptr;
    const IndexBufferRecord *indices = nullptr;
    MTL::Buffer *vertices = nullptr;
    if (pipeline.input == VertexInput::Mesh)
    {
        record = getMesh(draw.mesh);
        indices = record ? _indexManager->resolve(record->indexBuffer) : nullptr;
        vertices = record ? _vertexManager->resolve(record->vertexBuffer) : nullptr;
        if (!indices || !indices->buffer || !vertices)
            return;
    }
    MtlPipelineManager *variant = nullptr;
    try
    {
        variant = &_customVariant(pipeline, _passColour, _passDepth);
    }
    catch (const std::exception &error)
    {
        INK_ERROR << "MetalRenderer: pipeline rejected for this pass: " << error.what();
        return;
    }

    _usePipeline(variant);
    for (u32 i = 0; i < pipeline.textures; ++i)
    {
        //! An unbound slot samples white, as an unbound texture does everywhere else.
        const TextureHandle handle = i < draw.textures.size() && _textureManager->resolve(draw.textures[i])
                                         ? draw.textures[i]
                                         : _fallbackTexture;
        MTL::Texture *texture = _textureManager->resolve(handle);
        MTL::SamplerState *sampler = _textureManager->samplerFor(handle);
        _encoder->setVertexTexture(texture, i);
        _encoder->setVertexSamplerState(sampler, i);
        _encoder->setFragmentTexture(texture, i);
        _encoder->setFragmentSamplerState(sampler, i);
    }
    for (u32 i = 0; i < pipeline.buffers; ++i)
    {
        MTL::Buffer *buffer = _bufferOf(draw.buffers[i]);
        _encoder->setVertexBuffer(buffer, 0, kCustomFirstBufferSlot + i);
        _encoder->setFragmentBuffer(buffer, 0, kCustomFirstBufferSlot + i);
    }
    if (pipeline.constantBytes > 0)
    {
        _customConstants.assign(pipeline.constantBytes, std::byte{0});
        std::ranges::copy(draw.constants, _customConstants.begin());
        _encoder->setVertexBytes(_customConstants.data(), pipeline.constantBytes, kCustomConstantsSlot);
        _encoder->setFragmentBytes(_customConstants.data(), pipeline.constantBytes, kCustomConstantsSlot);
    }

    if (pipeline.input == VertexInput::None)
    {
        _encoder->drawPrimitives(MTL::PrimitiveTypeTriangle, static_cast<NS::UInteger>(0),
                                 static_cast<NS::UInteger>(draw.vertexCount),
                                 static_cast<NS::UInteger>(draw.instanceCount));
        return;
    }
    _encoder->setVertexBuffer(vertices, 0, kCustomVertexSlot);
    _encoder->drawIndexedPrimitives(MTL::PrimitiveTypeTriangle, static_cast<NS::UInteger>(indices->indexCount),
                                    indices->indexType, indices->buffer, 0,
                                    static_cast<NS::UInteger>(draw.instanceCount));
}

void MetalRenderer::drawIndexed(u32 indexCount, u32 instanceCount)
{
    if (_recordState != RecordState::InPass || instanceCount == 0)
        return;

    const IndexBufferRecord *record = _indexManager->resolve(_currentIndexBuffer);
    if (!record || !record->buffer)
        return;

    //! Nothing to read positions from; the same "skip this draw" case the other
    //! backends' bind caches produce.
    if (!_vertexManager->resolve(_currentVertexBuffer))
        return;

    /*
     * Clamped to what the buffer actually holds. Metal reads exactly the number
     * of indices it is given, and running off the end of the buffer is undefined
     * behaviour rather than a validated error, so an over-large count from a
     * caller is trimmed here instead of being handed to the GPU.
     */
    const u32 drawnIndices = std::min(indexCount, record->indexCount);
    if (drawnIndices == 0)
        return;

    _bindDrawState();

    _encoder->drawIndexedPrimitives(MTL::PrimitiveTypeTriangle, static_cast<NS::UInteger>(drawnIndices),
                                    record->indexType, record->buffer, 0, static_cast<NS::UInteger>(instanceCount));
}

void MetalRenderer::draw(u32 vertexCount, u32 instanceCount)
{
    if (_recordState != RecordState::InPass || vertexCount == 0 || instanceCount == 0)
        return;

    if (!_vertexManager->resolve(_currentVertexBuffer))
        return;

    _bindDrawState();

    _encoder->drawPrimitives(MTL::PrimitiveTypeTriangle, static_cast<NS::UInteger>(0),
                             static_cast<NS::UInteger>(vertexCount), static_cast<NS::UInteger>(instanceCount));
}

bool MetalRenderer::_ensureBatchCapacity(size_t vertexBytes, size_t indexBytes)
{
    const u32 frame = _currentFrame;

    /*
     * Doubling, so a frame of many small batches reallocates a handful of times
     * rather than once per batch. A replaced buffer stays alive while earlier
     * batches still use it: the command buffer retains everything it binds.
     */
    const auto grow =
        [&](NS::SharedPtr<MTL::Buffer> &buffer, size_t &capacity, size_t needed, size_t minimum, const char *label)
    {
        if (needed <= capacity)
            return true;
        const size_t grown = std::max({needed, minimum, capacity * 2});
        NS::SharedPtr<MTL::Buffer> replacement = _bufferManager->createDynamic(grown, label);
        if (!replacement)
            return false;
        buffer = std::move(replacement);
        capacity = grown;
        return true;
    };
    return grow(_batchVertexBuffers[frame], _batchVertexCapacity[frame], vertexBytes, 65536, "Aura3D batch vertices") &&
           grow(_batchIndexBuffers[frame], _batchIndexCapacity[frame], indexBytes, 16384, "Aura3D batch indices");
}

glm::uvec2 MetalRenderer::renderTargetSize() const noexcept
{
    /*
     * The drawable's size rather than wma's logical window size: those differ by
     * the backing scale factor on a Retina display, and it is the drawable that a
     * batch has to cover (the same reason the Vulkan path uses its swapchain
     * extent).
     */
    if (_recordState == RecordState::InPass && _passTarget != 0)
        return {_renderTargets[_passTarget - 1].width, _renderTargets[_passTarget - 1].height};
    return _layerManager ? glm::uvec2{_layerManager->getWidth(), _layerManager->getHeight()} : glm::uvec2{0};
}

void MetalRenderer::drawBatch(std::span<const gfx::BatchVertex> vertices, std::span<const u32> indices,
                              TextureHandle texture, gfx::BatchSpace space)
{
    AURA_FRAME_SCOPE(space == gfx::BatchSpace::Screen ? FramePhase::RecordOverlay : FramePhase::RecordScene);

    if (_recordState != RecordState::InPass || !_activeBatch || vertices.empty() || indices.empty())
        return;

    // Every encoded draw retains its own slice until this frame slot completes.
    const size_t vertexOffset = _batchVertexUsed[_currentFrame];
    const size_t indexOffset = _batchIndexUsed[_currentFrame];
    if (!_ensureBatchCapacity(vertexOffset + vertices.size_bytes(), indexOffset + indices.size_bytes()))
        return;

    MTL::Buffer *vertexBuffer = _batchVertexBuffers[_currentFrame].get();
    MTL::Buffer *indexBuffer = _batchIndexBuffers[_currentFrame].get();
    std::memcpy(static_cast<u8 *>(vertexBuffer->contents()) + vertexOffset, vertices.data(), vertices.size_bytes());
    std::memcpy(static_cast<u8 *>(indexBuffer->contents()) + indexOffset, indices.data(), indices.size_bytes());
    _batchVertexUsed[_currentFrame] = vertexOffset + vertices.size_bytes();
    _batchIndexUsed[_currentFrame] = indexOffset + indices.size_bytes();

    _bindBatch(_activeBatch, vertexOffset, texture, space);
    _encoder->drawIndexedPrimitives(MTL::PrimitiveTypeTriangle, static_cast<NS::UInteger>(indices.size()),
                                    MTL::IndexTypeUInt32, indexBuffer, static_cast<NS::UInteger>(indexOffset));
}

void MetalRenderer::_bindBatch(MtlPipelineManager *pipeline, size_t vertexOffset, TextureHandle texture,
                               gfx::BatchSpace space)
{
    const BatchUniforms batch{batchTransform(space)};
    _usePipeline(pipeline);
    _encoder->setVertexBuffer(_batchVertexBuffers[_currentFrame].get(), vertexOffset, kVertexGeometrySlot);
    _encoder->setVertexBytes(&batch, sizeof(batch), kVertexUniformSlot);
    _encoder->setFragmentTexture(_resolveSampledTexture(texture), kFragmentAlbedoSlot);
    _encoder->setFragmentSamplerState(_textureManager->samplerFor(texture), kFragmentAlbedoSlot);
}

std::span<gfx::Quad> MetalRenderer::allocateQuads(usize count)
{
    //! The ring is shared memory the CPU writes in place; a frame without a pass has no ring to hand out.
    if (_recordState != RecordState::InPass || count == 0)
        return IRenderer::allocateQuads(count);

    const u32 frame = _currentFrame;
    const size_t offset = _batchVertexUsed[frame];
    const size_t bytes = count * sizeof(gfx::Quad);
    if (!_ensureBatchCapacity(offset + bytes, _batchIndexUsed[frame]))
        return IRenderer::allocateQuads(count);

    _batchVertexUsed[frame] = offset + bytes;
    auto *first = reinterpret_cast<gfx::Quad *>(static_cast<u8 *>(_batchVertexBuffers[frame]->contents()) + offset);
    return {first, count};
}

void MetalRenderer::drawQuads(std::span<const gfx::Quad> quads, TextureHandle texture, gfx::BatchSpace space)
{
    AURA_FRAME_SCOPE(space == gfx::BatchSpace::Screen ? FramePhase::RecordOverlay : FramePhase::RecordScene);

    if (_recordState != RecordState::InPass || !_activeQuad || quads.empty())
        return;

    const u32 frame = _currentFrame;
    MTL::Buffer *ring = _batchVertexBuffers[frame].get();
    const auto *base = ring ? static_cast<const std::byte *>(ring->contents()) : nullptr;
    const auto *data = reinterpret_cast<const std::byte *>(quads.data());

    //! Quads from allocateQuads() are already in the ring; anything else is copied in.
    //! std::less_equal: a total order even over pointers into different objects.
    const std::less_equal<const std::byte *> notAfter;
    size_t offset = 0;
    if (base && notAfter(base, data) && notAfter(data + quads.size_bytes(), base + _batchVertexUsed[frame]))
        offset = static_cast<size_t>(data - base);
    else
    {
        offset = _batchVertexUsed[frame];
        if (!_ensureBatchCapacity(offset + quads.size_bytes(), _batchIndexUsed[frame]))
            return;
        std::memcpy(static_cast<u8 *>(_batchVertexBuffers[frame]->contents()) + offset, quads.data(),
                    quads.size_bytes());
        _batchVertexUsed[frame] = offset + quads.size_bytes();
    }

    _bindBatch(_activeQuad, offset, texture, space);
    _encoder->drawPrimitives(MTL::PrimitiveTypeTriangle, static_cast<NS::UInteger>(0), static_cast<NS::UInteger>(6),
                             static_cast<NS::UInteger>(quads.size()));
}

} // namespace mtl
} // namespace aura3d
