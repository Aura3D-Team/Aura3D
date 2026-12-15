#include "aura/Renderer/WebGPU/WgpuAura/WgpuNativeWindow/WgpuNativeWindow.h"

#if WMA_HAS_SDL
#include <SDL3/SDL.h>
#endif

//! GLFW hands out native handles only to who asks for that platform's header; Xlib.h's macros (None, Bool, Status...)
//! stay in this file.
#if WMA_HAS_GLFW
#define GLFW_INCLUDE_NONE
#if defined(_WIN32)
#define GLFW_EXPOSE_NATIVE_WIN32
#elif !defined(__APPLE__)
#if WMA_HAS_X11
#define GLFW_EXPOSE_NATIVE_X11
#endif
#if WMA_HAS_WAYLAND
#define GLFW_EXPOSE_NATIVE_WAYLAND
#endif
#endif
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>
#undef None
#endif

namespace aura3d
{
namespace webgpu
{

namespace
{

using System = NativeWindow::System;

#ifndef __EMSCRIPTEN__

#if WMA_HAS_SDL
//! https://wiki.libsdl.org/SDL3/SDL_GetWindowProperties
NativeWindow fromSdl(SDL_Window *window)
{
    const SDL_PropertiesID properties = SDL_GetWindowProperties(window);
    const auto pointer = [&](const char *name)
    {
        return SDL_GetPointerProperty(properties, name, nullptr);
    };
#if defined(__ANDROID__)
    if (void *native = pointer(SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER))
        return {System::Android, nullptr, native};
#elif defined(_WIN32)
    if (void *hwnd = pointer(SDL_PROP_WINDOW_WIN32_HWND_POINTER))
        return {System::Win32, pointer(SDL_PROP_WINDOW_WIN32_INSTANCE_POINTER), hwnd};
#else
    if (void *surface = pointer(SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER))
        return {System::Wayland, pointer(SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER), surface};
    if (const i64 xid = SDL_GetNumberProperty(properties, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0))
        return {System::Xlib, pointer(SDL_PROP_WINDOW_X11_DISPLAY_POINTER), nullptr, static_cast<u64>(xid)};
#endif
    return {};
}
#endif

#if WMA_HAS_GLFW
//! https://www.glfw.org/docs/latest/group__native.html
NativeWindow fromGlfw([[maybe_unused]] GLFWwindow *window)
{
#if defined(_WIN32)
    return {System::Win32, GetModuleHandleW(nullptr), glfwGetWin32Window(window)};
#else
#ifdef GLFW_EXPOSE_NATIVE_WAYLAND
    if (glfwGetPlatform() == GLFW_PLATFORM_WAYLAND)
        return {System::Wayland, glfwGetWaylandDisplay(), glfwGetWaylandWindow(window)};
#endif
#ifdef GLFW_EXPOSE_NATIVE_X11
    if (glfwGetPlatform() == GLFW_PLATFORM_X11)
        return {System::Xlib, glfwGetX11Display(), nullptr, glfwGetX11Window(window)};
#endif
    return {};
#endif
}
#endif

#endif // !__EMSCRIPTEN__

} // namespace

NativeWindow nativeWindowOf([[maybe_unused]] wma::IWindowManager &window)
{
#ifdef __EMSCRIPTEN__
    return {.system = System::Canvas};
#else
    if (void *layer = window.getMetalLayer())
        return {System::MetalLayer, nullptr, layer};
    void *handle = window.getWindowInstance();
    switch (window.getBackendType())
    {
#if WMA_HAS_X11
    case wma::WindowBackend::X11:
        return {System::Xlib, window.getNativeDisplayHandle(), nullptr, reinterpret_cast<uintptr_t>(handle)};
#endif
#if WMA_HAS_WAYLAND
    case wma::WindowBackend::WAYLAND:
        return {System::Wayland, window.getNativeDisplayHandle(), handle};
#endif
#if WMA_HAS_SDL
    case wma::WindowBackend::SDL3:
        return fromSdl(static_cast<SDL_Window *>(handle));
#endif
#if WMA_HAS_GLFW
    case wma::WindowBackend::GLFW:
        return fromGlfw(static_cast<GLFWwindow *>(handle));
#endif
    default:
        return {};
    }
#endif
}

wma::GraphicsAPI windowApiFor([[maybe_unused]] wma::WindowBackend backend) noexcept
{
#if defined(__APPLE__)
    //! Gives the window the CAMetalLayer WebGPU presents through.
    return wma::GraphicsAPI::Metal;
#elif defined(__EMSCRIPTEN__)
    //! A canvas takes one kind of context for life; a software window asks for none until it is drawn to.
    return wma::GraphicsAPI::CPU;
#else
    //! For X11, Wayland and GLFW "Vulkan" means a bare window. SDL would load the Vulkan library for it, which a
    //! machine where WebGPU runs on Direct3D or GL need not have.
    return backend == wma::WindowBackend::SDL3 ? wma::GraphicsAPI::CPU : wma::GraphicsAPI::Vulkan;
#endif
}

} // namespace webgpu
} // namespace aura3d
