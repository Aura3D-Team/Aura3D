#ifndef WGPUSURFACE_H
#define WGPUSURFACE_H

#pragma once

#include <glm/glm.hpp>
#include <wma/wma.hpp>

#include "aura/Core/AuraSettings/AuraSettings.h"
#include "aura/Renderer/WebGPU/WgpuAura/WgpuDevice/WgpuDevice.h"
#include "aura/Renderer/WebGPU/WgpuAura/WgpuNativeWindow/WgpuNativeWindow.h"

namespace aura3d
{
namespace webgpu
{

/**
 * @class WgpuSurface
 * @brief The window as something to draw into: its surface, how it is configured, and the texture of the open frame.
 *
 * https://www.w3.org/TR/webgpu/#canvas-rendering on the web, and
 * https://webgpu-native.github.io/webgpu-headers/Surfaces.html everywhere else.
 */
class WgpuSurface
{
  public:
    //! @throws AuraException when the window has no handle WebGPU can use.
    WgpuSurface(WGPUInstance instance, wma::IWindowManager &window);

    [[nodiscard]] WGPUSurface get() const noexcept
    {
        return _surface.get();
    }

    /// Picks the format, present mode and alpha mode @p device offers for @p mode, then configures.
    void configure(WgpuDevice &device, VSyncMode mode, bool transparent);
    /// Configures again at the window's current size; nothing to do while that has not changed.
    void resize();
    /// Makes the next acquire() configure again, whatever the size.
    void invalidate() noexcept
    {
        _stale = true;
    }

    /// Takes the window's next texture; false when there is none to draw into this frame.
    bool acquire();
    /// Shows what was drawn into it. In a browser returning to the event loop does that.
    void present();
    /// Drops an acquired texture without showing it.
    void discard() noexcept;

    //! The acquired texture as an attachment; null without one.
    [[nodiscard]] WGPUTextureView view() const noexcept
    {
        return _view.get();
    }
    //! What view() is encoded as: sRGB, as on every backend, so shaders write linear colour.
    [[nodiscard]] WGPUTextureFormat format() const noexcept
    {
        return _viewFormat;
    }
    [[nodiscard]] glm::uvec2 size() const noexcept
    {
        return {_config.width, _config.height};
    }
    //! The present mode in use makes a frame wait for the display.
    [[nodiscard]] bool waitsForDisplay() const noexcept;

  private:
    void _apply();

    wma::IWindowManager &_window;
    Ref<WGPUSurface> _surface;
    WGPUSurfaceConfiguration _config{};
    WGPUTextureFormat _viewFormat = WGPUTextureFormat_Undefined;
    Ref<WGPUTexture> _texture;
    Ref<WGPUTextureView> _view;
    bool _stale = false;
};

} // namespace webgpu
} // namespace aura3d

#endif // WGPUSURFACE_H
