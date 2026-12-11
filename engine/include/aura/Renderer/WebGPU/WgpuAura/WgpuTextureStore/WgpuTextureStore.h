#ifndef WGPUTEXTURESTORE_H
#define WGPUTEXTURESTORE_H

#pragma once

#include <span>
#include <utility>
#include <vector>

#include "aura/Renderer/RenderHandles.h"
#include "aura/Renderer/Texture.h"
#include "aura/Renderer/WebGPU/WgpuAura/WgpuDevice/WgpuDevice.h"

namespace aura3d
{
namespace webgpu
{

[[nodiscard]] WGPUTextureFormat nativeFormat(TextureFormat format) noexcept;

/**
 * @class WgpuTextureStore
 * @brief Every texture behind a TextureHandle, the samplers they share, and mipmap generation.
 *
 * https://www.w3.org/TR/webgpu/#texture-interface
 */
class WgpuTextureStore
{
  public:
    struct Entry
    {
        Ref<WGPUTexture> texture;
        Ref<WGPUTextureView> view;     //!< Every level.
        WGPUSampler sampler = nullptr; //!< Shared: see samplerFor().
        u32 width = 0;
        u32 height = 0;
        TextureFormat format = TextureFormat::Rgba8Unorm;
        bool updatable = false; //!< updateRegion() takes it: RGBA8, one level, not a render target.
    };

    explicit WgpuTextureStore(WgpuDevice &device);

    /// @p pixels is level 0, tightly packed; empty leaves the texture transparent black, as new textures are.
    [[nodiscard]] TextureHandle create(const TextureDesc &desc, std::span<const std::byte> pixels);
    /// A render target's colour or depth, sampled clamped. A valid @p replace keeps its handle and gets new storage.
    [[nodiscard]] TextureHandle createAttachment(u32 width, u32 height, TextureFormat format,
                                                 TextureHandle replace = {});
    bool updateRegion(TextureHandle handle, u32 x, u32 y, u32 width, u32 height, const u8 *rgba);

    [[nodiscard]] const Entry *find(TextureHandle handle) const noexcept;

  private:
    [[nodiscard]] Ref<WGPUTexture> _allocate(const TextureDesc &desc, u32 levels, WGPUTextureUsage usage) const;
    [[nodiscard]] TextureHandle _add(Entry entry, TextureHandle replace = {});
    void _write(WGPUTexture texture, u32 x, u32 y, u32 width, u32 height, u32 texelBytes, const void *pixels) const;
    //! One sampler per distinct description; WebGPU would make a new one each time.
    [[nodiscard]] WGPUSampler _samplerFor(const SamplerDesc &desc);
    void _generateMips(WGPUTexture texture, WGPUTextureFormat format, u32 levels);
    [[nodiscard]] WGPURenderPipeline _mipPipeline(WGPUTextureFormat format);

    WgpuDevice &_device;
    std::vector<Entry> _entries; //! Handle == index + 1.
    std::vector<std::pair<SamplerDesc, Ref<WGPUSampler>>> _samplers;
    Ref<WGPUShaderModule> _mipShader;
    std::vector<std::pair<WGPUTextureFormat, Ref<WGPURenderPipeline>>> _mipPipelines;
};

} // namespace webgpu
} // namespace aura3d

#endif // WGPUTEXTURESTORE_H
