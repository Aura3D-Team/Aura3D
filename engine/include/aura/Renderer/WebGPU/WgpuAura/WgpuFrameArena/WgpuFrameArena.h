#ifndef WGPUFRAMEARENA_H
#define WGPUFRAMEARENA_H

#pragma once

#include <cstddef>
#include <memory>
#include <span>
#include <vector>

#include "aura/Renderer/WebGPU/WgpuAura/WgpuDevice/WgpuDevice.h"

namespace aura3d
{
namespace webgpu
{

/**
 * @class WgpuFrameArena
 * @brief Memory for what lives one frame: cameras, instances, batch geometry, constants, and bytes on their way to a
 *        longer-lived buffer.
 *
 * Draws write into ordinary memory, and flush() sends all of it with one wgpuQueueWriteBuffer() per block just before
 * the frame is submitted. The queue orders that write after the frames before it, so one copy of each block serves
 * every frame in flight, with no fence to ask.
 * https://toji.dev/webgpu-best-practices/buffer-uploads.html#when-in-doubt-writebuffer
 */
class WgpuFrameArena
{
  public:
    /// One GPU buffer and the memory it is filled from.
    struct Block
    {
        Ref<WGPUBuffer> buffer;
        std::vector<std::byte> bytes;
        usize used = 0;
        //! Bind groups over this block, by whatever key their owner finds them again with; they die with it.
        std::vector<std::pair<u64, Ref<WGPUBindGroup>>> bindGroups;
    };

    struct Slice
    {
        Block *block = nullptr; //!< Null when the device had no memory for it.
        u32 offset = 0;
        std::span<std::byte> bytes; //!< Write here, before the frame ends.

        [[nodiscard]] WGPUBuffer buffer() const noexcept
        {
            return block->buffer.get();
        }
        explicit operator bool() const noexcept
        {
            return block != nullptr;
        }
    };

    explicit WgpuFrameArena(WgpuDevice &device) : _device(device)
    {
    }

    /// @p bytes at a multiple of @p alignment, valid until the next reset().
    [[nodiscard]] Slice allocate(usize bytes, usize alignment);
    /// allocate() filled with @p data.
    [[nodiscard]] Slice store(std::span<const std::byte> data, usize alignment);
    /// Gives back the end of @p slice, the last one allocated, past its first @p bytes.
    static void shrink(Slice &slice, usize bytes) noexcept;

    /// Sends what was written to the GPU; call before submitting the commands that read it.
    void flush();
    /// Forgets the frame. One that spilled into several blocks gets a single one big enough from here on.
    void reset();

  private:
    static constexpr usize kFirstBlock = usize{1} << 18U;

    Block *_grow(usize bytes);

    WgpuDevice &_device;
    //! By pointer: a Slice keeps one while the list grows.
    std::vector<std::unique_ptr<Block>> _blocks;
};

} // namespace webgpu
} // namespace aura3d

#endif // WGPUFRAMEARENA_H
