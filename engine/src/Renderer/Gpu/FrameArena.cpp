#include "aura/Renderer/Gpu/FrameArena.h"

#include <algorithm>
#include <bit>

namespace aura3d
{
namespace gpu
{

ArenaBlock *FrameArena::_grow(usize bytes)
{
    std::unique_ptr<ArenaBlock> block = _makeBlock(std::bit_ceil(std::max(bytes + kTail, kFirstBlock)));
    return block ? _blocks.emplace_back(std::move(block)).get() : nullptr;
}

Slice FrameArena::allocate(usize bytes, usize alignment)
{
    ArenaBlock *block = _blocks.empty() ? nullptr : _blocks.back().get();
    usize offset = block ? static_cast<usize>(alignUp(block->used, alignment)) : 0;
    if (!block || offset + bytes + kTail > block->bytes.size())
    {
        block = _grow(bytes);
        offset = 0;
        if (!block)
            return {};
    }
    block->used = offset + bytes;
    return {block, static_cast<u32>(offset), block->bytes.subspan(offset, bytes)};
}

Slice FrameArena::store(std::span<const std::byte> data, usize alignment)
{
    Slice slice = allocate(data.size(), alignment);
    if (slice)
        std::ranges::copy(data, slice.bytes.begin());
    return slice;
}

void FrameArena::shrink(Slice &slice, usize bytes) noexcept
{
    slice.block->used = slice.offset + bytes;
    slice.bytes = slice.bytes.first(bytes);
}

void FrameArena::reset()
{
    if (_blocks.size() > 1)
    {
        usize total = 0;
        for (const std::unique_ptr<ArenaBlock> &block : _blocks)
            total += block->used;
        _blocks.clear();
        (void)_grow(total);
    }
    if (!_blocks.empty())
        _blocks.front()->used = 0;
}

} // namespace gpu
} // namespace aura3d
