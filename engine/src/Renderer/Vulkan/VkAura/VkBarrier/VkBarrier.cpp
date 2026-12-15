#include "aura/Renderer/Vulkan/VkAura/VkBarrier/VkBarrier.h"

#include <algorithm>
#include <array>
#include <utility>

namespace aura3d
{
namespace vk
{

namespace
{

struct UseScope
{
    SyncScope sync;
    VkImageLayout layout;
};

constexpr VkPipelineStageFlags2 kFragmentTests =
    VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;

//! Only writes have to be made available; naming reads on the source side of a barrier does nothing.
constexpr VkAccessFlags2 kWrites = VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT |
                                   VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

[[nodiscard]] constexpr UseScope scopeOf(ImageUse use) noexcept
{
    switch (use)
    {
    case ImageUse::None:
        return {{}, VK_IMAGE_LAYOUT_UNDEFINED};
    case ImageUse::TransferSrc:
        return {{VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT},
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
    case ImageUse::TransferDst:
        return {{VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT},
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL};
    case ImageUse::Sampled:
        return {{VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                 VK_ACCESS_2_SHADER_SAMPLED_READ_BIT},
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    case ImageUse::ColourAttachment:
        return {{VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                 VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT},
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    case ImageUse::DepthAttachment:
        //! Both test stages: EARLY is where a clear writes, LATE where a store does.
        return {{kFragmentTests,
                 VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT},
                VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    case ImageUse::Present:
        return {{VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_NONE}, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR};
    }
    std::unreachable();
}

} // namespace

void recordTransitions(VkCommandBuffer cmd, std::span<const ImageTransition> transitions)
{
    //! A pass touches at most a colour image, its multisampled twin and a depth image.
    constexpr usize kMaxTransitions = 4;
    std::array<VkImageMemoryBarrier2, kMaxTransitions> barriers{};
    for (; !transitions.empty(); transitions = transitions.subspan(std::min(transitions.size(), kMaxTransitions)))
    {
        u32 count = 0;
        for (const ImageTransition &transition : transitions.first(std::min(transitions.size(), kMaxTransitions)))
        {
            const UseScope from = scopeOf(transition.from);
            const UseScope to = scopeOf(transition.to);
            barriers[count++] = {
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                .srcStageMask = from.sync.stages,
                .srcAccessMask = from.sync.access & kWrites,
                .dstStageMask = to.sync.stages,
                .dstAccessMask = to.sync.access,
                .oldLayout = transition.discard ? VK_IMAGE_LAYOUT_UNDEFINED : from.layout,
                .newLayout = to.layout,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image = transition.image,
                .subresourceRange = {transition.aspect, transition.baseMip, transition.mipLevels, 0, 1},
            };
        }
        const VkDependencyInfo dependency{
            .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
            .imageMemoryBarrierCount = count,
            .pImageMemoryBarriers = barriers.data(),
        };
        vkCmdPipelineBarrier2(cmd, &dependency);
    }
}

void recordMemoryBarrier(VkCommandBuffer cmd, const SyncScope &from, const SyncScope &to)
{
    const VkMemoryBarrier2 barrier{
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask = from.stages,
        .srcAccessMask = from.access,
        .dstStageMask = to.stages,
        .dstAccessMask = to.access,
    };
    const VkDependencyInfo dependency{
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .memoryBarrierCount = 1,
        .pMemoryBarriers = &barrier,
    };
    vkCmdPipelineBarrier2(cmd, &dependency);
}

} // namespace vk
} // namespace aura3d
