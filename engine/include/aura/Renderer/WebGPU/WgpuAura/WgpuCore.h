#ifndef WGPUCORE_H
#define WGPUCORE_H

#pragma once

#include <string_view>
#include <utility>

#include <webgpu/webgpu.h>

#include "aura/aura.h"

/**
 * @file WgpuCore.h
 * @brief What every module of the WebGPU backend shares: the API's header, owning handles and the formats of a pass.
 *
 * The backend is written against the standard C header, so one source serves both implementations:
 *   - wgpu-native (Rust, over Vulkan, Metal, DX12 and GL) everywhere but the web:
 *     https://github.com/gfx-rs/wgpu-native
 *   - emdawnwebgpu, over the browser's own WebGPU, with Emscripten:
 *     https://dawn.googlesource.com/dawn/+/refs/heads/main/src/emdawnwebgpu/pkg/README.md
 *
 * What only wgpu-native has (wgpu.h) stays in WgpuDevice.cpp and WgpuSurface.cpp.
 *
 * The API:       https://www.w3.org/TR/webgpu/
 * The C header:  https://webgpu-native.github.io/webgpu-headers/
 * Good practice: https://toji.dev/webgpu-best-practices/
 */

namespace aura3d
{
namespace webgpu
{

/// @name The release call of each handle type
/// Overloads, so Ref<T> finds the right one from the type alone.
/// @{
#define AURA_WGPU_RELEASE(Type)                                                                                        \
    inline void release(WGPU##Type handle) noexcept                                                                    \
    {                                                                                                                  \
        wgpu##Type##Release(handle);                                                                                   \
    }
AURA_WGPU_RELEASE(Adapter)
AURA_WGPU_RELEASE(BindGroup)
AURA_WGPU_RELEASE(BindGroupLayout)
AURA_WGPU_RELEASE(Buffer)
AURA_WGPU_RELEASE(CommandBuffer)
AURA_WGPU_RELEASE(CommandEncoder)
AURA_WGPU_RELEASE(ComputePassEncoder)
AURA_WGPU_RELEASE(ComputePipeline)
AURA_WGPU_RELEASE(Device)
AURA_WGPU_RELEASE(Instance)
AURA_WGPU_RELEASE(PipelineLayout)
AURA_WGPU_RELEASE(QuerySet)
AURA_WGPU_RELEASE(Queue)
AURA_WGPU_RELEASE(RenderPassEncoder)
AURA_WGPU_RELEASE(RenderPipeline)
AURA_WGPU_RELEASE(Sampler)
AURA_WGPU_RELEASE(ShaderModule)
AURA_WGPU_RELEASE(Surface)
AURA_WGPU_RELEASE(Texture)
AURA_WGPU_RELEASE(TextureView)
#undef AURA_WGPU_RELEASE
/// @}

/**
 * @brief Owns one reference to a WebGPU object.
 *
 * Objects are reference counted, and the GPU's own use of one counts: dropping a buffer a submitted frame still reads
 * is safe, which is why this backend keeps no list of things to destroy later.
 * https://webgpu-native.github.io/webgpu-headers/Ownership.html
 */
template <typename T> class Ref
{
  public:
    Ref() noexcept = default;

    //! Takes over the reference a wgpu*Create* call returned.
    explicit Ref(T handle) noexcept : _handle(handle)
    {
    }

    ~Ref()
    {
        reset();
    }

    Ref(const Ref &) = delete;
    Ref &operator=(const Ref &) = delete;

    Ref(Ref &&other) noexcept : _handle(std::exchange(other._handle, nullptr))
    {
    }

    Ref &operator=(Ref &&other) noexcept
    {
        if (this != &other)
        {
            reset();
            _handle = std::exchange(other._handle, nullptr);
        }
        return *this;
    }

    void reset() noexcept
    {
        if (T handle = std::exchange(_handle, nullptr))
            release(handle);
    }

    [[nodiscard]] T get() const noexcept
    {
        return _handle;
    }

    explicit operator bool() const noexcept
    {
        return _handle != nullptr;
    }

  private:
    T _handle = nullptr;
};

/// A string as the API takes it: pointer and length, no terminator needed.
[[nodiscard]] constexpr WGPUStringView text(std::string_view string) noexcept
{
    return {string.data(), string.size()};
}

[[nodiscard]] inline std::string_view text(WGPUStringView string) noexcept
{
    if (!string.data)
        return {};
    return string.length == WGPU_STRLEN ? std::string_view{string.data} : std::string_view{string.data, string.length};
}

/// Every depth attachment: 32 bits, as on Vulkan, and the format a shader may sample as well as a pass may write.
inline constexpr WGPUTextureFormat kDepthFormat = WGPUTextureFormat_Depth32Float;

/**
 * @brief What a pass draws into, and so what its pipelines must be built for.
 *
 * The two have to agree exactly: https://www.w3.org/TR/webgpu/#render-targets-layout
 */
struct PassFormats
{
    WGPUTextureFormat colour = WGPUTextureFormat_Undefined; //!< Undefined: a depth-only pass.
    bool depth = false;                                     //!< kDepthFormat.
    u32 samples = 1;                                        //!< 1 or 4, all the standard has.

    bool operator==(const PassFormats &) const = default;
};

[[nodiscard]] constexpr u64 alignUp(u64 value, u64 alignment) noexcept
{
    return (value + alignment - 1) / alignment * alignment;
}

} // namespace webgpu
} // namespace aura3d

#endif // WGPUCORE_H
