#ifndef VKPASSRECORDER_H
#define VKPASSRECORDER_H

#pragma once

#include <algorithm>
#include <array>
#include <initializer_list>
#include <span>
#include <utility>

#include "aura/Renderer/Vulkan/VkAura/VkPipelines/VkPipelines.h"

namespace aura3d
{
namespace vk
{

/**
 * @class VkPassRecorder
 * @brief The command buffer a pass records into, the frame's own or a secondary one, skipping what is already set.
 *
 * What is bound stays bound until something replaces it, so a run of draws with one pipeline costs a draw command and
 * whatever differs. Nothing is inherited from the primary buffer or another secondary, nor survives executing one,
 * hence one recorder for each stretch:
 * https://docs.vulkan.org/samples/latest/samples/performance/command_buffer_usage/README.html
 */
class VkPassRecorder
{
  public:
    static constexpr u32 kGroups = 3;

    VkPassRecorder() = default;
    /// @p cmd has been begun for a pass of @p extent, whose viewport and scissor this sets.
    VkPassRecorder(VkCommandBuffer cmd, VkExtent2D extent) : _cmd(cmd)
    {
        //! Upside down: clip space is y-up in the engine and y-down in Vulkan. The flip mirrors triangles too, which is
        //! why createGraphicsPipeline() names counter-clockwise the front.
        //! https://docs.vulkan.org/guide/latest/extensions/cleanup.html#_vk_khr_maintenance1
        const VkViewport viewport{.y = static_cast<f32>(extent.height),
                                  .width = static_cast<f32>(extent.width),
                                  .height = -static_cast<f32>(extent.height),
                                  .maxDepth = 1.0f};
        const VkRect2D scissor{.extent = extent};
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &scissor);
    }

    [[nodiscard]] VkCommandBuffer get() const noexcept
    {
        return _cmd;
    }

    explicit operator bool() const noexcept
    {
        return _cmd != VK_NULL_HANDLE;
    }

    void setPipeline(VkPipeline pipeline, VkPipelineLayout layout)
    {
        if (std::exchange(_pipeline, pipeline) != pipeline)
            vkCmdBindPipeline(_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        //! Sets bound through another layout are not to be relied on:
        //! https://docs.vulkan.org/spec/latest/chapters/descriptorsets.html#descriptorsets-compatibility
        if (std::exchange(_layout, layout) != layout)
            _groups = {};
    }

    void setGroup(u32 index, VkDescriptorSet set, std::initializer_list<u32> offsets = {})
    {
        Group &bound = _groups[index];
        if (bound.set == set && std::ranges::equal(offsets, std::span{bound.offsets}.first(offsets.size())))
            return;
        bound.set = set;
        std::ranges::copy(offsets, bound.offsets.begin());
        vkCmdBindDescriptorSets(_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, _layout, index, 1, &set,
                                static_cast<u32>(offsets.size()), offsets.begin());
    }

    /// Of the engine's own pipelines: all of them, or what follows the transform.
    void setConstants(const DrawConstants &constants)
    {
        vkCmdPushConstants(_cmd, _layout, kDrawStages, 0, kDrawConstantBytes, &constants);
    }
    void setSurface(u32 texture, u32 material)
    {
        const std::array surface{texture, material};
        vkCmdPushConstants(_cmd, _layout, kDrawStages, offsetof(DrawConstants, texture), sizeof(surface),
                           surface.data());
    }

    void setVertices(VkBuffer buffer)
    {
        constexpr VkDeviceSize kOrigin = 0;
        if (std::exchange(_vertices, buffer) != buffer)
            vkCmdBindVertexBuffers(_cmd, 0, 1, &buffer, &kOrigin);
    }

    void setIndices(VkBuffer buffer, VkIndexType type)
    {
        if (_indices == buffer && _indexType == type)
            return;
        _indices = buffer;
        _indexType = type;
        vkCmdBindIndexBuffer(_cmd, buffer, 0, type);
    }

  private:
    struct Group
    {
        VkDescriptorSet set = VK_NULL_HANDLE;
        std::array<u32, 2> offsets{};
    };

    VkCommandBuffer _cmd = VK_NULL_HANDLE;
    VkPipeline _pipeline = VK_NULL_HANDLE;
    VkPipelineLayout _layout = VK_NULL_HANDLE;
    std::array<Group, kGroups> _groups{};
    VkBuffer _vertices = VK_NULL_HANDLE;
    VkBuffer _indices = VK_NULL_HANDLE;
    VkIndexType _indexType = VK_INDEX_TYPE_UINT32;
};

} // namespace vk
} // namespace aura3d

#endif // VKPASSRECORDER_H
