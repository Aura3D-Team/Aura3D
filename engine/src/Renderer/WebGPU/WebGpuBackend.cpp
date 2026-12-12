#include "aura/Renderer/WebGPU/WebGpuBackend.h"

#include <algorithm>
#include <array>

#include "aura/Core/AuraException/AuraException.h"
#include "aura/Core/Profiling/FrameProfiler.h"
#include "aura/Renderer/WebGPU/WgpuAura/WgpuBindings/WgpuBindings.h"
#include "aura/aura.h"

/**
 * @file WebGpuBackend.cpp
 * @brief Opening the device, the window's images and the frame. WebGpuResources.cpp has the objects, WebGpuDraw.cpp
 *        the draws.
 */

namespace aura3d
{
namespace webgpu
{

WebGpuBackend::~WebGpuBackend()
{
    close();
}

wma::GraphicsAPI WebGpuBackend::windowApi(wma::WindowBackend window) const noexcept
{
    return windowApiFor(window);
}

void WebGpuBackend::open(wma::IWindowManager &window, AuraSettings &settings, const JobSystem *)
{
    _window = &window;
    _presentMode = settings.presentMode();
    _device = std::make_unique<WgpuDevice>(nativeWindowOf(window));
    _surface = std::make_unique<WgpuSurface>(_device->instance(), window);
    _device->open(_surface->get());

    const WGPULimits &limits = _device->limits();
    _limits = {
        .uniformAlignment = limits.minUniformBufferOffsetAlignment,
        .textureSize = limits.maxTextureDimension2D,
        .bufferSize = limits.maxBufferSize,
        .pipeline = {.textures = std::min({limits.maxSampledTexturesPerShaderStage, limits.maxSamplersPerShaderStage,
                                           limits.maxBindingsPerBindGroup / 2, 32u}),
                     .buffers = limits.maxUniformBuffersPerShaderStage - 1, //!< One is the Constants.
                     .constantBytes = gpu::kConstantWindow,
                     .bufferBytes = static_cast<usize>(limits.maxUniformBufferBindingSize)},
    };
    _arena = std::make_unique<gpu::FrameArena>(
        [this](usize bytes)
        {
            return _createBlock(bytes);
        });
    _textures = std::make_unique<WgpuTextureStore>(*_device);
    _pipelines = std::make_unique<WgpuPipelines>(*_device);
    constexpr WGPUShaderStage kDrawStages = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    _constantLayout = createBindGroupLayout(*_device, std::array{uniformEntry(0, kDrawStages, 0, true)});
    _kernelConstantLayout =
        createBindGroupLayout(*_device, std::array{uniformEntry(0, WGPUShaderStage_Compute, 0, true)});

    //! The standard has 1 and 4 samples, nothing between or above: https://www.w3.org/TR/webgpu/#texture-creation
    _windowFormats.samples = settings.get(setting::rendererMsaa) >= 4 ? 4 : 1;
    _windowFormats.depth = true;
    _configureSurface();
    if (!_pipelines->find(_windowFormats))
        throw AuraException("WebGPU: the device rejected the built-in pipelines");
}

void WebGpuBackend::close() noexcept
{
    _pass.open(nullptr);
    _passPipelines = nullptr;
    _encoder.reset();
    if (_surface)
        _surface->discard();
    if (_device && _device->device())
        _device->waitIdle();

    _materialGroups.clear();
    _lastMaterial = {};
    _textureGroups.clear();
    _materials.clear();
    _customPipelines.clear();
    _kernels.clear();
    _buffers.clear();
    _targets.clear();
    _indexBuffers.clear();
    _vertexBuffers.clear();
    _windowColour = {};
    _windowDepth = {};
    _constantLayout.reset();
    _kernelConstantLayout.reset();
    _timestamps.reset();
    _pipelines.reset();
    _textures.reset();
    _arena.reset();
    //! The surface goes before the window it shows in, and before the instance that made it.
    _surface.reset();
    _device.reset();
    _window = nullptr;
}

bool WebGpuBackend::lost() const noexcept
{
    return !_device || _device->lost();
}

// The window

void WebGpuBackend::_configureSurface()
{
    _surface->configure(*_device, _presentMode, _window->transparentFramebuffer());
    _windowFormats.colour = _surface->format();
    _createWindowAttachments();
}

WebGpuBackend::Attachment WebGpuBackend::_createAttachment(glm::uvec2 size, WGPUTextureFormat format, u32 samples) const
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

void WebGpuBackend::_createWindowAttachments()
{
    _windowSize = _surface->size();
    _windowDepth = _createAttachment(_windowSize, kDepthFormat, _windowFormats.samples);
    _windowColour = _windowFormats.samples > 1
                        ? _createAttachment(_windowSize, _windowFormats.colour, _windowFormats.samples)
                        : Attachment{};
}

void WebGpuBackend::recreateSurface()
{
    _surface.reset();
    _surface = std::make_unique<WgpuSurface>(_device->instance(), *_window);
    _configureSurface();
}

void WebGpuBackend::refreshWindow(bool resized)
{
    if (!_surface)
        throw AuraException("WebGPU: the window has no surface");
    if (!resized)
        return;
    _surface->resize();
    if (_surface->size() != _windowSize)
        _createWindowAttachments();
}

// The frame

bool WebGpuBackend::beginFrame([[maybe_unused]] bool timed)
{
    //! Its slice went with the last frame's arena.
    _batchTransform = {};
    _encoder = Ref{wgpuDeviceCreateCommandEncoder(_device->device(), nullptr)};
#ifdef AURA_PROFILE_FRAME
    if (timed && !_timestamps && _device->has(WGPUFeatureName_TimestampQuery))
        _timestamps = std::make_unique<WgpuTimestamps>(*_device);
    _timed = timed && _timestamps;
#endif
    return static_cast<bool>(_encoder);
}

bool WebGpuBackend::acquireWindow()
{
    if (!_surface || !_surface->acquire())
        return false;
    //! An outdated surface came back at another size.
    if (_surface->size() != _windowSize)
        _createWindowAttachments();
    return true;
}

const WGPUPassTimestampWrites *WebGpuBackend::_passTimestamps()
{
    return _timed ? _timestamps->nextPass() : nullptr;
}

bool WebGpuBackend::beginPass(RenderTargetHandle handle, const glm::vec4 &clear)
{
    const Target *target = _targets.find(handle);
    _passFormats = target ? target->formats : _windowFormats;

    WGPURenderPassColorAttachment colour = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    colour.loadOp = WGPULoadOp_Clear;
    colour.storeOp = WGPUStoreOp_Store;
    colour.clearValue = {clear.r, clear.g, clear.b, clear.a};
    WGPURenderPassDepthStencilAttachment depth = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    depth.depthLoadOp = WGPULoadOp_Clear;
    depth.depthClearValue = 1.0f;
    //! A depth nobody samples, and samples that were resolved, need never reach memory on a tiled GPU.
    depth.depthStoreOp = WGPUStoreOp_Discard;

    const bool coloured = _passFormats.colour != WGPUTextureFormat_Undefined;
    if (!target)
    {
        colour.view = _surface->view();
        depth.view = _windowDepth.view.get();
        if (_windowColour.view)
        {
            colour.resolveTarget = std::exchange(colour.view, _windowColour.view.get());
            colour.storeOp = WGPUStoreOp_Discard;
        }
    }
    else if (WGPUTextureView picture = (*_textures)[target->picture].view.get(); coloured)
    {
        colour.view = picture;
        depth.view = target->depth.view.get();
    }
    else
    {
        depth.view = picture;
        depth.depthStoreOp = WGPUStoreOp_Store;
    }

    WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    descriptor.colorAttachments = &colour;
    descriptor.colorAttachmentCount = coloured ? 1 : 0;
    descriptor.depthStencilAttachment = _passFormats.depth ? &depth : nullptr;
    descriptor.timestampWrites = _passTimestamps();
    _pass.open(wgpuCommandEncoderBeginRenderPass(_encoder.get(), &descriptor));
    _passPipelines = _pipelines->find(_passFormats);
    return static_cast<bool>(_pass);
}

void WebGpuBackend::endPass()
{
    _pass.close();
    _passPipelines = nullptr;
}

void WebGpuBackend::submit(bool)
{
    if (_timed)
        _timestamps->resolve(_encoder.get());
    const Ref commands{wgpuCommandEncoderFinish(_encoder.get(), nullptr)};
    _encoder.reset();
    //! The queue runs writes before the commands submitted after them, so the whole arena goes up in one write.
    for (const std::unique_ptr<gpu::ArenaBlock> &block : _arena->blocks())
        if (block->used > 0)
            wgpuQueueWriteBuffer(_device->queue(), static_cast<const Block &>(*block).buffer.get(), 0,
                                 block->bytes.data(), alignUp(block->used, 4));
    if (commands)
        _device->submitFrame(commands.get());
    _arena->reset();
    if (!_timed)
        return;
    _timestamps->submitted();
    if (const u64 resolved = _timestamps->resolved(); std::exchange(_timedFrames, resolved) != resolved)
        AURA_FRAME_GPU(static_cast<i64>(_timestamps->latest().frameMillis * 1.0e6));
}

gpu::IGpuBackend::Presented WebGpuBackend::present()
{
    _surface->present();
    return {.queued = true, .shown = !_device->lost(), .waitsForDisplay = _surface->waitsForDisplay()};
}

GpuTimingStats WebGpuBackend::timing() const noexcept
{
    return _timestamps ? _timestamps->latest() : GpuTimingStats{};
}

} // namespace webgpu
} // namespace aura3d
