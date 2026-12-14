#ifndef AURA_GPU_FRAME_ARENA_H
#define AURA_GPU_FRAME_ARENA_H

#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <span>
#include <vector>

#include "aura/aura.h"

namespace aura3d
{
namespace gpu
{

/// One GPU buffer of a FrameArena. A backend derives its own, holding the buffer and what binds it.
struct ArenaBlock
{
    std::span<std::byte> bytes; //!< What the CPU writes: mapped memory, or a copy the backend uploads. Write it only.
    usize used = 0;

    ArenaBlock() = default;
    virtual ~ArenaBlock() = default;
    ArenaBlock(const ArenaBlock &) = delete;
    ArenaBlock &operator=(const ArenaBlock &) = delete;
};

/// A piece of a block, until the arena is reset.
struct Slice
{
    ArenaBlock *block = nullptr;
    u32 offset = 0;
    std::span<std::byte> bytes;

    explicit operator bool() const noexcept
    {
        return block != nullptr;
    }
};

/**
 * @class FrameArena
 * @brief Memory for what lives one frame: cameras, instance matrices, batches, constants, staged copies.
 *
 * Allocating is moving an offset. Everything of a frame usually lands in one buffer, so draws differ in offsets and
 * rarely in what is bound. A frame that needs more gets further blocks, and the next one a single block that holds it
 * all.
 * https://docs.vulkan.org/samples/latest/samples/performance/constant_data/README.html
 */
class FrameArena
{
  public:
    /// Makes a block of that many bytes; null when the device has no memory for it.
    using MakeBlock = std::function<std::unique_ptr<ArenaBlock>(usize bytes)>;

    /// Bytes at the end of every block that are never handed out, so a binding of this size fits after any offset that
    /// was.
    static constexpr usize kTail = 4096;

    explicit FrameArena(MakeBlock makeBlock) : _makeBlock(std::move(makeBlock))
    {
    }

    /// @p bytes at a multiple of @p alignment; empty when the device is out of memory.
    [[nodiscard]] Slice allocate(usize bytes, usize alignment);
    /// allocate() filled with @p data.
    [[nodiscard]] Slice store(std::span<const std::byte> data, usize alignment);
    /// Gives back the end of @p slice, the last one allocated, past its first @p bytes.
    static void shrink(Slice &slice, usize bytes) noexcept;

    /// Forgets the frame, which the GPU must be done with where blocks are mapped memory.
    void reset();

    [[nodiscard]] std::span<const std::unique_ptr<ArenaBlock>> blocks() const noexcept
    {
        return _blocks;
    }

  private:
    static constexpr usize kFirstBlock = usize{1} << 18U;

    ArenaBlock *_grow(usize bytes);

    MakeBlock _makeBlock;
    std::vector<std::unique_ptr<ArenaBlock>> _blocks;
};

/// @p value up to the next multiple of @p alignment.
[[nodiscard]] constexpr u64 alignUp(u64 value, u64 alignment) noexcept
{
    return (value + alignment - 1) / alignment * alignment;
}

} // namespace gpu
} // namespace aura3d

#endif // AURA_GPU_FRAME_ARENA_H
