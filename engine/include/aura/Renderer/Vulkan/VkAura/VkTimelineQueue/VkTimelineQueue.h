#ifndef VKTIMELINEQUEUE_H
#define VKTIMELINEQUEUE_H

#pragma once

#include <span>

#include "aura/Renderer/Vulkan/VkAura/VkAuraCore.h"

namespace aura3d
{
namespace vk
{

/**
 * @class VkTimelineQueue
 * @brief A VkQueue whose every submission signals the next value of one timeline semaphore.
 *
 * "Is the GPU done with this?" becomes "has the timeline reached the value this was submitted with?", for a frame, an
 * upload batch or a readback alike. One 64-bit counter replaces a VkFence per frame slot and per upload slot, along
 * with the reset that each needed before reuse, and asking about work that is long finished costs no driver call
 * because the highest value seen is remembered.
 *
 * Binary semaphores remain only where WSI still demands them: acquire and present (see VkFrameSync).
 *
 * - https://docs.vulkan.org/samples/latest/samples/extensions/timeline_semaphore/README.html
 * - https://www.khronos.org/blog/vulkan-timeline-semaphores
 *
 * Externally synchronized, like the VkQueue it owns the use of: the renderer's own thread only.
 */
class VkTimelineQueue
{
  public:
    VkTimelineQueue(VkDevice device, VkQueue queue);
    ~VkTimelineQueue();

    VkTimelineQueue(const VkTimelineQueue &) = delete;
    VkTimelineQueue &operator=(const VkTimelineQueue &) = delete;

    struct Submission
    {
        //! Executed in this order; barriers in an earlier buffer hold for the later ones.
        std::span<const VkCommandBuffer> commands;
        //! The swapchain's acquire semaphore, or null for work that touches no swapchain image.
        VkSemaphore acquired = VK_NULL_HANDLE;
        //! The semaphore vkQueuePresentKHR waits for, or null when nothing is presented.
        VkSemaphore renderFinished = VK_NULL_HANDLE;
    };

    /**
     * @brief Submits without waiting, through vkQueueSubmit2.
     * @return The value the timeline has once this submission, and all before it, finished.
     * https://registry.khronos.org/vulkan/specs/latest/man/html/vkQueueSubmit2.html
     */
    u64 submit(const Submission &submission);

    //! Blocks until the timeline reaches @p value; 0, or a value already seen, returns at once.
    void wait(u64 value);

    //! Blocks until everything submitted so far is done. Presents are not submissions: see waitIdle().
    void waitSubmitted()
    {
        wait(_submitted);
    }

    /**
     * @brief Blocks until the queue has nothing left to do, presents included.
     *
     * The only wait that also covers the semaphores a vkQueuePresentKHR holds, so it is what has to run before a
     * swapchain or its semaphores are destroyed.
     */
    void waitIdle();

    //! The highest value a wait has seen the timeline reach: everything up to it is done. Asks the GPU nothing.
    [[nodiscard]] u64 reached() const noexcept
    {
        return _completed;
    }

    [[nodiscard]] VkQueue handle() const noexcept
    {
        return _queue;
    }

  private:
    VkDevice _device;
    VkQueue _queue;
    VkSemaphore _timeline = VK_NULL_HANDLE;
    u64 _submitted = 0; //!< Value the latest submission signals.
    u64 _completed = 0; //!< Highest value known to have been reached.
};

} // namespace vk
} // namespace aura3d

#endif // VKTIMELINEQUEUE_H
