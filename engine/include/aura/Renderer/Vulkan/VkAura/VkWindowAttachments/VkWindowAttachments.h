#ifndef VKWINDOWATTACHMENTS_H
#define VKWINDOWATTACHMENTS_H

#pragma once

#include <vector>

#include "aura/Renderer/Vulkan/VkAura/VkMemory/VulkanMemoryManager/VulkanMemoryManager.h"

namespace aura3d
{
namespace vk
{

/**
 * @class VkWindowAttachments
 * @brief What the window's pass draws into: a view of each swapchain image, and the depth and multisampled images all
 *        of them share.
 *
 * Replaces the framebuffers a VkRenderPass needed: with dynamic rendering the views go straight into VkRenderingInfo.
 * https://docs.vulkan.org/samples/latest/samples/extensions/dynamic_rendering/README.html
 */
class VkWindowAttachments
{
  public:
    VkWindowAttachments(VulkanMemoryManager &memory, VkDevice device) : _memory(memory), _device(device)
    {
    }
    ~VkWindowAttachments()
    {
        destroy();
    }

    VkWindowAttachments(const VkWindowAttachments &) = delete;
    VkWindowAttachments &operator=(const VkWindowAttachments &) = delete;

    //! Replaces everything with attachments for @p swapchainImages. The GPU must be done with the old ones.
    void create(const std::vector<VkImage> &swapchainImages, VkExtent2D extent, const PassFormats &formats);
    void destroy() noexcept;

    [[nodiscard]] VkImageView swapchainView(u32 image) const noexcept
    {
        return _swapchainViews[image];
    }

    //! An image only the window's pass uses, and its view.
    struct Attachment
    {
        AllocatedImage image{};
        VkImageView view = VK_NULL_HANDLE;
    };
    [[nodiscard]] const Attachment &depth() const noexcept
    {
        return _depth;
    }
    //! What the pass draws into before it is resolved to the swapchain image; empty without MSAA.
    [[nodiscard]] const Attachment &multisampled() const noexcept
    {
        return _multisampled;
    }

  private:
    [[nodiscard]] Attachment createAttachment(VkFormat format, VkExtent2D extent, VkSampleCountFlagBits samples,
                                              VkImageUsageFlags usage, VkImageAspectFlags aspect);
    void destroyAttachment(Attachment &attachment) noexcept;

    VulkanMemoryManager &_memory;
    VkDevice _device;
    std::vector<VkImageView> _swapchainViews;
    Attachment _depth;
    Attachment _multisampled;
};

//! A 2D view of @p levels mip levels from the first.
[[nodiscard]] VkImageView createImageView(VkDevice device, VkImage image, VkFormat format, VkImageAspectFlags aspect,
                                          u32 levels = 1, const VkComponentMapping &swizzle = {});

} // namespace vk
} // namespace aura3d

#endif // VKWINDOWATTACHMENTS_H
