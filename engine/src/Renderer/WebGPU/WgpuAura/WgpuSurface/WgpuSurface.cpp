#include "aura/Renderer/WebGPU/WgpuAura/WgpuSurface/WgpuSurface.h"

#include <algorithm>
#include <span>

#ifndef __EMSCRIPTEN__
#include <webgpu/wgpu.h>
#endif

#include "aura/Core/AuraException/AuraException.h"

namespace aura3d
{
namespace webgpu
{

namespace
{

//! The surface of the one native handle @p source describes.
template <typename Source> Ref<WGPUSurface> create(WGPUInstance instance, Source source)
{
    WGPUSurfaceDescriptor descriptor = WGPU_SURFACE_DESCRIPTOR_INIT;
    descriptor.nextInChain = &source.chain;
    descriptor.label = text("Aura3D window");
    return Ref{wgpuInstanceCreateSurface(instance, &descriptor)};
}

Ref<WGPUSurface> surfaceOf(WGPUInstance instance, [[maybe_unused]] const NativeWindow &native)
{
#ifdef __EMSCRIPTEN__
    //! The element SDL draws into too: https://wiki.libsdl.org/SDL3/README-emscripten
    WGPUEmscriptenSurfaceSourceCanvasHTMLSelector source = WGPU_EMSCRIPTEN_SURFACE_SOURCE_CANVAS_HTML_SELECTOR_INIT;
    source.selector = text("#canvas");
    return create(instance, source);
#else
    switch (native.system)
    {
    case NativeWindow::System::MetalLayer:
    {
        WGPUSurfaceSourceMetalLayer source = WGPU_SURFACE_SOURCE_METAL_LAYER_INIT;
        source.layer = native.window;
        return create(instance, source);
    }
    case NativeWindow::System::Android:
    {
        WGPUSurfaceSourceAndroidNativeWindow source = WGPU_SURFACE_SOURCE_ANDROID_NATIVE_WINDOW_INIT;
        source.window = native.window;
        return create(instance, source);
    }
    case NativeWindow::System::Win32:
    {
        WGPUSurfaceSourceWindowsHWND source = WGPU_SURFACE_SOURCE_WINDOWS_HWND_INIT;
        source.hinstance = native.connection;
        source.hwnd = native.window;
        return create(instance, source);
    }
    case NativeWindow::System::Xlib:
    {
        WGPUSurfaceSourceXlibWindow source = WGPU_SURFACE_SOURCE_XLIB_WINDOW_INIT;
        source.display = native.connection;
        source.window = native.xid;
        return create(instance, source);
    }
    case NativeWindow::System::Wayland:
    {
        WGPUSurfaceSourceWaylandSurface source = WGPU_SURFACE_SOURCE_WAYLAND_SURFACE_INIT;
        source.display = native.connection;
        source.surface = native.window;
        return create(instance, source);
    }
    default:
        return {};
    }
#endif
}

//! The sRGB format with the same bits as @p format, or @p format itself when it has none or is one.
[[nodiscard]] constexpr WGPUTextureFormat encoded(WGPUTextureFormat format) noexcept
{
    switch (format)
    {
    case WGPUTextureFormat_BGRA8Unorm:
        return WGPUTextureFormat_BGRA8UnormSrgb;
    case WGPUTextureFormat_RGBA8Unorm:
        return WGPUTextureFormat_RGBA8UnormSrgb;
    default:
        return format;
    }
}

//! The first of @p wanted that @p offered has. Fifo always is:
//! https://webgpu-native.github.io/webgpu-headers/Surfaces.html
WGPUPresentMode choosePresentMode(std::span<const WGPUPresentMode> offered, VSyncMode mode)
{
    using enum VSyncMode;
    const auto first = [&](std::initializer_list<WGPUPresentMode> wanted)
    {
        for (const WGPUPresentMode candidate : wanted)
            if (std::ranges::contains(offered, candidate))
                return candidate;
        return WGPUPresentMode_Fifo;
    };
    switch (mode)
    {
    case Fifo:
        return WGPUPresentMode_Fifo;
    case FifoRelaxed:
        return first({WGPUPresentMode_FifoRelaxed});
    case Mailbox:
        return first({WGPUPresentMode_Mailbox});
    case Immediate:
    case Uncapped:
        return first({WGPUPresentMode_Immediate, WGPUPresentMode_Mailbox});
    }
    return WGPUPresentMode_Fifo;
}

} // namespace

WgpuSurface::WgpuSurface(WGPUInstance instance, wma::IWindowManager &window)
    : _window(window), _surface(surfaceOf(instance, nativeWindowOf(window)))
{
    if (!_surface)
        throw AuraException("WebGPU: no surface for this window backend");
}

void WgpuSurface::configure(WgpuDevice &device, VSyncMode mode, bool transparent)
{
    WGPUSurfaceCapabilities offered = WGPU_SURFACE_CAPABILITIES_INIT;
    if (wgpuSurfaceGetCapabilities(_surface.get(), device.adapter(), &offered) != WGPUStatus_Success ||
        offered.formatCount == 0)
        throw AuraException("WebGPU: the surface offers no format");
    const std::span formats{offered.formats, offered.formatCount};
    const std::span presentModes{offered.presentModes, offered.presentModeCount};
    const std::span alphaModes{offered.alphaModes, offered.alphaModeCount};

    _config = WGPU_SURFACE_CONFIGURATION_INIT;
    _config.device = device.device();
    _config.usage = WGPUTextureUsage_RenderAttachment;
    //! An sRGB format where the surface has one. A canvas never does: there the texture is linear and only the view
    //! of it sRGB. https://www.w3.org/TR/webgpu/#dom-gpucanvasconfiguration-viewformats
    _config.format = WGPUTextureFormat_Undefined;
    for (const WGPUTextureFormat wanted : {WGPUTextureFormat_BGRA8UnormSrgb, WGPUTextureFormat_RGBA8UnormSrgb})
        if (_config.format == WGPUTextureFormat_Undefined && std::ranges::contains(formats, wanted))
            _config.format = wanted;
    if (_config.format == WGPUTextureFormat_Undefined)
        _config.format = formats.front();
    _viewFormat = encoded(_config.format);
    if (_viewFormat != _config.format)
    {
        _config.viewFormats = &_viewFormat;
        _config.viewFormatCount = 1;
    }

    _config.presentMode = choosePresentMode(presentModes, mode);
    if (transparent && !std::ranges::contains(alphaModes, WGPUCompositeAlphaMode_Premultiplied))
        throw AuraException("WebGPU: this surface cannot be transparent");
    _config.alphaMode = transparent ? WGPUCompositeAlphaMode_Premultiplied
                        : std::ranges::contains(alphaModes, WGPUCompositeAlphaMode_Opaque)
                            ? WGPUCompositeAlphaMode_Opaque
                            : WGPUCompositeAlphaMode_Auto;
#ifndef __EMSCRIPTEN__
    wgpuSurfaceCapabilitiesFreeMembers(offered);
#endif
    _apply();
}

void WgpuSurface::_apply()
{
    //! Configuring while a texture of the old configuration is held is an error.
    discard();
    const wma::FramebufferSize pixels = _window.getFramebufferSize();
    //! A window with no area yet (minimized, or a Wayland surface before its first configure) cannot be configured
    //! for; it stays stale until it has one. https://webgpu-native.github.io/webgpu-headers/Surfaces.html
    _stale = pixels.width <= 0 || pixels.height <= 0;
    if (_stale)
        return;
    _config.width = static_cast<u32>(pixels.width);
    _config.height = static_cast<u32>(pixels.height);
    wgpuSurfaceConfigure(_surface.get(), &_config);
}

void WgpuSurface::resize()
{
    const wma::FramebufferSize pixels = _window.getFramebufferSize();
    if (_stale || static_cast<u32>(pixels.width) != _config.width || static_cast<u32>(pixels.height) != _config.height)
        _apply();
}

bool WgpuSurface::acquire()
{
    if (_stale)
        _apply();
    if (_stale)
        return false;
    //! Twice: an outdated surface works again once configured, and the frame need not be lost to it.
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        WGPUSurfaceTexture next = WGPU_SURFACE_TEXTURE_INIT;
        wgpuSurfaceGetCurrentTexture(_surface.get(), &next);
        _texture = Ref{next.texture};
        switch (next.status)
        {
        case WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal:
            //! Still presentable; the next frame gets a surface that fits again.
            _stale = true;
            [[fallthrough]];
        case WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal:
        {
            WGPUTextureViewDescriptor descriptor = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
            descriptor.format = _viewFormat;
            descriptor.mipLevelCount = 1;
            descriptor.arrayLayerCount = 1;
            _view = Ref{wgpuTextureCreateView(_texture.get(), &descriptor)};
            return static_cast<bool>(_view);
        }
        case WGPUSurfaceGetCurrentTextureStatus_Outdated:
        case WGPUSurfaceGetCurrentTextureStatus_Lost:
            _apply();
            if (_stale)
                return false;
            break;
        default:
            //! Timeout, an occluded window, an error already logged: no texture this frame, and nothing to repair.
            discard();
            return false;
        }
    }
    return false;
}

void WgpuSurface::present()
{
#ifndef __EMSCRIPTEN__
    if (_texture)
        wgpuSurfacePresent(_surface.get());
#endif
    discard();
}

void WgpuSurface::discard() noexcept
{
    _view.reset();
    _texture.reset();
}

bool WgpuSurface::waitsForDisplay() const noexcept
{
    return _config.presentMode != WGPUPresentMode_Immediate && _config.presentMode != WGPUPresentMode_Mailbox;
}

} // namespace webgpu
} // namespace aura3d
