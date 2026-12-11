#include "aura/Renderer/Vulkan/VkAura/VkFrameSync/VkFrameSync.h"

#include "aura/Core/AuraException/AuraException.h"

namespace aura3d
{
namespace vk
{

VkFrameSync::VkFrameSync(VkDevice device, u32 frameSlots) : _device(device), _frameValues(frameSlots, 0)
{
    _acquired.reserve(frameSlots);
    for (u32 i = 0; i < frameSlots; ++i)
        _acquired.push_back(create());
}

VkFrameSync::~VkFrameSync()
{
    destroy(_acquired);
    destroy(_renderFinished);
}

VkSemaphore VkFrameSync::create() const
{
    const VkSemaphoreCreateInfo info{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkSemaphore semaphore = VK_NULL_HANDLE;
    VK_RESULT_CHECK(vkCreateSemaphore(_device, &info, nullptr, &semaphore));
    return semaphore;
}

void VkFrameSync::destroy(std::vector<VkSemaphore> &semaphores) noexcept
{
    for (const VkSemaphore semaphore : semaphores)
        vkDestroySemaphore(_device, semaphore, nullptr);
    semaphores.clear();
}

void VkFrameSync::resizeSwapchain(u32 imageCount)
{
    destroy(_renderFinished);
    _renderFinished.reserve(imageCount);
    for (u32 i = 0; i < imageCount; ++i)
        _renderFinished.push_back(create());
}

} // namespace vk
} // namespace aura3d
