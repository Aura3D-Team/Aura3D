#ifndef WGPUNATIVEWINDOW_H
#define WGPUNATIVEWINDOW_H

#pragma once

#include <wma/wma.hpp>

#include "aura/Core/AuraCore.h"

namespace aura3d
{
namespace webgpu
{

/**
 * @struct NativeWindow
 * @brief What the window system itself calls a window, whichever library opened it.
 *
 * WebGPU asks for it twice: the instance wants the connection, which wgpu's OpenGL fallback presents through, and the
 * surface wants both. https://webgpu-native.github.io/webgpu-headers/Surfaces.html
 */
struct NativeWindow
{
    enum class System : u8
    {
        None,
        Canvas, //!< The page's #canvas.
        MetalLayer,
        Android,
        Win32,
        Xlib,
        Wayland,
    };

    System system = System::None;
    void *connection = nullptr; //!< Display *, wl_display * or HINSTANCE; null elsewhere.
    void *window = nullptr;     //!< wl_surface *, HWND, CAMetalLayer * or ANativeWindow *; null for Xlib.
    u64 xid = 0;                //!< Xlib's Window, which is a number.
};

/// @p window's handles; System::None when its library gives none.
[[nodiscard]] NativeWindow nativeWindowOf(wma::IWindowManager &window);

/// How @p backend's window has to be opened for WebGPU to draw into it. wma knows no WebGPU, and needs not: what
/// matters is that it claims no context of its own for the window.
[[nodiscard]] wma::GraphicsAPI windowApiFor(wma::WindowBackend backend) noexcept;

} // namespace webgpu
} // namespace aura3d

#endif // WGPUNATIVEWINDOW_H
