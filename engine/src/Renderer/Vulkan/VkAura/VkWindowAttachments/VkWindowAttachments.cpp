#include "aura/Renderer/Vulkan/VkAura/VkWindowAttachments/VkWindowAttachments.h"

#include "aura/Core/AuraException/AuraException.h"

namespace aura3d
{
namespace vk
{

VkImageView createImageView(VkDevice device, VkImage image, VkFormat format, VkImageAspectFlags aspect, u32 levels,
                            const VkComponentMapping &swizzle)
{
    const VkImageViewCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = format,
        .components = swizzle,
        .subresourceRange = {aspect, 0, levels, 0, 1},
    };
    VkImageView view = VK_NULL_HANDLE;
    VK_RESULT_CHECK(vkCreateImageView(device, &info, nullptr, &view));
    return view;
}

void VkWindowAttachments::create(const std::vector<VkImage> &swapchainImages, VkExtent2D extent,
                                 const PassFormats &formats)
{
    destroy();
    _swapchainViews.reserve(swapchainImages.size());
    for (const VkImage image : swapchainImages)
        _swapchainViews.push_back(createImageView(_device, image, formats.colour, VK_IMAGE_ASPECT_COLOR_BIT));

    //! Both live only inside the pass (cleared at its start, never stored), so a tiler can keep them in tile memory:
    //! TRANSIENT lets VulkanMemoryManager back them lazily.
    //! https://docs.vulkan.org/samples/latest/samples/performance/render_passes/README.html
    _depth = createAttachment(formats.depth, extent, formats.samples,
                              VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT,
                              VK_IMAGE_ASPECT_DEPTH_BIT);
    if (formats.samples != VK_SAMPLE_COUNT_1_BIT)
        _multisampled = createAttachment(formats.colour, extent, formats.samples,
                                         VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT,
                                         VK_IMAGE_ASPECT_COLOR_BIT);
}

VkWindowAttachments::Attachment VkWindowAttachments::createAttachment(VkFormat format, VkExtent2D extent,
                                                                      VkSampleCountFlagBits samples,
                                                                      VkImageUsageFlags usage,
                                                                      VkImageAspectFlags aspect)
{
    Attachment attachment;
    attachment.image = _memory.createImage2D(format, extent, samples, usage);
    try
    {
        attachment.view = createImageView(_device, attachment.image.image, format, aspect);
    }
    catch (...)
    {
        destroyAttachment(attachment);
        throw;
    }
    return attachment;
}

void VkWindowAttachments::destroyAttachment(Attachment &attachment) noexcept
{
    vkDestroyImageView(_device, attachment.view, nullptr);
    _memory.destroyImage(attachment.image);
    attachment = {};
}

void VkWindowAttachments::destroy() noexcept
{
    for (const VkImageView view : _swapchainViews)
        vkDestroyImageView(_device, view, nullptr);
    _swapchainViews.clear();
    destroyAttachment(_depth);
    destroyAttachment(_multisampled);
}

} // namespace vk
} // namespace aura3d
