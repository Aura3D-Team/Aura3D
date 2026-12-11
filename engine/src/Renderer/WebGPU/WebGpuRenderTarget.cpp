#include "aura/Renderer/WebGPU/WebGpuRenderer.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "aura/aura.h"

namespace aura3d
{
namespace webgpu
{

const WebGpuRenderer::RenderTarget *WebGpuRenderer::_target(RenderTargetHandle handle) const noexcept
{
    return isValidHandle(handle) && handle.value() <= _renderTargets.size() ? &_renderTargets[handle.value() - 1]
                                                                            : nullptr;
}

bool WebGpuRenderer::_createTarget(RenderTarget &target, const RenderTargetDesc &desc)
{
    const TextureHandle texture = _textures->createAttachment(desc.width, desc.height, desc.format, target.texture);
    if (!isValidHandle(texture))
        return false;
    target.texture = texture;
    target.size = {desc.width, desc.height};
    target.format = desc.format;
    const bool depthOnly = desc.format == TextureFormat::Depth;
    target.formats = {.colour = depthOnly ? WGPUTextureFormat_Undefined : nativeFormat(desc.format),
                      .depth = depthOnly || desc.depth};
    target.depth = !depthOnly && desc.depth ? _createAttachment(target.size, kDepthFormat, 1) : Attachment{};
    return depthOnly || !desc.depth || target.depth.view;
}

RenderTargetHandle WebGpuRenderer::createRenderTarget(const RenderTargetDesc &desc)
{
    if (!_textures)
        return {};
    RenderTarget target;
    //! Its pipelines are built now, so the first frame that draws into it does not wait for them.
    if (!_createTarget(target, desc) || !_pipelines->find(target.formats))
        return {};
    for (CustomPipeline &pipeline : _customPipelines)
        (void)_variant(pipeline, target.formats);
    _renderTargets.push_back(std::move(target));
    return RenderTargetHandle{static_cast<u32>(_renderTargets.size())};
}

bool WebGpuRenderer::resizeRenderTarget(RenderTargetHandle handle, u32 width, u32 height)
{
    if (!_target(handle) || width == 0 || height == 0 || _recordState == RecordState::InPass)
        return false;
    RenderTarget &target = _renderTargets[handle.value() - 1];
    if (target.size == glm::uvec2{width, height})
        return true;
    const bool resized = _createTarget(
        target, {.width = width, .height = height, .format = target.format, .depth = target.formats.depth});
    _forgetTextureGroups();
    return resized;
}

TextureHandle WebGpuRenderer::renderTargetTexture(RenderTargetHandle handle) const
{
    const RenderTarget *target = _target(handle);
    return target ? target->texture : TextureHandle{};
}

glm::uvec2 WebGpuRenderer::targetSize(RenderTargetHandle handle) const
{
    const RenderTarget *target = _target(handle);
    return target ? target->size : glm::uvec2{0};
}

bool WebGpuRenderer::_openRenderPass(RenderTargetHandle handle)
{
    const RenderTarget *target = _target(handle);
    if (!target)
        return false;
    const bool depthOnly = target->format == TextureFormat::Depth;
    WGPUTextureView view = _textures->find(target->texture)->view.get();
    return _openPass({.colour = depthOnly ? nullptr : view,
                      .depth = depthOnly ? view : target->depth.view.get(),
                      .keepDepth = depthOnly,
                      .formats = target->formats,
                      .size = target->size});
}

bool WebGpuRenderer::readPixels(RenderTargetHandle handle, std::span<u8> rgba)
{
    const RenderTarget *target = _target(handle);
    if (!target || target->format == TextureFormat::Depth ||
        rgba.size() != static_cast<usize>(target->size.x) * target->size.y * 4)
        return false;

    //! Rows are copied at multiples of 256 bytes: https://www.w3.org/TR/webgpu/#gputexelcopybufferlayout
    const u32 rowBytes = target->size.x * bytesPerTexel(target->format);
    const u32 stride = static_cast<u32>(alignUp(rowBytes, 256));
    const u64 bytes = u64{stride} * target->size.y;
    const Ref<WGPUBuffer> readback =
        _device->createBuffer("Aura3D readback", bytes, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    if (!readback)
        return false;

    WGPUTexelCopyTextureInfo source = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    source.texture = _textures->find(target->texture)->texture.get();
    WGPUTexelCopyBufferInfo destination = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
    destination.buffer = readback.get();
    destination.layout.bytesPerRow = stride;
    destination.layout.rowsPerImage = target->size.y;
    const WGPUExtent3D size{target->size.x, target->size.y, 1};
    const Ref encoder{wgpuDeviceCreateCommandEncoder(_device->device(), nullptr)};
    wgpuCommandEncoderCopyTextureToBuffer(encoder.get(), &source, &destination, &size);
    const Ref commands{wgpuCommandEncoderFinish(encoder.get(), nullptr)};
    _device->submit(commands.get());

    std::vector<std::byte> texels(bytes);
    if (!_device->read(readback.get(), texels))
        return false;
    for (u32 y = 0; y < target->size.y; ++y)
    {
        const std::byte *row = texels.data() + usize{y} * stride;
        u8 *out = rgba.data() + usize{y} * target->size.x * 4;
        if (target->format != TextureFormat::Rgba16Float)
        {
            std::memcpy(out, row, rowBytes);
            continue;
        }
        for (u32 i = 0; i < target->size.x * 4; ++i)
        {
            u16 half = 0;
            std::memcpy(&half, row + usize{i} * 2, sizeof(half));
            const f32 linear = halfToFloat(half);
            out[i] = linear > 0.0f ? static_cast<u8>(std::lround(std::min(linear, 1.0f) * 255.0f)) : u8{0};
        }
    }
    return true;
}

} // namespace webgpu
} // namespace aura3d
