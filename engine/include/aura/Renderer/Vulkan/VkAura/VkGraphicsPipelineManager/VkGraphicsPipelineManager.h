#ifndef VKGRAPHICSPIPELINEMANAGER_H
#define VKGRAPHICSPIPELINEMANAGER_H

#pragma once

#include <array>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "aura/Renderer/Vulkan/VkAura/VkAuraCore.h"
#include "aura/Renderer/Vulkan/VkAura/VkShader/ShaderManager.h"

namespace aura3d
{
namespace vk
{

/**
 * @class VkGraphicsPipelineManager
 * @brief One pair of shaders with its layout, and a VkPipeline for every kind of pass it draws in.
 *
 * The pipelines are keyed by PassFormats, not by a render pass object or a window size, so they outlive every resize.
 * https://docs.vulkan.org/guide/latest/pipeline_cache.html
 */
class VkGraphicsPipelineManager
{
  public:
    VkGraphicsPipelineManager(const std::string &shader_vert_spv, const std::string &shader_frag_spv, VkDevice *device);

    VkGraphicsPipelineManager(const unsigned char *vertData, u32 vertSize, const unsigned char *fragData, u32 fragSize,
                              VkDevice *device);

    ~VkGraphicsPipelineManager();

    VkGraphicsPipelineManager(const VkGraphicsPipelineManager &) = delete;
    VkGraphicsPipelineManager &operator=(const VkGraphicsPipelineManager &) = delete;

    //! Add a descriptor binding to a specific set
    void addDescriptorBinding(u32 setIndex, const DescriptorBindingInfo &bindingInfo);
    //! An empty set at @p setIndex, so a higher set can exist without the lower ones having a binding.
    void declareSet(u32 setIndex);

    /**
     * @brief Declares a push-constant range on the pipeline layout.
     *
     * Must be called before createDescriptorSetLayouts(), which is what builds
     * the layout. Vulkan guarantees at least 128 bytes.
     */
    void setPushConstantRange(VkShaderStageFlags stageFlags, u32 offset, u32 size);

    /**
     * @brief Records a push-constant write for the declared range.
     */
    void cmdPushConstants(VkCommandBuffer commandBuffer, const void *data);

    /**
     * @brief Discards every descriptor binding and push-constant range declared
     *        so far, along with any layouts already built from them.
     *
     * The constructor installs the 3D scene interface (sets 0/1/2 and a 128-byte
     * push-constant block). A pipeline whose shaders present a different
     * interface -- the unlit 2D overlay declares only set 0 and a 64-byte
     * range -- calls this first and then declares its own, rather than
     * inheriting bindings its shaders never reference.
     *
     * Must be called before createDescriptorSetLayouts().
     */
    void resetInterface();

    //! Create descriptor set layouts from the specified bindings
    void createDescriptorSetLayouts();

    //! What every pipeline built from here on has in common. Call before the first addPass().
    void describe(std::vector<VkVertexInputBindingDescription> bindings,
                  const AttributeDescriptionArray<VkVertexInputAttributeDescription> &attributes, u32 attributeCount,
                  const PipelineOptions &options);

    //! Builds the pipeline for passes of @p pass's formats, unless there is one already.
    void addPass(const PassFormats &pass);

    //! New SPIR-V for both stages, every pipeline rebuilt from it. False, with the old shaders still in use, when
    //! either module or pipeline is rejected. The GPU must be idle.
    bool reloadShaders(std::span<const std::byte> vertSpirv, std::span<const std::byte> fragSpirv);
    //! getPipeline() and cmdBindPipeline() use @p pass's pipeline until the next call. Outside recording only: worker
    //! threads read the selection.
    void selectPass(const PassFormats &pass) noexcept;

    //! Bind the pipeline and all descriptor sets to the command buffer
    void cmdBindPipeline(VkCommandBuffer commandBuffer, VkPipelineBindPoint bindPoint);

    //! Bind specific descriptor sets to the command buffer
    void cmdBindDescriptorSets(VkCommandBuffer commandBuffer, VkPipelineBindPoint bindPoint, u32 firstSet,
                               u32 descriptorSetCount, const VkDescriptorSet *pDescriptorSets,
                               u32 dynamicOffsetCount = 0, const u32 *pDynamicOffsets = nullptr);

    /**
     * @brief Record the dynamic viewport and scissor covering @p extent.
     *
     * Dynamic state is sticky for the rest of the command buffer, so this
     * belongs once per command buffer rather than in front of every draw.
     */
    static void cmdSetViewportAndScissor(VkCommandBuffer commandBuffer, VkExtent2D extent) noexcept;

    //! Get pipeline layout (needed for descriptor set binding)
    VkPipelineLayout getPipelineLayout() const
    {
        return _pipelineLayout;
    }

    //! The pipeline object itself, so callers can detect a redundant rebind.
    [[nodiscard]] VkPipeline getPipeline() const noexcept
    {
        return _pipeline;
    }

    //! Get descriptor set layout for a specific set
    VkDescriptorSetLayout getDescriptorSetLayout(u32 setIndex) const;

  private:
    void _init();

    VkDevice *_device;
    VkPipeline _pipeline = VK_NULL_HANDLE; //!< The selected one of _pipelines.
    VkPipelineLayout _pipelineLayout = VK_NULL_HANDLE;
    VkShaderManager _shaderManager;
    std::array<VkPipelineShaderStageCreateInfo, 2> _shaderStages;
    std::array<VkDynamicState, 2> _dynamicStates;

    //! Storage for descriptor set layouts
    std::unordered_map<u32, DescriptorSetLayoutInfo> _descriptorSetLayoutInfos;
    std::unordered_map<u32, VkDescriptorSetLayout> _descriptorSetLayouts;

    //! Optional push-constant range folded into the pipeline layout.
    VkPushConstantRange _pushConstantRange{};
    bool _hasPushConstants = false;

    [[nodiscard]] VkPipeline build(const PassFormats &pass);
    void destroyPipelines() noexcept;

    std::vector<VkVertexInputBindingDescription> _bindings;
    AttributeDescriptionArray<VkVertexInputAttributeDescription> _attributes{};
    u32 _attributeCount = 0;
    PipelineOptions _options{};
    std::vector<std::pair<PassFormats, VkPipeline>> _pipelines;
};

} // namespace vk
} // namespace aura3d
#endif // VKGRAPHICSPIPELINEMANAGER_H
