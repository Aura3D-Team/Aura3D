#ifndef VKFRAMESYNC_H
#define VKFRAMESYNC_H

#pragma once

#include <vector>

#include "aura/Renderer/Vulkan/VkAura/VkTimelineQueue/VkTimelineQueue.h"

namespace aura3d
{
namespace vk
{

/**
 * @class VkFrameSync
 * @brief How far the CPU may run ahead, and the two binary semaphores a present needs.
 *
 * Three things with three different lifetimes:
 *
 *  - **Timeline value, per frame slot.** The submission that last used the slot's command buffers and per-frame
 *    memory. wait() is what makes them safe to write again.
 *  - **Acquire semaphore, per frame slot.** Waited on by that same submission, so the slot's timeline wait also
 *    covers its reuse.
 *  - **Render-finished semaphore, per swapchain image.** Waited on by vkQueuePresentKHR, whose end no frame value
 *    covers. Only acquiring the image again proves its last present is done, so the semaphore belongs to the image;
 *    one per frame slot could be signalled while still in use.
 *    https://docs.vulkan.org/guide/latest/swapchain_semaphore_reuse.html
 *
 * WSI takes binary semaphores only, which is why these two are not on the timeline:
 * https://docs.vulkan.org/spec/latest/chapters/VK_KHR_surface/wsi.html#VUID-vkAcquireNextImageKHR-semaphore-03265
 */
class VkFrameSync
{
  public:
    VkFrameSync(VkDevice device, u32 frameSlots);
    ~VkFrameSync();

    VkFrameSync(const VkFrameSync &) = delete;
    VkFrameSync &operator=(const VkFrameSync &) = delete;

    //! New render-finished semaphores for a swapchain of @p imageCount images. The old ones' presents must be done.
    void resizeSwapchain(u32 imageCount);

    //! Blocks until the GPU is done with the frame that last used @p slot.
    void wait(VkTimelineQueue &queue, u32 slot) const
    {
        queue.wait(_frameValues[slot]);
    }
    void submitted(u32 slot, u64 value) noexcept
    {
        _frameValues[slot] = value;
    }

    [[nodiscard]] VkSemaphore acquired(u32 slot) const noexcept
    {
        return _acquired[slot];
    }
    [[nodiscard]] VkSemaphore renderFinished(u32 image) const noexcept
    {
        return _renderFinished[image];
    }

  private:
    [[nodiscard]] VkSemaphore create() const;
    void destroy(std::vector<VkSemaphore> &semaphores) noexcept;

    VkDevice _device;
    std::vector<u64> _frameValues;
    std::vector<VkSemaphore> _acquired;
    std::vector<VkSemaphore> _renderFinished;
};

} // namespace vk
} // namespace aura3d

#endif // VKFRAMESYNC_H
