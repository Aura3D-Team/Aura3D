#ifndef VKPIPELINES_H
#define VKPIPELINES_H

#pragma once

#include <string>

#include "aura/Renderer/Gpu/GpuTypes.h"
#include "aura/Renderer/Vulkan/VkAura/VkAuraCore.h"
#include "aura/Renderer/Vulkan/VkAura/VkDescriptors/VkDescriptors.h"

namespace aura3d
{
namespace vk
{

/// The push constants of bindless.wgsl. A batch sets all of them, the scene the last two. As big as WGSL's layout rules
/// make it: a multiple of its matrix's alignment.
struct alignas(16) DrawConstants
{
    glm::mat4 transform{1.0f};
    u32 texture = 0; //!< VkTextureStore::Entry::reference
    u32 material = 0;
};
inline constexpr u32 kDrawConstantBytes = sizeof(DrawConstants);
static_assert(kDrawConstantBytes == 80);

/// One graphics pipeline but for the pass it draws in.
struct PipelineRecipe
{
    std::string label;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkShaderModule vertex = VK_NULL_HANDLE;
    VkShaderModule fragment = VK_NULL_HANDLE; //!< May be null where no colour is written.
    std::string vertexEntry = "vs_main";
    std::string fragmentEntry = "fs_main";
    gpu::DrawState draw;
};

/// Empty, logged, when the driver rejects @p code.
[[nodiscard]] ShaderModuleObject createShaderModule(VkDevice device, std::span<const u32> code);
/// @p recipe for passes of @p formats; empty, logged, when the driver rejects it.
[[nodiscard]] PipelineObject createGraphicsPipeline(VkDevice device, VkPipelineCache cache,
                                                    const PipelineRecipe &recipe, const PassFormats &formats);
[[nodiscard]] PipelineObject createComputePipeline(VkDevice device, VkPipelineCache cache, VkPipelineLayout layout,
                                                   VkShaderModule module, const std::string &entry);

/**
 * @class VkPipelines
 * @brief The engine's own pipelines, the lit scene, the batch and its quads, for every kind of pass drawn so far.
 *
 * All have one layout, so going from one to another leaves every descriptor set bound:
 * https://docs.vulkan.org/spec/latest/chapters/descriptorsets.html#descriptorsets-compatibility
 */
class VkPipelines
{
  public:
    struct Set
    {
        PipelineObject scene;
        PipelineObject batch;
        PipelineObject quad; //!< The batch shader's vs_quad: drawQuads().

        [[nodiscard]] bool complete() const noexcept
        {
            return scene && batch && quad;
        }
    };

    /// @p bindless is VkBindlessTable's layout. @throws AuraException when the built-in shaders do not compile.
    VkPipelines(VkDevice device, VkPipelineCache cache, VkDescriptorSetLayout bindless);

    /// The pipelines for passes of @p formats, built the first time one is opened; null when the driver rejects them.
    [[nodiscard]] const Set *find(const PassFormats &formats);
    /// Every pipeline again from @p shaders; on failure the running ones stay. The GPU must be done with those.
    [[nodiscard]] bool reload(const gpu::EngineShaders &shaders);

    [[nodiscard]] VkPipelineLayout layout() const noexcept
    {
        return _layout.get();
    }
    /// Set 0: camera and lighting, at dynamic offsets.
    [[nodiscard]] VkDescriptorSetLayout frameLayout() const noexcept
    {
        return _frameLayout.get();
    }
    /// Set 2: the matrices instance_index reads.
    [[nodiscard]] VkDescriptorSetLayout instanceLayout() const noexcept
    {
        return _instanceLayout.get();
    }

  private:
    struct Modules
    {
        ShaderModuleObject scene;
        ShaderModuleObject batch; //!< Also holds vs_quad.

        [[nodiscard]] bool complete() const noexcept
        {
            return scene && batch;
        }
    };

    [[nodiscard]] Modules _compile(const gpu::EngineShaders &shaders) const;
    [[nodiscard]] Set _build(const Modules &modules, const PassFormats &formats) const;

    VkDevice _device;
    VkPipelineCache _cache;
    SetLayoutObject _frameLayout;
    SetLayoutObject _instanceLayout;
    PipelineLayoutObject _layout;
    gpu::EnginePipelines<PassFormats, Modules, Set> _engine;
};

} // namespace vk
} // namespace aura3d

#endif // VKPIPELINES_H
