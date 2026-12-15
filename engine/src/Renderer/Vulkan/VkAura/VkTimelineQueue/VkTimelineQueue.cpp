#include "aura/Renderer/Vulkan/VkAura/VkTimelineQueue/VkTimelineQueue.h"

#include <algorithm>
#include <array>

#include "aura/Core/AuraException/AuraException.h"

namespace aura3d
{
namespace vk
{

VkTimelineQueue::VkTimelineQueue(VkDevice device, VkQueue queue) : _device(device), _queue(queue)
{
    const VkSemaphoreTypeCreateInfo type{
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
        .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
        .initialValue = 0,
    };
    const VkSemaphoreCreateInfo info{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &type};
    VK_RESULT_CHECK(vkCreateSemaphore(_device, &info, nullptr, &_timeline));
}

VkTimelineQueue::~VkTimelineQueue()
{
    vkDestroySemaphore(_device, _timeline, nullptr);
}

u64 VkTimelineQueue::submit(const Submission &submission)
{
    //! The frame's uploads and the frame itself: see VulkanRenderer::_presentFrame().
    constexpr usize kMaxCommands = 2;
    std::array<VkCommandBufferSubmitInfo, kMaxCommands> commands{};
    const u32 commandCount = static_cast<u32>(std::min(submission.commands.size(), kMaxCommands));
    for (u32 i = 0; i < commandCount; ++i)
        commands[i] = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = submission.commands[i]};

    //! Only colour output waits for the swapchain image: uploads, shadow passes and vertex work start at once.
    const VkSemaphoreSubmitInfo acquired{
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = submission.acquired,
        .stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
    };

    std::array<VkSemaphoreSubmitInfo, 2> signals{};
    u32 signalCount = 0;
    signals[signalCount++] = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = _timeline,
        .value = _submitted + 1,
        .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
    };
    //! The window pass ends at colour output, and so does the transition to PRESENT_SRC after it, so the present can
    //! go ahead from there without waiting for the rest of the batch.
    if (submission.renderFinished != VK_NULL_HANDLE)
        signals[signalCount++] = {
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
            .semaphore = submission.renderFinished,
            .stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        };

    const VkSubmitInfo2 info{
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .waitSemaphoreInfoCount = submission.acquired != VK_NULL_HANDLE ? 1u : 0u,
        .pWaitSemaphoreInfos = &acquired,
        .commandBufferInfoCount = commandCount,
        .pCommandBufferInfos = commands.data(),
        .signalSemaphoreInfoCount = signalCount,
        .pSignalSemaphoreInfos = signals.data(),
    };
    VK_RESULT_CHECK(vkQueueSubmit2(_queue, 1, &info, VK_NULL_HANDLE));
    return ++_submitted;
}

void VkTimelineQueue::wait(u64 value)
{
    if (value <= _completed)
        return;
    const VkSemaphoreWaitInfo info{
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
        .semaphoreCount = 1,
        .pSemaphores = &_timeline,
        .pValues = &value,
    };
    VK_RESULT_CHECK(vkWaitSemaphores(_device, &info, UINT64_MAX));
    _completed = value;
}

void VkTimelineQueue::waitIdle()
{
    VK_RESULT_CHECK(vkQueueWaitIdle(_queue));
    _completed = _submitted;
}

} // namespace vk
} // namespace aura3d
