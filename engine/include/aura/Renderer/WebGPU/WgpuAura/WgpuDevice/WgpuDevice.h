#ifndef WGPUDEVICE_H
#define WGPUDEVICE_H

#pragma once

#include <array>
#include <atomic>
#include <functional>
#include <span>
#include <string>

#include "aura/Renderer/WebGPU/WgpuAura/WgpuCore.h"
#include "aura/Renderer/WebGPU/WgpuAura/WgpuNativeWindow/WgpuNativeWindow.h"

namespace aura3d
{
namespace webgpu
{

/**
 * @class WgpuDevice
 * @brief The instance, adapter, device and queue, and the few places where native and browser WebGPU differ.
 *
 * On the web a device can only be had asynchronously, which a C++ main() cannot wait for, so the page requests it
 * before the module starts and passes it as `Module.preinitializedWebGPUDevice` (see index.html).
 * https://developer.mozilla.org/en-US/docs/Web/API/GPU/requestAdapter
 */
class WgpuDevice
{
  public:
    //! Frames the CPU may be ahead of the GPU by; what wgpu's surface allows by default too.
    static constexpr u32 kFramesInFlight = 2;

    /**
     * @param window The window this device will present to.
     */
    explicit WgpuDevice(const NativeWindow &window);
    ~WgpuDevice();

    WgpuDevice(const WgpuDevice &) = delete;
    WgpuDevice &operator=(const WgpuDevice &) = delete;

    /**
     * @brief Opens the fastest adapter that can present to @p surface.
     * @throws AuraException when there is none, so the engine can fall back to another backend.
     */
    void open(WGPUSurface surface);

    [[nodiscard]] WGPUInstance instance() const noexcept
    {
        return _instance.get();
    }
    [[nodiscard]] WGPUAdapter adapter() const noexcept
    {
        return _adapter.get();
    }
    [[nodiscard]] WGPUDevice device() const noexcept
    {
        return _device.get();
    }
    [[nodiscard]] WGPUQueue queue() const noexcept
    {
        return _queue.get();
    }
    [[nodiscard]] const WGPULimits &limits() const noexcept
    {
        return _limits;
    }
    [[nodiscard]] bool has(WGPUFeatureName feature) const noexcept;
    /// Nanoseconds per timestamp tick: 1 by the standard, but wgpu-native hands out the GPU's own ticks.
    [[nodiscard]] f64 timestampPeriod() const noexcept;
    //! The driver took the device away (a reset, an unplugged GPU); nothing drawn from here on is shown.
    [[nodiscard]] bool lost() const noexcept
    {
        return _lost.load(std::memory_order_acquire);
    }

    /// Submits @p commands as one frame, then waits until the GPU is at most kFramesInFlight frames behind.
    void submitFrame(WGPUCommandBuffer commands);
    /// Submits work that belongs to no frame: a mip chain, a readback.
    void submit(WGPUCommandBuffer commands);
    /// Whether waitIdle() and read() can block: everywhere but in a browser, where the GPU answers between frames.
    [[nodiscard]] static bool canWait() noexcept;
    /// Everything submitted so far is done when this returns. A no-op where canWait() is false.
    void waitIdle();
    /// Copies @p out.size() bytes out of @p buffer (MapRead), blocking until the GPU has written them.
    /// @return false where canWait() is false, or when the mapping failed.
    bool read(WGPUBuffer buffer, std::span<std::byte> out);
    /// Delivers the callbacks that are due, without waiting.
    void poll();

    /**
     * @brief Runs @p create and reports whether the API accepted what it made.
     *
     * WebGPU creation calls never fail directly: they return an object that is invalid, and the error comes
     * separately. https://www.w3.org/TR/webgpu/#error-scopes
     *
     * @param what Names the object in the log.
     * @return false, logged, when validation failed. In a browser the verdict comes later than this call returns, so
     *         there it is always true and a failure is only logged.
     */
    bool accepted(std::string_view what, const std::function<void()> &create);

    /// A WGSL module, or an empty Ref (logged with the compiler's message) when it does not compile.
    [[nodiscard]] Ref<WGPUShaderModule> createShader(std::string_view label, std::string_view wgsl);

    /// A buffer of @p bytes, rounded up to the 4 the API copies in; @p initial fills its start, the rest is zero.
    [[nodiscard]] Ref<WGPUBuffer> createBuffer(std::string_view label, u64 bytes, WGPUBufferUsage usage,
                                               std::span<const std::byte> initial = {});

  private:
    void _requestAdapter(WGPUSurface surface);
    void _requestDevice();

    Ref<WGPUInstance> _instance;
    Ref<WGPUAdapter> _adapter;
    Ref<WGPUDevice> _device;
    Ref<WGPUQueue> _queue;
    WGPULimits _limits{};
    //! Set by the device-lost callback, which may run on any thread (WGPUCallbackMode_AllowSpontaneous), while the
    //! render thread reads it: https://webgpu-native.github.io/webgpu-headers/Asynchronous-Operations.html
    std::atomic<bool> _lost{false};
    //! The submission that ended each of the last frames, oldest at _frame.
    std::array<u64, kFramesInFlight> _submissions{};
    u64 _frame = 0;
};

} // namespace webgpu
} // namespace aura3d

#endif // WGPUDEVICE_H
