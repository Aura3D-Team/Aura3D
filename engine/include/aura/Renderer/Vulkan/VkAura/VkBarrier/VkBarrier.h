#ifndef VKBARRIER_H
#define VKBARRIER_H

#pragma once

#include <span>

#include "aura/Renderer/Vulkan/VkAura/VkAuraCore.h"

namespace aura3d
{
namespace vk
{

/**
 * @file VkBarrier.h
 * @brief Image and memory barriers in the terms of *what a resource is used for*, recorded with synchronization2.
 *
 * Dynamic rendering has no render pass to move images between layouts, so every transition is spelled out. Naming
 * the use on each side keeps the three things that must agree (stage, access and layout) in one table instead of at
 * every call site.
 *
 * - Synchronization chapter: https://docs.vulkan.org/spec/latest/chapters/synchronization.html
 * - Why synchronization2: https://docs.vulkan.org/guide/latest/extensions/VK_KHR_synchronization2.html
 * - Worked examples: https://github.com/KhronosGroup/Vulkan-Docs/wiki/Synchronization-Examples
 */

//! What an image is used for on one side of a transition.
enum class ImageUse : u8
{
    None, //!< A new image: nothing to wait for, nothing to keep. Only ever a source.
    TransferSrc,
    TransferDst,
    Sampled, //!< By the vertex or fragment stage; compute kernels read buffers only.
    ColourAttachment,
    DepthAttachment,
    /**
     * Owned by the presentation engine. As a source it stands for an image just acquired: its only dependency is the
     * acquire semaphore, whose wait sits at the stage this names, so the transition chains onto the wait.
     * https://docs.vulkan.org/spec/latest/chapters/synchronization.html#synchronization-semaphores-waiting
     */
    Present,
};

struct ImageTransition
{
    VkImage image = VK_NULL_HANDLE;
    ImageUse from = ImageUse::Sampled;
    ImageUse to = ImageUse::Sampled;
    //! Wait for the old use but drop its contents (old layout UNDEFINED): the driver then skips preserving texels
    //! that a clear is about to replace.
    bool discard = false;
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    u32 baseMip = 0;
    u32 mipLevels = 1;
};

//! One vkCmdPipelineBarrier2 for all of @p transitions: the GPU then waits once, not once per image.
//! https://registry.khronos.org/vulkan/specs/latest/man/html/vkCmdPipelineBarrier2.html
void recordTransitions(VkCommandBuffer cmd, std::span<const ImageTransition> transitions);

inline void recordTransition(VkCommandBuffer cmd, const ImageTransition &transition)
{
    recordTransitions(cmd, {&transition, 1});
}

//! A stage mask and the accesses made there: one side of a memory dependency.
struct SyncScope
{
    VkPipelineStageFlags2 stages = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2 access = VK_ACCESS_2_NONE;
};

//! A global memory barrier. Buffers are barriered this way throughout: no driver tracks them per range, so a
//! VkBufferMemoryBarrier2 would only be longer to write.
void recordMemoryBarrier(VkCommandBuffer cmd, const SyncScope &from, const SyncScope &to);

} // namespace vk
} // namespace aura3d

#endif // VKBARRIER_H
