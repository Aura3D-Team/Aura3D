#include "aura/Renderer/WebGPU/WgpuAura/WgpuTextureStore/WgpuTextureStore.h"

#include <algorithm>
#include <array>

#include "aura/Renderer/WebGPU/WgpuAura/WebGpuShaders.h"
#include "aura/Renderer/WebGPU/WgpuAura/WgpuBindings/WgpuBindings.h"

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
    case TextureFormat::Coverage8: //!< Needs a swizzle WebGPU has not; GpuRenderer expands it.
        break;
    }
    return WGPUTextureFormat_Undefined;
}

Ref<WGPUTexture> WgpuTextureStore::_allocate(glm::uvec2 size, TextureFormat format, u32 levels,
                                             WGPUTextureUsage usage) const
{
    WGPUTextureDescriptor descriptor = WGPU_TEXTURE_DESCRIPTOR_INIT;
    descriptor.label = text("Aura3D texture");
    descriptor.usage = usage | WGPUTextureUsage_TextureBinding;
    descriptor.dimension = WGPUTextureDimension_2D;
    descriptor.size = {size.x, size.y, 1};
    descriptor.format = nativeFormat(format);
    descriptor.mipLevelCount = levels;
    descriptor.sampleCount = 1;
    //! A texture the device has no memory for is an error object, not null: only an error scope tells.
    Ref<WGPUTexture> texture;
    if (!_device.accepted("a texture",
                          [&]
                          {
                              texture = Ref{wgpuDeviceCreateTexture(_device.device(), &descriptor)};
                          }))
        texture.reset();
    return texture;
}

bool WgpuTextureStore::create(TextureHandle handle, const TextureDesc &desc, std::span<const std::byte> pixels)
{
    if (desc.format == TextureFormat::Depth)
        return createAttachment(handle, {desc.width, desc.height}, desc.format);
    const u32 levels = desc.mipmaps ? mipLevelCount(desc.width, desc.height) : 1;
    WGPUTextureUsage usage = WGPUTextureUsage_CopyDst;
    if (levels > 1)
        usage |= WGPUTextureUsage_RenderAttachment;

    Entry entry{.size = {desc.width, desc.height}, .format = desc.format};
    entry.texture = _allocate(entry.size, desc.format, levels, usage);
    if (!entry.texture)
        return false;
    if (!pixels.empty())
        _write(entry.texture.get(), {0, 0}, entry.size, pixels);
    if (levels > 1)
        _generateMips(entry.texture.get(), nativeFormat(desc.format), levels);
    entry.view = Ref{wgpuTextureCreateView(entry.texture.get(), nullptr)};
    entry.sampler = _samplerFor(desc.sampler);
    _entries.put(handle, std::move(entry));
    return true;
}

bool WgpuTextureStore::createAttachment(TextureHandle handle, glm::uvec2 size, TextureFormat format)
{
    const bool depthMap = format == TextureFormat::Depth;
    Entry entry{.size = size, .format = format};
    entry.texture = _allocate(size, format, 1, WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc);
    if (!entry.texture)
        return false;
    entry.view = Ref{wgpuTextureCreateView(entry.texture.get(), nullptr)};
    entry.sampler = _samplerFor(depthMap ? gpu::kDepthMapSampler : gpu::kTargetSampler);
    if (depthMap)
    {
        //! A new texture is all zero, which for a depth map means "everything is in shadow". A pass is the only way to
        //! clear one: https://www.w3.org/TR/webgpu/#abstract-opdef-depth-or-stencil-aspect
        WGPURenderPassDepthStencilAttachment depth = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        depth.view = entry.view.get();
        depth.depthLoadOp = WGPULoadOp_Clear;
        depth.depthStoreOp = WGPUStoreOp_Store;
        depth.depthClearValue = 1.0f;
        WGPURenderPassDescriptor pass = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        pass.depthStencilAttachment = &depth;
        const Ref encoder{wgpuDeviceCreateCommandEncoder(_device.device(), nullptr)};
        const Ref clear{wgpuCommandEncoderBeginRenderPass(encoder.get(), &pass)};
        wgpuRenderPassEncoderEnd(clear.get());
        const Ref commands{wgpuCommandEncoderFinish(encoder.get(), nullptr)};
        _device.submit(commands.get());
    }
    if (Entry *existing = _entries.find(handle))
        *existing = std::move(entry);
    else
        _entries.put(handle, std::move(entry));
    return true;
}

void WgpuTextureStore::write(TextureHandle handle, glm::uvec2 at, glm::uvec2 size,
                             std::span<const std::byte> texels) const
{
    _write(_entries[handle].texture.get(), at, size, texels);
}

void WgpuTextureStore::_write(WGPUTexture texture, glm::uvec2 at, glm::uvec2 size,
                              std::span<const std::byte> texels) const
{
    WGPUTexelCopyTextureInfo target = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    target.texture = texture;
    target.origin = {at.x, at.y, 0};
    WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    layout.bytesPerRow = static_cast<u32>(texels.size() / size.y);
    layout.rowsPerImage = size.y;
    const WGPUExtent3D extent{size.x, size.y, 1};
    wgpuQueueWriteTexture(_device.queue(), &target, texels.data(), texels.size(), &layout, &extent);
}

bool WgpuTextureStore::read(TextureHandle handle, std::span<std::byte> texels) const
{
    const Entry &entry = _entries[handle];
    //! Rows are copied at multiples of 256 bytes: https://www.w3.org/TR/webgpu/#gputexelcopybufferlayout
    const usize rowBytes = texels.size() / entry.size.y;
    const usize stride = alignUp(rowBytes, 256);
    const usize bytes = stride * entry.size.y;
    const Ref<WGPUBuffer> readback =
        _device.createBuffer("Aura3D readback", bytes, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    if (!readback)
        return false;

    WGPUTexelCopyTextureInfo source = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    source.texture = entry.texture.get();
    WGPUTexelCopyBufferInfo destination = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
    destination.buffer = readback.get();
    destination.layout.bytesPerRow = static_cast<u32>(stride);
    destination.layout.rowsPerImage = entry.size.y;
    const WGPUExtent3D extent{entry.size.x, entry.size.y, 1};
    const Ref encoder{wgpuDeviceCreateCommandEncoder(_device.device(), nullptr)};
    wgpuCommandEncoderCopyTextureToBuffer(encoder.get(), &source, &destination, &extent);
    const Ref commands{wgpuCommandEncoderFinish(encoder.get(), nullptr)};
    _device.submit(commands.get());

    std::vector<std::byte> rows(bytes);
    if (!_device.read(readback.get(), rows))
        return false;
    for (u32 y = 0; y < entry.size.y; ++y)
        std::ranges::copy(std::span{rows}.subspan(y * stride, rowBytes),
                          texels.subspan(y * rowBytes, rowBytes).begin());
    return true;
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
        _mipShader = _device.createShader("mipmap.wgsl", mipmap.wgsl);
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
    WGPUSampler linear = _samplerFor(gpu::kTargetSampler);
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
        const Ref<WGPUBindGroup> group = createBindGroup(
            _device, layout.get(), std::array{boundTexture(0, source.get()), boundSampler(1, linear)});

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
