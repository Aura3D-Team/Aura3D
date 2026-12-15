#ifndef WGPUTEXTURESTORE_H
#define WGPUTEXTURESTORE_H

#pragma once

#include <span>
#include <utility>
#include <vector>

#include "aura/Renderer/Gpu/GpuTypes.h"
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
        WGPUSampler sampler = nullptr; //!< Shared: see _samplerFor().
        glm::uvec2 size{0};
        TextureFormat format = TextureFormat::Rgba8Unorm;
    };

    explicit WgpuTextureStore(WgpuDevice &device) : _device(device)
    {
    }

    /// The texture at @p handle. @p pixels is level 0, tightly packed; empty leaves it transparent black, as new
    /// textures are.
    [[nodiscard]] bool create(TextureHandle handle, const TextureDesc &desc, std::span<const std::byte> pixels);
    /// What a pass draws into and a shader then samples, clamped: a new texture, or new storage for an existing one.
    /// A depth map starts cleared to far.
    [[nodiscard]] bool createAttachment(TextureHandle handle, glm::uvec2 size, TextureFormat format);
    void write(TextureHandle handle, glm::uvec2 at, glm::uvec2 size, std::span<const std::byte> texels) const;
    /// Level 0, blocking; false where WgpuDevice::canWait() is.
    [[nodiscard]] bool read(TextureHandle handle, std::span<std::byte> texels) const;

    /// Releases our reference to @p handle's texture. GPUTexture.destroy() is not called, so work already submitted
    /// keeps it alive until it is done: https://www.w3.org/TR/webgpu/#dom-gputexture-destroy
    void destroy(TextureHandle handle)
    {
        _entries.remove(handle);
    }
    /// @p handle's texture, which must exist.
    [[nodiscard]] const Entry &operator[](TextureHandle handle) const noexcept
    {
        return _entries[handle];
    }

  private:
    [[nodiscard]] Ref<WGPUTexture> _allocate(glm::uvec2 size, TextureFormat format, u32 levels,
                                             WGPUTextureUsage usage) const;
    void _write(WGPUTexture texture, glm::uvec2 at, glm::uvec2 size, std::span<const std::byte> texels) const;
    //! One sampler per distinct description; WebGPU would make a new one each time.
    [[nodiscard]] WGPUSampler _samplerFor(const SamplerDesc &desc);
    void _generateMips(WGPUTexture texture, WGPUTextureFormat format, u32 levels);
    [[nodiscard]] WGPURenderPipeline _mipPipeline(WGPUTextureFormat format);

    WgpuDevice &_device;
    gpu::HandleTable<TextureHandle, Entry> _entries;
    std::vector<std::pair<SamplerDesc, Ref<WGPUSampler>>> _samplers;
    Ref<WGPUShaderModule> _mipShader;
    std::vector<std::pair<WGPUTextureFormat, Ref<WGPURenderPipeline>>> _mipPipelines;
};

} // namespace webgpu
} // namespace aura3d

#endif // WGPUTEXTURESTORE_H
