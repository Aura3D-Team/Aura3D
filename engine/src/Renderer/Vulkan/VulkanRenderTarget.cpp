#include "aura/Renderer/Vulkan/VulkanRenderer.h"

#include "aura/Core/Profiling/FrameProfiler.h"
#include "aura/aura.h"

namespace aura3d
{
namespace vk
{

RenderTargetHandle VulkanRenderer::createRenderTarget(const RenderTargetDesc &desc)
{
    if (!_isInitialized || desc.width == 0 || desc.height == 0)
    {
        INK_ERROR << "VulkanRenderer: createRenderTarget needs an initialised renderer and a non-empty size";
        return {};
    }
    RenderTarget target;
    target.desc = desc;
    if (!_buildRenderTarget(target))
        return {};
    _renderTargets.push_back(target);
    return RenderTargetHandle{static_cast<u32>(_renderTargets.size())};
}

bool VulkanRenderer::resizeRenderTarget(RenderTargetHandle handle, u32 width, u32 height)
{
    if (!isValidHandle(handle) || handle.value() > _renderTargets.size() || width == 0 || height == 0 ||
        _recordState == RecordState::InPass)
        return false;
    RenderTarget &target = _renderTargets[handle.value() - 1];
    if (target.desc.width == width && target.desc.height == height)
        return true;
    //! Earlier frames may still draw into or sample the old images; this one must not have used it yet. The target
    //! keeps its bindless slot, which those frames read too, so even a deferred destruction would have to wait here.
    _uploads->flush();
    _queue->waitSubmitted();
    _lastCustomSet = {};
    _destroyTargetDepth(target);
    target.desc.width = width;
    target.desc.height = height;
    return _buildRenderTarget(target);
}

bool VulkanRenderer::_buildRenderTarget(RenderTarget &target)
{
    const RenderTargetDesc &desc = target.desc;
    const bool depthOnly = desc.format == TextureFormat::Depth;
    //! A resize rebuilds the image in its old slot, so the handle and its bindless index stay.
    const u32 slot = isValidHandle(target.colour) ? target.colour.value() : VkTextureManager::kInvalidTextureId;
    const TextureHandle picture{
        depthOnly ? _vkTextureManager->createDepthAttachment(desc.width, desc.height, kDepthFormat, slot)
                  : _vkTextureManager->createAttachment(desc.width, desc.height, desc.format, slot)};
    if (picture.value() == VkTextureManager::kInvalidTextureId)
        return false;
    _publishTexture(picture);
    target.colour = picture;
    target.extent = {desc.width, desc.height};
    target.formats = {};
    if (!depthOnly)
        target.formats.colour = _vkTextureManager->getTexture(picture.value())->format;
    if (depthOnly || desc.depth)
        target.formats.depth = kDepthFormat;
    if (!depthOnly && desc.depth)
    {
        target.depth = _memoryManager->createImage2D(kDepthFormat, target.extent, VK_SAMPLE_COUNT_1_BIT,
                                                     VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                                         VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT);
        target.depthView = createImageView(*_vkDeviceManager->getDevice(), target.depth.image, kDepthFormat,
                                           VK_IMAGE_ASPECT_DEPTH_BIT);
    }
    _addPass(target.formats);
    return true;
}

void VulkanRenderer::_destroyTargetDepth(RenderTarget &target) noexcept
{
    vkDestroyImageView(*_vkDeviceManager->getDevice(), target.depthView, nullptr);
    _memoryManager->destroyImage(target.depth);
    target.depthView = VK_NULL_HANDLE;
}

glm::uvec2 VulkanRenderer::targetSize(RenderTargetHandle target) const
{
    return isValidHandle(target) && target.value() <= _renderTargets.size()
               ? glm::uvec2{_renderTargets[target.value() - 1].extent.width,
                            _renderTargets[target.value() - 1].extent.height}
               : glm::uvec2{0};
}

TextureHandle VulkanRenderer::renderTargetTexture(RenderTargetHandle target) const
{
    return isValidHandle(target) && target.value() <= _renderTargets.size() ? _renderTargets[target.value() - 1].colour
                                                                            : TextureHandle{};
}

bool VulkanRenderer::_openRenderPass(RenderTargetHandle target)
{
    AURA_FRAME_SCOPE(FramePhase::BeginPass);

    if (_recordState == RecordState::Idle || !isValidHandle(target) || target.value() > _renderTargets.size())
        return false;
    _recordState = RecordState::Recording;
    if (!_pipelineReady)
        return false;
    const RenderTarget &chosen = _renderTargets[target.value() - 1];
    const VkTextureManager::TextureData &picture = *_vkTextureManager->getTexture(chosen.colour.value());
    PassTarget pass{.formats = chosen.formats,
                    .extent = chosen.extent,
                    .depth = chosen.depth.image,
                    .depthView = chosen.depthView,
                    .rest = ImageUse::Sampled};
    if (chosen.desc.format == TextureFormat::Depth)
    {
        pass.depth = picture.image.image;
        pass.depthView = picture.view;
    }
    else
    {
        pass.colour = picture.image.image;
        pass.colourView = picture.view;
    }
    _beginPass(pass);
    return true;
}

bool VulkanRenderer::readPixels(RenderTargetHandle target, std::span<u8> rgba)
{
    if (!isValidHandle(target) || target.value() > _renderTargets.size() || !_vkTextureManager ||
        _renderTargets[target.value() - 1].desc.format == TextureFormat::Depth)
        return false;
    return _vkTextureManager->readPixels(_renderTargets[target.value() - 1].colour.value(), rgba);
}

void VulkanRenderer::_destroyRenderTargets() noexcept
{
    if (!_vkDeviceManager || !_vkDeviceManager->getDevice())
        return;
    for (RenderTarget &target : _renderTargets)
        _destroyTargetDepth(target);
    _renderTargets.clear();
}

} // namespace vk
} // namespace aura3d
