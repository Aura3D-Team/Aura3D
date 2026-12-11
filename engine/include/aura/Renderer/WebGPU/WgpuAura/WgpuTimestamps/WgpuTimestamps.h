#ifndef WGPUTIMESTAMPS_H
#define WGPUTIMESTAMPS_H

#pragma once

#include <memory>
#include <vector>

#include "aura/Core/Profiling/GpuTiming.h"
#include "aura/Renderer/WebGPU/WgpuAura/WgpuDevice/WgpuDevice.h"

namespace aura3d
{
namespace webgpu
{

/**
 * @class WgpuTimestamps
 * @brief GPU time of a frame, from timestamps at the start and end of each of its passes.
 *
 * WebGPU writes timestamps at pass boundaries only, so a frame lasts from its first pass's start to its last one's end
 * and copies outside passes go uncounted. Results are mapped without waiting, a few frames later.
 * https://www.w3.org/TR/webgpu/#timestamp
 */
class WgpuTimestamps
{
  public:
    //! @p device must have WGPUFeatureName_TimestampQuery.
    explicit WgpuTimestamps(WgpuDevice &device);

    /// What the next pass of this frame should write; null once the frame has more passes than queries.
    [[nodiscard]] const WGPUPassTimestampWrites *nextPass();
    /// Records the copy of this frame's results, after its last pass and before its encoder is finished.
    void resolve(WGPUCommandEncoder encoder);
    /// Asks for the results once the frame was submitted.
    void submitted();

    /// The last frame whose results arrived.
    [[nodiscard]] GpuTimingStats latest() const noexcept;
    /// Frames whose results arrived so far.
    [[nodiscard]] u64 resolved() const noexcept;

  private:
    static constexpr u32 kPasses = 32;
    static constexpr u64 kBytes = u64{kPasses} * 2 * sizeof(u64);

    //! Shared with the map callback, which can outlive this object.
    struct Result
    {
        GpuTimingStats timing;
        f64 nanosPerTick = 1.0;
        u64 count = 0;
    };
    struct Readback
    {
        Ref<WGPUBuffer> buffer;
        u32 passes = 0;
        bool busy = false;
        std::shared_ptr<Result> result;
    };

    WgpuDevice &_device;
    Ref<WGPUQuerySet> _queries;
    Ref<WGPUBuffer> _resolved;
    std::vector<std::shared_ptr<Readback>> _readbacks;
    std::shared_ptr<Readback> _pending;
    std::shared_ptr<Result> _result = std::make_shared<Result>();
    WGPUPassTimestampWrites _writes{};
    u32 _passes = 0;
};

} // namespace webgpu
} // namespace aura3d

#endif // WGPUTIMESTAMPS_H
