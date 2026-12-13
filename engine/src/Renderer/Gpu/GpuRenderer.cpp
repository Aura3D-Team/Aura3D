#include "aura/Renderer/Gpu/GpuRenderer.h"

#include "aura/Core/AuraException/AuraException.h"
#include "aura/Core/Profiling/FrameProfiler.h"
#include "aura/aura.h"

/**
 * @file GpuRenderer.cpp
 * @brief The renderer's life and its frames. GpuResources.cpp has what it creates, GpuDraw.cpp what it draws.
 */

namespace aura3d
{
namespace gpu
{

GpuRenderer::GpuRenderer(const wma::WindowDetails &windowDetails, std::unique_ptr<IGpuBackend> backend)
    : IRenderer(windowDetails), _backend(std::move(backend))
{
    INK_INFO << "Renderer - " << RendererChoiceToString(_backend->choice());
}

GpuRenderer::~GpuRenderer()
{
    cleanup();
}

void GpuRenderer::initialize(AuraSettings *settings, const JobSystem *jobs)
{
    if (_state != State::Closed)
        return;
    if (!settings)
        throw AuraException("GpuRenderer: settings are null");
    _settings = settings;

    const wma::WindowBackend window = settings->windowBackend();
    const wma::GraphicsAPI api = _backend->windowApi(window);
    wma::WindowDetails details = _windowDetails;
    //! The surface paces presents; a software window asked for vsync would be paced by wma on top.
    if (api == wma::GraphicsAPI::CPU)
        details.vsync = false;
    _windowManagerApi = makeWindow(window, details, api);
    _windowManagerApi->createWindow(settings->windowTitle().c_str());
    //! A window is not necessarily safe to build a surface from the moment it exists: Android can have released the
    //! native window already, and the driver then crashes rather than fails. See IWindowManager::waitUntilWindowReady.
    if (!_windowManagerApi->waitUntilWindowReady())
        throw AuraException("GpuRenderer: the window never became ready for a surface");

    _backend->open(*_windowManagerApi, *settings, jobs);
    _state = State::Idle;

    //! What stands in for a missing texture, depth map or material, each the first of its kind.
    _white = createSolidColorTexture(255, 255, 255, 255);
    if (const TextureHandle at = _textures.next();
        _backend->createTexture(at, {.width = 1, .height = 1, .format = TextureFormat::Depth, .mipmaps = false}, {}))
    {
        _textures.put(at, {.size = {1, 1}, .format = TextureFormat::Depth});
        _farDepth = at;
    }
    if (!isValidHandle(_white) || !isValidHandle(_farDepth))
        throw AuraException("GpuRenderer: the device has no memory for a texture");
    _backend->createMaterial({}, materialUniforms(Material{}), {_white, _white, _white});

    const glm::uvec2 size = _backend->windowSize();
    INK_INFO << RendererChoiceToString(_backend->choice()) << " renderer initialized (" << size.x << "x" << size.y
             << " px)";
}

void GpuRenderer::cleanup()
{
    //! Possibly mid-frame, from an input callback: what was recorded is dropped, never submitted.
    _state = State::Closed;
    _backend->close();
    clearSharedResources();
    _vertexCounts.clear();
    _indexCounts.clear();
    _textures.clear();
    _targets.clear();
    _buffers.clear();
    _kernels.clear();
    _pipelines.clear();
    _white = {};
    _farDepth = {};
    _frameUniforms = {};
    _windowManagerApi.reset();
}

void GpuRenderer::handleWindowChanges()
{
    //! Between frames only: a frame being recorded already uses the window's images, which a rebuild replaces. Nor for
    //! a window that cannot show a frame: a minimized one has no size, and zero is not a valid one.
    //! https://docs.vulkan.org/spec/latest/chapters/VK_KHR_surface/wsi.html#VUID-VkSwapchainCreateInfoKHR-imageExtent-01689
    if (_state != State::Idle || !windowShowable())
        return;
    try
    {
        _backend->refreshWindow(true);
    }
    catch (const AuraException &error)
    {
        //! As in _readyWindow(): a surface the platform took away (VK_ERROR_SURFACE_LOST_KHR) is recovered only by
        //! making a new one. https://docs.vulkan.org/spec/latest/chapters/fundamentals.html#fundamentals-errorcodes
        INK_ERROR << "GpuRenderer: the window's images could not be rebuilt, starting from its surface: "
                  << error.what();
        _windowManagerApi->getWindowFlags()->surfaceLost = true;
    }
}

RendererChoice GpuRenderer::getBackendType() const
{
    return _backend->choice();
}

RendererCaps GpuRenderer::caps() const noexcept
{
    return RendererCaps::Pbr | RendererCaps::Instancing | RendererCaps::RenderTargets | RendererCaps::Compute |
           RendererCaps::CustomPipelines;
}

glm::uvec2 GpuRenderer::renderTargetSize() const noexcept
{
    if (_state == State::Closed)
        return glm::uvec2{0};
    return _state == State::InPass ? _passSize : _backend->windowSize();
}

bool GpuRenderer::deviceLost() const noexcept
{
    return _deviceLost || (_state != State::Closed && _backend->lost());
}

template <typename Call> bool GpuRenderer::_survived(const char *what, Call &&call)
{
    try
    {
        call();
        return true;
    }
    catch (const AuraException &error)
    {
        //! Past open(), what a backend throws in a frame is the API failing for good: Vulkan's VK_ERROR_DEVICE_LOST and
        //! the out-of-memory a submit can report. The frame is dropped, never submitted, and no frame follows.
        //! https://docs.vulkan.org/spec/latest/chapters/devsandqueues.html#devsandqueues-lost-device
        INK_ERROR << "GpuRenderer: " << what << " failed, so the device is treated as lost: " << error.what();
        _deviceLost = true;
        _state = State::Idle;
        return false;
    }
}

GpuTimingStats GpuRenderer::gpuTiming() const noexcept
{
    return _gpuTimingEnabled ? _backend->timing() : GpuTimingStats{};
}

const IGpuDebugSource *GpuRenderer::gpuDebugSource() const noexcept
{
    return _backend->debugSource();
}

// The frame

bool GpuRenderer::_readyWindow()
{
    wma::WindowFlags *flags = _windowManagerApi->getWindowFlags();
    if (flags->surfaceLost)
    {
        //! Cleared only once there is a surface again; until then each frame tries anew. That the window is ready does
        //! not mean the API can use it yet: Android can be abandoning it at this very moment.
        if (!_windowManagerApi->waitUntilWindowReady())
            return false;
        try
        {
            _backend->recreateSurface();
        }
        catch (const AuraException &error)
        {
            INK_ERROR << "GpuRenderer: no surface yet, trying again: " << error.what();
            return false;
        }
        flags->surfaceLost = false;
    }
    const bool resized = consumeResize();
    try
    {
        _backend->refreshWindow(resized);
    }
    catch (const AuraException &error)
    {
        //! The window can die under its surface without saying so first, as in the relayout Android does while an
        //! activity resumes. Only a new surface recovers from that.
        INK_ERROR << "GpuRenderer: the window's images could not be rebuilt, starting from its surface: "
                  << error.what();
        flags->surfaceLost = true;
        return false;
    }
    return true;
}

IRenderer::FrameReach GpuRenderer::_acquireFrame()
{
    if (_state == State::Closed || deviceLost())
        return FrameReach::None;
    _state = State::Idle;
    //! Before anything is recorded, as it replaces what the window's pass would use. A window that cannot be readied
    //! only takes its own pass out of the frame; offscreen work still records.
    const bool window = windowShowable() && _readyWindow();
    bool begun = false;
    if (!_survived("beginFrame",
                   [&]
                   {
                       begun = _backend->beginFrame(_gpuTimingEnabled);
                   }) ||
        !begun)
        return FrameReach::None;
    //! The backend has waited for the frame framesInFlight ago, so the slots that waited on it are free.
    ++_framesBegun;
    _vertexCounts.reclaim(_framesBegun);
    _indexCounts.reclaim(_framesBegun);
    _textures.reclaim(_framesBegun);
    _targets.reclaim(_framesBegun);
    _buffers.reclaim(_framesBegun);
    _kernels.reclaim(_framesBegun);
    _pipelines.reclaim(_framesBegun);
    _materials.reclaim(_framesBegun);
    _state = State::Recording;
    _windowDrawn = false;
    _frameUniforms = {};
    return window ? FrameReach::WindowReady : FrameReach::Offscreen;
}

bool GpuRenderer::_acquireWindowTarget()
{
    AURA_FRAME_SCOPE(FramePhase::Acquire);
    bool acquired = false;
    return _state == State::Recording &&
           _survived("acquireWindow",
                     [&]
                     {
                         acquired = _backend->acquireWindow();
                     }) &&
           acquired;
}

void GpuRenderer::_openRenderPass()
{
    if (frameBegun() && _beginPass({}))
        _windowDrawn = true;
}

bool GpuRenderer::_openRenderPass(RenderTargetHandle target)
{
    return _targets.find(target) && _beginPass(target);
}

bool GpuRenderer::_beginPass(RenderTargetHandle target)
{
    AURA_FRAME_SCOPE(FramePhase::BeginPass);
    //! cleanup() can run mid-frame, leaving nothing to record into.
    bool opened = false;
    if (_state != State::Recording ||
        !_survived("beginPass",
                   [&]
                   {
                       opened = _backend->beginPass(target, {_clearR, _clearG, _clearB, _clearA});
                   }) ||
        !opened)
        return false;
    _passSize = isValidHandle(target) ? targetSize(target) : _backend->windowSize();
    _passTarget = target;
    _state = State::InPass;
    return true;
}

void GpuRenderer::endRenderPass()
{
    AURA_FRAME_SCOPE(FramePhase::EndPass);
    if (_state != State::InPass)
        return;
    _backend->endPass();
    _state = State::Recording;
}

bool GpuRenderer::_presentFrame()
{
    endRenderPass();
    if (_state != State::Recording)
        return false;

    //! An acquired image is shown whatever it holds, so one that a hand-rolled loop never drew into is at least
    //! cleared.
    const bool window = frameBegun();
    if (window && !_windowDrawn)
    {
        _openRenderPass();
        endRenderPass();
    }
    {
        AURA_FRAME_SCOPE(FramePhase::Submit);
        if (!_survived("submit",
                       [&]
                       {
                           _backend->submit(window);
                       }))
            return false;
    }
    _state = State::Idle;

    IGpuBackend::Presented presented;
    if (window)
    {
        AURA_FRAME_SCOPE(FramePhase::Present);
        if (!_survived("present",
                       [&]
                       {
                           presented = _backend->present();
                       }))
            return false;
    }
    AURA_FRAME_END();
    //! A window that paces its frames is told one is on its way, and whether the display will pace them anyway.
    if (presented.queued)
        _windowManagerApi->framePresented(presented.waitsForDisplay ? wma::PresentPacing::Display
                                                                    : wma::PresentPacing::Free);
    return presented.shown;
}

} // namespace gpu
} // namespace aura3d
