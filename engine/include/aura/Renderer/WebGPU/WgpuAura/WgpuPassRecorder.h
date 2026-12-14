#ifndef WGPUPASSRECORDER_H
#define WGPUPASSRECORDER_H

#pragma once

#include <algorithm>
#include <array>
#include <initializer_list>
#include <span>
#include <utility>

#include "aura/Renderer/WebGPU/WgpuAura/WgpuCore.h"

namespace aura3d
{
namespace webgpu
{

/**
 * @class WgpuPassRecorder
 * @brief An open render pass that skips setting what is already set.
 *
 * Every call into WebGPU is validated, in a browser across a process boundary, so a redundant one costs as much as a
 * useful one. What is set stays set when the pipeline changes: https://www.w3.org/TR/webgpu/#programmable-passes
 */
class WgpuPassRecorder
{
  public:
    static constexpr u32 kGroups = 3;

    void open(WGPURenderPassEncoder pass)
    {
        *this = {};
        _pass = Ref{pass};
    }

    void close()
    {
        wgpuRenderPassEncoderEnd(_pass.get());
        *this = {};
    }

    [[nodiscard]] WGPURenderPassEncoder get() const noexcept
    {
        return _pass.get();
    }

    explicit operator bool() const noexcept
    {
        return static_cast<bool>(_pass);
    }

    void setPipeline(WGPURenderPipeline pipeline)
    {
        if (std::exchange(_pipeline, pipeline) != pipeline)
            wgpuRenderPassEncoderSetPipeline(_pass.get(), pipeline);
    }

    void setGroup(u32 index, WGPUBindGroup group, std::initializer_list<u32> offsets = {})
    {
        Group &set = _groups[index];
        if (set.group == group && std::ranges::equal(offsets, std::span{set.offsets}.first(offsets.size())))
            return;
        set.group = group;
        std::ranges::copy(offsets, set.offsets.begin());
        wgpuRenderPassEncoderSetBindGroup(_pass.get(), index, group, offsets.size(), offsets.begin());
    }

    void setVertices(WGPUBuffer buffer)
    {
        if (std::exchange(_vertices, buffer) != buffer)
            wgpuRenderPassEncoderSetVertexBuffer(_pass.get(), 0, buffer, 0, WGPU_WHOLE_SIZE);
    }

    void setIndices(WGPUBuffer buffer, WGPUIndexFormat format)
    {
        if (_indices == buffer && _indexFormat == format)
            return;
        _indices = buffer;
        _indexFormat = format;
        wgpuRenderPassEncoderSetIndexBuffer(_pass.get(), buffer, format, 0, WGPU_WHOLE_SIZE);
    }

  private:
    struct Group
    {
        WGPUBindGroup group = nullptr;
        std::array<u32, 2> offsets{};
    };

    Ref<WGPURenderPassEncoder> _pass;
    WGPURenderPipeline _pipeline = nullptr;
    std::array<Group, kGroups> _groups{};
    WGPUBuffer _vertices = nullptr;
    WGPUBuffer _indices = nullptr;
    WGPUIndexFormat _indexFormat = WGPUIndexFormat_Undefined;
};

} // namespace webgpu
} // namespace aura3d

#endif // WGPUPASSRECORDER_H
