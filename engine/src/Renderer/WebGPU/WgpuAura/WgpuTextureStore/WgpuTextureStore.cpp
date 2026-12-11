#include "aura/Renderer/WebGPU/WgpuAura/WgpuTextureStore/WgpuTextureStore.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "aura/Renderer/WebGPU/WgpuAura/EmbeddedWgsl.h"

namespace aura3d
{
namespace webgpu
{

namespace
{

[[nodiscard]] WGPUAddressMode addressMode(TextureWrap wrap) noexcept
{
    switch (wrap)
    {
    case TextureWrap::Repeat:
        return WGPUAddressMode_Repeat;
    case TextureWrap::MirroredRepeat:
        return WGPUAddressMode_MirrorRepeat;
    case TextureWrap::ClampToEdge:
        return WGPUAddressMode_ClampToEdge;
    }
    return WGPUAddressMode_Repeat;
}

[[nodiscard]] WGPUFilterMode filterMode(TextureFilter filter) noexcept
{
    return filter == TextureFilter::Linear ? WGPUFilterMode_Linear : WGPUFilterMode_Nearest;
}

} // namespace

WGPUTextureFormat nativeFormat(TextureFormat format) noexcept
{
    switch (format)
    {
    case TextureFormat::Rgba8Unorm:
        return WGPUTextureFormat_RGBA8Unorm;
    case TextureFormat::Rgba8Srgb:
        return WGPUTextureFormat_RGBA8UnormSrgb;
    case TextureFormat::Rgba16Float:
        return WGPUTextureFormat_RGBA16Float;
    case TextureFormat::Depth:
        return kDepthFormat;
    }
    return WGPUTextureFormat_Undefined;
}

WgpuTextureStore::WgpuTextureStore(WgpuDevice &device) : _device(device)
{
}

const WgpuTextureStore::Entry *WgpuTextureStore::find(TextureHandle handle) const noexcept
{
    return isValidHandle(handle) && handle.value() <= _entries.size() ? &_entries[handle.value() - 1] : nullptr;
}

TextureHandle WgpuTextureStore::_add(Entry entry, TextureHandle replace)
{
    if (find(replace))
    {
        _entries[replace.value() - 1] = std::move(entry);
        return replace;
    }
    _entries.push_back(std::move(entry));
    return TextureHandle{static_cast<u32>(_entries.size())};
}

Ref<WGPUTexture> WgpuTextureStore::_allocate(const TextureDesc &desc, u32 levels, WGPUTextureUsage usage) const
{
    const u32 limit = _device.limits().maxTextureDimension2D;
    if (desc.width == 0 || desc.height == 0 || desc.width > limit || desc.height > limit)
    {
        INK_ERROR << "WebGPU: a texture of " << desc.width << "x" << desc.height << " does not fit this device (1 to "
                  << limit << " a side)";
        return {};
    }
    WGPUTextureDescriptor descriptor = WGPU_TEXTURE_DESCRIPTOR_INIT;
    descriptor.label = text("Aura3D texture");
    descriptor.usage = usage;
    descriptor.dimension = WGPUTextureDimension_2D;
    descriptor.size = {desc.width, desc.height, 1};
    descriptor.format = nativeFormat(desc.format);
    descriptor.mipLevelCount = levels;
    descriptor.sampleCount = 1;
    return Ref{wgpuDeviceCreateTexture(_device.device(), &descriptor)};
}

TextureHandle WgpuTextureStore::create(const TextureDesc &desc, std::span<const std::byte> pixels)
{
    const usize expected = static_cast<usize>(desc.width) * desc.height * bytesPerTexel(desc.format);
    if (desc.format == TextureFormat::Depth || (!pixels.empty() && pixels.size() != expected))
    {
        INK_ERROR << "WebGPU: createTexture takes width * height texels of a colour format";
        return {};
    }
    const u32 levels = desc.mipmaps ? mipLevelCount(desc.width, desc.height) : 1;
    WGPUTextureUsage usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
    if (levels > 1)
        usage |= WGPUTextureUsage_RenderAttachment;

    Entry entry;
    entry.texture = _allocate(desc, levels, usage);
    if (!entry.texture)
        return {};
    if (!pixels.empty())
        _write(entry.texture.get(), 0, 0, desc.width, desc.height, bytesPerTexel(desc.format), pixels.data());
    if (levels > 1)
        _generateMips(entry.texture.get(), nativeFormat(desc.format), levels);
    entry.view = Ref{wgpuTextureCreateView(entry.texture.get(), nullptr)};
    entry.sampler = _samplerFor(desc.sampler);
    entry.width = desc.width;
    entry.height = desc.height;
    entry.format = desc.format;
    entry.updatable = levels == 1 && bytesPerTexel(desc.format) == 4;
    return _add(std::move(entry));
}

TextureHandle WgpuTextureStore::createAttachment(u32 width, u32 height, TextureFormat format, TextureHandle replace)
{
    Entry entry;
    entry.texture =
        _allocate({.width = width, .height = height, .format = format}, 1,
                  WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopySrc);
    if (!entry.texture)
        return {};
    entry.view = Ref{wgpuTextureCreateView(entry.texture.get(), nullptr)};
    //! Depth is never filtered: https://www.w3.org/TR/webgpu/#depth-formats
    const TextureFilter filter = format == TextureFormat::Depth ? TextureFilter::Nearest : TextureFilter::Linear;
    entry.sampler = _samplerFor({.magFilter = filter,
                                 .minFilter = filter,
                                 .mipFilter = filter,
                                 .wrapU = TextureWrap::ClampToEdge,
                                 .wrapV = TextureWrap::ClampToEdge});
    entry.width = width;
    entry.height = height;
    entry.format = format;
    return _add(std::move(entry), replace);
}

bool WgpuTextureStore::updateRegion(TextureHandle handle, u32 x, u32 y, u32 width, u32 height, const u8 *rgba)
{
    const Entry *entry = find(handle);
    if (!entry || !rgba || width == 0 || height == 0)
        return false;
    if (!entry->updatable || !regionFits(x, y, width, height, entry->width, entry->height))
    {
        INK_ERROR << "WebGPU: updateTextureRegion needs an RGBA8 texture without mipmaps and a rectangle inside it";
        return false;
    }
    _write(entry->texture.get(), x, y, width, height, 4, rgba);
    return true;
}

void WgpuTextureStore::_write(WGPUTexture texture, u32 x, u32 y, u32 width, u32 height, u32 texelBytes,
                              const void *pixels) const
{
    WGPUTexelCopyTextureInfo target = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    target.texture = texture;
    target.origin = {x, y, 0};
    WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    layout.bytesPerRow = width * texelBytes;
    layout.rowsPerImage = height;
    const WGPUExtent3D size{width, height, 1};
    wgpuQueueWriteTexture(_device.queue(), &target, pixels, static_cast<usize>(width) * height * texelBytes, &layout,
                          &size);
}

WGPUSampler WgpuTextureStore::_samplerFor(const SamplerDesc &desc)
{
    for (const auto &[made, sampler] : _samplers)
        if (made == desc)
            return sampler.get();

    WGPUSamplerDescriptor descriptor = WGPU_SAMPLER_DESCRIPTOR_INIT;
    descriptor.addressModeU = addressMode(desc.wrapU);
    descriptor.addressModeV = addressMode(desc.wrapV);
    descriptor.magFilter = filterMode(desc.magFilter);
    descriptor.minFilter = filterMode(desc.minFilter);
    descriptor.mipmapFilter =
        desc.mipFilter == TextureFilter::Linear ? WGPUMipmapFilterMode_Linear : WGPUMipmapFilterMode_Nearest;
    //! Anisotropy needs every filter linear, and is clamped by the implementation to what the device has.
    //! https://www.w3.org/TR/webgpu/#dom-gpusamplerdescriptor-maxanisotropy
    const bool linear = desc.magFilter == TextureFilter::Linear && desc.minFilter == TextureFilter::Linear &&
                        desc.mipFilter == TextureFilter::Linear;
    descriptor.maxAnisotropy = linear ? static_cast<u16>(std::clamp(desc.maxAnisotropy, 1.0f, 16.0f)) : u16{1};
    Ref<WGPUSampler> sampler{wgpuDeviceCreateSampler(_device.device(), &descriptor)};
    return _samplers.emplace_back(desc, std::move(sampler)).second.get();
}

WGPURenderPipeline WgpuTextureStore::_mipPipeline(WGPUTextureFormat format)
{
    for (const auto &[made, pipeline] : _mipPipelines)
        if (made == format)
            return pipeline.get();
    if (!_mipShader)
        _mipShader = _device.createShader("wgpu_mipmap.wgsl", wgpu_mipmap_wgsl);
    if (!_mipShader)
        return nullptr;

    WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
    target.format = format;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = _mipShader.get();
    fragment.entryPoint = text("fs_main");
    fragment.targets = &target;
    fragment.targetCount = 1;
    WGPURenderPipelineDescriptor descriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    descriptor.label = text("Aura3D mipmap");
    descriptor.vertex.module = _mipShader.get();
    descriptor.vertex.entryPoint = text("vs_main");
    descriptor.fragment = &fragment;
    Ref<WGPURenderPipeline> pipeline{wgpuDeviceCreateRenderPipeline(_device.device(), &descriptor)};
    return _mipPipelines.emplace_back(format, std::move(pipeline)).second.get();
}

void WgpuTextureStore::_generateMips(WGPUTexture texture, WGPUTextureFormat format, u32 levels)
{
    WGPURenderPipeline pipeline = _mipPipeline(format);
    if (!pipeline)
        return;
    const Ref layout{wgpuRenderPipelineGetBindGroupLayout(pipeline, 0)};
    WGPUSampler linear = _samplerFor({.wrapU = TextureWrap::ClampToEdge, .wrapV = TextureWrap::ClampToEdge});
    const auto level = [&](u32 index)
    {
        WGPUTextureViewDescriptor descriptor = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
        descriptor.baseMipLevel = index;
        descriptor.mipLevelCount = 1;
        return Ref{wgpuTextureCreateView(texture, &descriptor)};
    };

    const Ref encoder{wgpuDeviceCreateCommandEncoder(_device.device(), nullptr)};
    Ref<WGPUTextureView> source = level(0);
    for (u32 index = 1; index < levels; ++index)
    {
        Ref<WGPUTextureView> destination = level(index);
        std::array<WGPUBindGroupEntry, 2> entries{WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
        entries[0].textureView = source.get();
        entries[1].binding = 1;
        entries[1].sampler = linear;
        WGPUBindGroupDescriptor groupDescriptor = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        groupDescriptor.layout = layout.get();
        groupDescriptor.entries = entries.data();
        groupDescriptor.entryCount = entries.size();
        const Ref group{wgpuDeviceCreateBindGroup(_device.device(), &groupDescriptor)};

        WGPURenderPassColorAttachment colour = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        colour.view = destination.get();
        colour.loadOp = WGPULoadOp_Clear;
        colour.storeOp = WGPUStoreOp_Store;
        WGPURenderPassDescriptor passDescriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        passDescriptor.colorAttachments = &colour;
        passDescriptor.colorAttachmentCount = 1;
        const Ref pass{wgpuCommandEncoderBeginRenderPass(encoder.get(), &passDescriptor)};
        wgpuRenderPassEncoderSetPipeline(pass.get(), pipeline);
        wgpuRenderPassEncoderSetBindGroup(pass.get(), 0, group.get(), 0, nullptr);
        wgpuRenderPassEncoderDraw(pass.get(), 3, 1, 0, 0);
        wgpuRenderPassEncoderEnd(pass.get());
        source = std::move(destination);
    }
    const Ref commands{wgpuCommandEncoderFinish(encoder.get(), nullptr)};
    _device.submit(commands.get());
}

} // namespace webgpu
} // namespace aura3d
