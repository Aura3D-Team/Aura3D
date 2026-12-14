#include "aura/Renderer/WebGPU/WgpuAura/WgpuDevice/WgpuDevice.h"

#include <array>
#include <cstring>
#include <memory>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
//! The page's Module.preinitializedWebGPUDevice; in the port's library_webgpu.js but in no header of its own.
extern "C" WGPUDevice emscripten_webgpu_get_device(void);
#else
#include <webgpu/wgpu.h>
#endif

#include "aura/Core/AuraException/AuraException.h"
#include "aura/Core/Profiling/FrameProfiler.h"
#include "aura/Renderer/Gpu/GpuTypes.h"

namespace aura3d
{
namespace webgpu
{

namespace
{

//! Handed to a callback that may run after the code that asked has moved on, as it does in a browser.
struct ErrorReport
{
    std::string what;
    usize answered = 0; //!< Error scopes popped so far.
    bool failed = false;
};

const char *typeName(WGPUErrorType type) noexcept
{
    switch (type)
    {
    case WGPUErrorType_Validation:
        return "validation";
    case WGPUErrorType_OutOfMemory:
        return "out of memory";
    case WGPUErrorType_Internal:
        return "internal";
    default:
        return "unknown";
    }
}

void onUncapturedError(WGPUDevice const *, WGPUErrorType type, WGPUStringView message, void *, void *)
{
    gpu::countApiError();
    INK_ERROR << "WebGPU " << typeName(type) << " error: " << text(message);
}

void onDeviceLost(WGPUDevice const *, WGPUDeviceLostReason reason, WGPUStringView message, void *lost, void *)
{
    //! Our own release of the device reports here too.
    if (reason == WGPUDeviceLostReason_Destroyed || reason == WGPUDeviceLostReason_CallbackCancelled)
        return;
    static_cast<std::atomic<bool> *>(lost)->store(true, std::memory_order_release);
    INK_ERROR << "WebGPU device lost: " << text(message);
}

#ifndef __EMSCRIPTEN__
void onLog(WGPULogLevel level, WGPUStringView message, void *)
{
    if (level == WGPULogLevel_Error)
        INK_ERROR << "wgpu: " << text(message);
    else
        INK_WARN << "wgpu: " << text(message);
}
#endif

} // namespace

WgpuDevice::WgpuDevice([[maybe_unused]] const NativeWindow &window)
{
    WGPUInstanceDescriptor descriptor = WGPU_INSTANCE_DESCRIPTOR_INIT;
#ifndef __EMSCRIPTEN__
    wgpuSetLogCallback(onLog, nullptr);
    wgpuSetLogLevel(WGPULogLevel_Warn);

    //! Every backend wgpu was built with. Without the connection its OpenGL backend opens a display that has no
    //! windows. https://docs.rs/wgpu/latest/wgpu/struct.InstanceDescriptor.html
    // NOLINTNEXTLINE(bugprone-invalid-enum-default-initialization): sType is set below.
    WGPUInstanceExtras extras{};
    extras.chain.sType = static_cast<WGPUSType>(WGPUSType_InstanceExtras);
    if (window.system == NativeWindow::System::Wayland)
    {
        extras.displayHandle.type = WGPUNativeDisplayHandleType_Wayland;
        extras.displayHandle.data.wayland.display = window.connection;
    }
    else if (window.system == NativeWindow::System::Xlib)
    {
        extras.displayHandle.type = WGPUNativeDisplayHandleType_Xlib;
        extras.displayHandle.data.xlib.display = window.connection;
    }
    descriptor.nextInChain = &extras.chain;
#endif
    _instance = Ref{wgpuCreateInstance(&descriptor)};
    if (!_instance)
        throw AuraException("WebGPU: no instance");
}

WgpuDevice::~WgpuDevice()
{
    waitIdle();
}

void WgpuDevice::open(WGPUSurface surface)
{
    _requestAdapter(surface);
    _requestDevice();
    _queue = Ref{wgpuDeviceGetQueue(_device.get())};
    _limits = WGPU_LIMITS_INIT;
    if (wgpuDeviceGetLimits(_device.get(), &_limits) != WGPUStatus_Success)
        throw AuraException("WebGPU: the device reports no limits");
}

#ifdef __EMSCRIPTEN__

void WgpuDevice::_requestAdapter(WGPUSurface)
{
    //! The page chose it along with the device.
}

void WgpuDevice::_requestDevice()
{
    const bool given = MAIN_THREAD_EM_ASM_INT({ return Module['preinitializedWebGPUDevice'] ? 1 : 0; }) != 0;
    if (!given)
        throw AuraException("WebGPU: the page passed no Module.preinitializedWebGPUDevice; this browser has no WebGPU, "
                            "or the page does not request a device before starting the module (see index.html)");
    _device = Ref{emscripten_webgpu_get_device()};
    INK_INFO << "GPU: the browser's WebGPU";
}

bool WgpuDevice::canWait() noexcept
{
    return false;
}

void WgpuDevice::submitFrame(WGPUCommandBuffer commands)
{
    //! The browser paces frames with requestAnimationFrame(), and holds them back itself when the GPU falls behind.
    submit(commands);
}

void WgpuDevice::submit(WGPUCommandBuffer commands)
{
    wgpuQueueSubmit(_queue.get(), 1, &commands);
}

void WgpuDevice::waitIdle()
{
}

f64 WgpuDevice::timestampPeriod() const noexcept
{
    return 1.0;
}

void WgpuDevice::poll()
{
    wgpuInstanceProcessEvents(_instance.get());
}

#else

void WgpuDevice::_requestAdapter(WGPUSurface surface)
{
    WGPURequestAdapterOptions options = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
    options.powerPreference = WGPUPowerPreference_HighPerformance;
    options.compatibleSurface = surface;

    struct Answer
    {
        WGPUAdapter adapter = nullptr;
        std::string message;
    } answer;
    WGPURequestAdapterCallbackInfo callback = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    callback.mode = WGPUCallbackMode_AllowSpontaneous;
    callback.userdata1 = &answer;
    callback.callback = [](WGPURequestAdapterStatus, WGPUAdapter adapter, WGPUStringView message, void *to, void *)
    {
        *static_cast<Answer *>(to) = {adapter, std::string{text(message)}};
    };
    //! wgpu-native answers before this returns.
    (void)wgpuInstanceRequestAdapter(_instance.get(), &options, callback);
    _adapter = Ref{answer.adapter};
    if (!_adapter)
        throw AuraException("WebGPU: no adapter can present to this window: " + answer.message);

    WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
    if (wgpuAdapterGetInfo(_adapter.get(), &info) == WGPUStatus_Success)
    {
        const char *api = info.backendType == WGPUBackendType_Vulkan     ? "Vulkan"
                          : info.backendType == WGPUBackendType_Metal    ? "Metal"
                          : info.backendType == WGPUBackendType_D3D12    ? "Direct3D 12"
                          : info.backendType == WGPUBackendType_OpenGL   ? "OpenGL"
                          : info.backendType == WGPUBackendType_OpenGLES ? "OpenGL ES"
                                                                         : "unknown";
        INK_INFO << "GPU: " << text(info.device) << " through wgpu over " << api;
        wgpuAdapterInfoFreeMembers(info);
    }
}

void WgpuDevice::_requestDevice()
{
    //! All of the adapter's limits rather than the portable defaults: nothing here depends on one being low, and big
    //! textures and buffers do depend on it being high. https://www.w3.org/TR/webgpu/#limits
    WGPULimits limits = WGPU_LIMITS_INIT;
    wgpuAdapterGetLimits(_adapter.get(), &limits);

    std::vector<WGPUFeatureName> features;
    for (const WGPUFeatureName wanted : {WGPUFeatureName_TimestampQuery, WGPUFeatureName_IndirectFirstInstance})
        if (wgpuAdapterHasFeature(_adapter.get(), wanted))
            features.push_back(wanted);

    WGPUDeviceDescriptor descriptor = WGPU_DEVICE_DESCRIPTOR_INIT;
    descriptor.label = text("Aura3D");
    descriptor.requiredFeatures = features.data();
    descriptor.requiredFeatureCount = features.size();
    descriptor.requiredLimits = &limits;
    descriptor.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowSpontaneous;
    descriptor.deviceLostCallbackInfo.callback = onDeviceLost;
    descriptor.deviceLostCallbackInfo.userdata1 = &_lost;
    descriptor.uncapturedErrorCallbackInfo.callback = onUncapturedError;

    struct Answer
    {
        WGPUDevice device = nullptr;
        std::string message;
    } answer;
    WGPURequestDeviceCallbackInfo callback = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    callback.mode = WGPUCallbackMode_AllowSpontaneous;
    callback.userdata1 = &answer;
    callback.callback = [](WGPURequestDeviceStatus, WGPUDevice device, WGPUStringView message, void *to, void *)
    {
        *static_cast<Answer *>(to) = {device, std::string{text(message)}};
    };
    (void)wgpuAdapterRequestDevice(_adapter.get(), &descriptor, callback);
    _device = Ref{answer.device};
    if (!_device)
        throw AuraException("WebGPU: the adapter gave no device: " + answer.message);
}

bool WgpuDevice::canWait() noexcept
{
    return true;
}

void WgpuDevice::submitFrame(WGPUCommandBuffer commands)
{
    u64 &oldest = _submissions[_frame % kFramesInFlight];
    const u64 waitFor = _frame < kFramesInFlight ? 0 : oldest;
    oldest = wgpuQueueSubmitForIndex(_queue.get(), 1, &commands);
    ++_frame;
    if (waitFor == 0)
    {
        poll();
        return;
    }
    //! Also what hands finished staging memory back to wgpu, so it has to run even when nothing is waited for.
    AURA_FRAME_SCOPE(FramePhase::WaitFence);
    wgpuDevicePoll(_device.get(), true, &waitFor);
}

void WgpuDevice::submit(WGPUCommandBuffer commands)
{
    wgpuQueueSubmit(_queue.get(), 1, &commands);
}

void WgpuDevice::waitIdle()
{
    if (_device)
        wgpuDevicePoll(_device.get(), true, nullptr);
}

f64 WgpuDevice::timestampPeriod() const noexcept
{
    return static_cast<f64>(wgpuQueueGetTimestampPeriod(_queue.get()));
}

void WgpuDevice::poll()
{
    wgpuDevicePoll(_device.get(), false, nullptr);
}

#endif

bool WgpuDevice::has(WGPUFeatureName feature) const noexcept
{
    return wgpuDeviceHasFeature(_device.get(), feature);
}

bool WgpuDevice::read(WGPUBuffer buffer, std::span<std::byte> out)
{
    if (!canWait())
    {
        INK_ERROR << "WebGPU: a browser cannot block for the GPU, so nothing can be read back here";
        return false;
    }
    struct Answer
    {
        bool done = false;
        bool mapped = false;
    } answer;
    WGPUBufferMapCallbackInfo callback = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    callback.mode = WGPUCallbackMode_AllowSpontaneous;
    callback.userdata1 = &answer;
    callback.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *to, void *)
    {
        *static_cast<Answer *>(to) = {true, status == WGPUMapAsyncStatus_Success};
    };
    const usize bytes = alignUp(out.size(), 4);
    (void)wgpuBufferMapAsync(buffer, WGPUMapMode_Read, 0, bytes, callback);
    while (!answer.done)
        waitIdle();
    const void *mapped = answer.mapped ? wgpuBufferGetConstMappedRange(buffer, 0, bytes) : nullptr;
    if (mapped)
        std::memcpy(out.data(), mapped, out.size());
    if (answer.mapped)
        wgpuBufferUnmap(buffer);
    return mapped != nullptr;
}

bool WgpuDevice::accepted(std::string_view what, const std::function<void()> &create)
{
    //! Validation for what was asked, out-of-memory for whether the device could give it: a failed create returns an
    //! error object, not null, and only a scope tells. https://www.w3.org/TR/webgpu/#error-scopes
    constexpr std::array kFilters{WGPUErrorFilter_OutOfMemory, WGPUErrorFilter_Validation};
    for (const WGPUErrorFilter filter : kFilters)
        wgpuDevicePushErrorScope(_device.get(), filter);
    create();

    //! Shared with the callbacks, which in a browser outlive this call.
    const auto report = std::make_shared<ErrorReport>(ErrorReport{.what = std::string{what}});
    for (usize pop = 0; pop < kFilters.size(); ++pop)
    {
        WGPUPopErrorScopeCallbackInfo callback = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
        callback.mode = WGPUCallbackMode_AllowSpontaneous;
        callback.userdata1 = new std::shared_ptr<ErrorReport>(report);
        callback.callback = [](WGPUPopErrorScopeStatus, WGPUErrorType type, WGPUStringView message, void *to, void *)
        {
            const std::unique_ptr<std::shared_ptr<ErrorReport>> owned(static_cast<std::shared_ptr<ErrorReport> *>(to));
            ErrorReport &answer = **owned;
            ++answer.answered;
            if (type == WGPUErrorType_NoError)
                return;
            answer.failed = true;
            INK_ERROR << "WebGPU: " << answer.what << " rejected: " << text(message);
        };
        (void)wgpuDevicePopErrorScope(_device.get(), callback);
    }
    //! wgpu-native answers by the next poll; a browser later, so there a failure only shows in the log.
    if (report->answered < kFilters.size())
        poll();
    return !report->failed;
}

Ref<WGPUShaderModule> WgpuDevice::createShader(std::string_view label, std::string_view wgsl)
{
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = text(wgsl);
    WGPUShaderModuleDescriptor descriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    descriptor.nextInChain = &source.chain;
    descriptor.label = text(label);

    Ref<WGPUShaderModule> shader;
    if (!accepted(label,
                  [&]
                  {
                      shader = Ref{wgpuDeviceCreateShaderModule(_device.get(), &descriptor)};
                  }))
        shader.reset();
    return shader;
}

Ref<WGPUBuffer> WgpuDevice::createBuffer(std::string_view label, u64 bytes, WGPUBufferUsage usage,
                                         std::span<const std::byte> initial)
{
    WGPUBufferDescriptor descriptor = WGPU_BUFFER_DESCRIPTOR_INIT;
    descriptor.label = text(label);
    descriptor.usage = usage;
    descriptor.size = alignUp(bytes, 4);
    descriptor.mappedAtCreation = !initial.empty();
    if (descriptor.size > _limits.maxBufferSize)
    {
        INK_ERROR << "WebGPU: " << label << " wants " << bytes << " bytes; this device allows "
                  << _limits.maxBufferSize;
        return {};
    }
    Ref<WGPUBuffer> buffer;
    if (!accepted(label,
                  [&]
                  {
                      buffer = Ref{wgpuDeviceCreateBuffer(_device.get(), &descriptor)};
                  }))
        buffer.reset();
    if (!buffer || initial.empty())
        return buffer;
    //! Created mapped, so the contents need no staging copy of ours:
    //! https://www.w3.org/TR/webgpu/#dom-gpubufferdescriptor-mappedatcreation
    void *mapped = wgpuBufferGetMappedRange(buffer.get(), 0, descriptor.size);
    if (!mapped)
        return {};
    std::memcpy(mapped, initial.data(), initial.size());
    wgpuBufferUnmap(buffer.get());
    return buffer;
}

} // namespace webgpu
} // namespace aura3d
