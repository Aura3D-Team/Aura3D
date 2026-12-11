#include "aura/Renderer/WebGPU/WgpuAura/WgpuFrameArena/WgpuFrameArena.h"

#include <algorithm>
#include <bit>

namespace aura3d
{
namespace webgpu
{

WgpuFrameArena::Block *WgpuFrameArena::_grow(usize bytes)
{
    const usize size = std::bit_ceil(std::max(bytes, kFirstBlock));
    auto block = std::make_unique<Block>();
    block->buffer = _device.createBuffer("Aura3D frame", size,
                                         WGPUBufferUsage_Uniform | WGPUBufferUsage_Storage | WGPUBufferUsage_Vertex |
                                             WGPUBufferUsage_Index | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
    if (!block->buffer)
        return nullptr;
    block->bytes.resize(size);
    return _blocks.emplace_back(std::move(block)).get();
}

WgpuFrameArena::Slice WgpuFrameArena::allocate(usize bytes, usize alignment)
{
    Block *block = _blocks.empty() ? nullptr : _blocks.back().get();
    usize offset = block ? alignUp(block->used, alignment) : 0;
    if (!block || offset + bytes > block->bytes.size())
    {
        block = _grow(bytes);
        offset = 0;
        if (!block)
            return {};
    }
    block->used = offset + bytes;
    return {block, static_cast<u32>(offset), std::span{block->bytes}.subspan(offset, bytes)};
}

WgpuFrameArena::Slice WgpuFrameArena::store(std::span<const std::byte> data, usize alignment)
{
    Slice slice = allocate(data.size(), alignment);
    if (slice)
        std::ranges::copy(data, slice.bytes.begin());
    return slice;
}

void WgpuFrameArena::shrink(Slice &slice, usize bytes) noexcept
{
    slice.block->used = slice.offset + bytes;
    slice.bytes = slice.bytes.first(bytes);
}

void WgpuFrameArena::flush()
{
    for (const std::unique_ptr<Block> &block : _blocks)
        if (block->used > 0)
            wgpuQueueWriteBuffer(_device.queue(), block->buffer.get(), 0, block->bytes.data(), alignUp(block->used, 4));
}

void WgpuFrameArena::reset()
{
    if (_blocks.size() > 1)
    {
        usize total = 0;
        for (const std::unique_ptr<Block> &block : _blocks)
            total += block->used;
        _blocks.clear();
        (void)_grow(total);
    }
    if (!_blocks.empty())
        _blocks.front()->used = 0;
}

} // namespace webgpu
} // namespace aura3d
