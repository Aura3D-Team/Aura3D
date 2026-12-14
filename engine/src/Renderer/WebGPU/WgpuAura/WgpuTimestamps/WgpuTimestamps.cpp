#include "aura/Renderer/WebGPU/WgpuAura/WgpuTimestamps/WgpuTimestamps.h"

#include <algorithm>
#include <span>

namespace aura3d
{
namespace webgpu
{

WgpuTimestamps::WgpuTimestamps(WgpuDevice &device) : _device(device)
{
    WGPUQuerySetDescriptor descriptor = WGPU_QUERY_SET_DESCRIPTOR_INIT;
    descriptor.label = text("Aura3D frame timing");
    descriptor.type = WGPUQueryType_Timestamp;
    descriptor.count = kPasses * 2;
    _queries = Ref{wgpuDeviceCreateQuerySet(device.device(), &descriptor)};
    _resolved =
        device.createBuffer("Aura3D frame timing", kBytes, WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc);
    _result->nanosPerTick = device.timestampPeriod();
}

const WGPUPassTimestampWrites *WgpuTimestamps::nextPass()
{
    if (_passes == kPasses)
        return nullptr;
    _writes = WGPU_PASS_TIMESTAMP_WRITES_INIT;
    _writes.querySet = _queries.get();
    _writes.beginningOfPassWriteIndex = _passes * 2;
    _writes.endOfPassWriteIndex = _passes * 2 + 1;
    ++_passes;
    return &_writes;
}

void WgpuTimestamps::resolve(WGPUCommandEncoder encoder)
{
    const u32 passes = std::exchange(_passes, 0);
    if (passes == 0)
        return;
    auto free = std::ranges::find(_readbacks, false,
                                  [](const auto &readback)
                                  {
                                      return readback->busy;
                                  });
    if (free == _readbacks.end())
    {
        auto readback = std::make_shared<Readback>();
        readback->buffer = _device.createBuffer("Aura3D frame timing readback", kBytes,
                                                WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
        readback->result = _result;
        free = _readbacks.insert(_readbacks.end(), std::move(readback));
    }
    _pending = *free;
    _pending->busy = true;
    _pending->passes = passes;
    const u64 bytes = u64{passes} * 2 * sizeof(u64);
    wgpuCommandEncoderResolveQuerySet(encoder, _queries.get(), 0, passes * 2, _resolved.get(), 0);
    wgpuCommandEncoderCopyBufferToBuffer(encoder, _resolved.get(), 0, _pending->buffer.get(), 0, bytes);
}

void WgpuTimestamps::submitted()
{
    if (!_pending)
        return;
    const std::shared_ptr<Readback> readback = std::move(_pending);
    _pending.reset();
    WGPUBufferMapCallbackInfo callback = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    callback.mode = WGPUCallbackMode_AllowSpontaneous;
    callback.userdata1 = new std::shared_ptr<Readback>(readback);
    callback.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *to, void *)
    {
        const std::unique_ptr<std::shared_ptr<Readback>> owned(static_cast<std::shared_ptr<Readback> *>(to));
        Readback &done = **owned;
        Result &result = *done.result;
        const auto *ticks = status == WGPUMapAsyncStatus_Success
                                ? static_cast<const u64 *>(wgpuBufferGetConstMappedRange(done.buffer.get(), 0, kBytes))
                                : nullptr;
        u64 first = ~u64{0}, last = 0;
        if (ticks)
            for (const u64 tick : std::span{ticks, usize{done.passes} * 2})
                if (tick != 0)
                    first = std::min(first, tick), last = std::max(last, tick);
        if (last > first)
        {
            result.timing.frameMillis = static_cast<f64>(last - first) * result.nanosPerTick / 1.0e6;
            result.timing.available = true;
            ++result.count;
        }
        else
            ++result.timing.droppedSamples;
        if (status == WGPUMapAsyncStatus_Success)
            wgpuBufferUnmap(done.buffer.get());
        done.busy = false;
    };
    (void)wgpuBufferMapAsync(readback->buffer.get(), WGPUMapMode_Read, 0, kBytes, callback);
}

GpuTimingStats WgpuTimestamps::latest() const noexcept
{
    return _result->timing;
}

u64 WgpuTimestamps::resolved() const noexcept
{
    return _result->count;
}

} // namespace webgpu
} // namespace aura3d
