#include "aura/Renderer/Vulkan/VkAura/VkPipelines/VkPipelines.h"

#include <array>
#include <string_view>

#include "aura/Core/AuraException/AuraException.h"
#include "aura/Renderer/Vulkan/VkAura/VulkanShaders.h"

namespace aura3d
{
namespace vk
{

namespace
{

[[nodiscard]] VkFormat vertexFormat(gpu::VertexFormat format) noexcept
{
    //! In gpu::VertexFormat's order. https://docs.vulkan.org/spec/latest/chapters/formats.html
    constexpr std::array kFormats{VK_FORMAT_R32_SFLOAT,          VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R32G32B32_SFLOAT,
                                  VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_R8G8B8A8_UNORM,
                                  VK_FORMAT_R16G16B16A16_UINT};
    return kFormats[static_cast<usize>(format)];
}

[[nodiscard]] VkPipelineShaderStageCreateInfo stage(VkShaderStageFlagBits stage, VkShaderModule module,
                                                    const std::string &entry) noexcept
{
    return {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = stage,
            .module = module,
            .pName = entry.c_str()};
}

//! A rejected shader is the app's to handle, so it is logged and leaves a null object rather than throwing.
void reportRejected(std::string_view what, VkResult result)
{
    if (result != VK_SUCCESS)
        INK_ERROR << "Vulkan: " << what << " was rejected: " << AuraException(result).what();
}

} // namespace

ShaderModuleObject createShaderModule(VkDevice device, std::span<const u32> code)
{
    const VkShaderModuleCreateInfo info{.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                        .codeSize = code.size_bytes(),
                                        .pCode = code.data()};
    VkShaderModule module = VK_NULL_HANDLE;
    reportRejected("a shader module", vkCreateShaderModule(device, &info, nullptr, &module));
    return {device, module};
}

PipelineObject createGraphicsPipeline(VkDevice device, VkPipelineCache cache, const PipelineRecipe &recipe,
                                      const PassFormats &formats)
{
    const auto has = [&](PipelineState flag)
    {
        return INK_FLAG_CHECK(recipe.draw.state, flag) ? VK_TRUE : VK_FALSE;
    };
    const std::array stages{stage(VK_SHADER_STAGE_VERTEX_BIT, recipe.vertex, recipe.vertexEntry),
                            stage(VK_SHADER_STAGE_FRAGMENT_BIT, recipe.fragment, recipe.fragmentEntry)};

    //! https://docs.vulkan.org/spec/latest/chapters/fxvertex.html#fxvertex-input-address-calculation
    const VkVertexInputBindingDescription binding{0, gpu::strideOf(recipe.draw.input),
                                                  gpu::perInstance(recipe.draw.input) ? VK_VERTEX_INPUT_RATE_INSTANCE
                                                                                      : VK_VERTEX_INPUT_RATE_VERTEX};
    std::vector<VkVertexInputAttributeDescription> attributes;
    for (const gpu::VertexAttribute &attribute : gpu::attributesOf(recipe.draw.input))
        attributes.push_back({attribute.location, 0, vertexFormat(attribute.format), attribute.offset});
    const VkPipelineVertexInputStateCreateInfo vertices{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = attributes.empty() ? 0u : 1u,
        .pVertexBindingDescriptions = &binding,
        .vertexAttributeDescriptionCount = static_cast<u32>(attributes.size()),
        .pVertexAttributeDescriptions = attributes.data()};
    const VkPipelineInputAssemblyStateCreateInfo assembly{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = recipe.draw.strip ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};

    //! Both dynamic, so a pipeline outlives every resize: VkPassRecorder sets them.
    const VkPipelineViewportStateCreateInfo viewport{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1};
    constexpr std::array kDynamic{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    const VkPipelineDynamicStateCreateInfo dynamic{.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                                   .dynamicStateCount = static_cast<u32>(kDynamic.size()),
                                                   .pDynamicStates = kDynamic.data()};

    //! The viewport is flipped to make y point up, which turns the winding the rasterizer sees with it: what the
    //! engine calls counter-clockwise is so on screen, and here too.
    const VkPipelineRasterizationStateCreateInfo raster{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode =
            static_cast<VkCullModeFlags>(has(PipelineState::CullBackFaces) ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE),
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth = 1.0f};
    const VkPipelineMultisampleStateCreateInfo samples{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = formats.samples};

    const VkBool32 tested = has(PipelineState::DepthTest);
    const VkPipelineDepthStencilStateCreateInfo depth{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = tested,
        .depthWriteEnable = tested == VK_TRUE ? has(PipelineState::DepthWrite) : VK_FALSE,
        .depthCompareOp = recipe.draw.passesAtEqualDepth ? VK_COMPARE_OP_LESS_OR_EQUAL : VK_COMPARE_OP_LESS};

    //! Straight alpha over what is there. The alpha channel itself is composited "over" too, so a transparent window
    //! or a target drawn over something else keeps its coverage.
    const VkPipelineColorBlendAttachmentState blend{
        .blendEnable = has(PipelineState::AlphaBlend),
        .srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
        .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        // NOLINTNEXTLINE(bugprone-signed-bitwise): Vulkan flag bits are C enums.
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                          VK_COLOR_COMPONENT_A_BIT};
    const VkPipelineColorBlendStateCreateInfo blending{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = formats.colourCount(),
        .pAttachments = &blend};

    //! No VkRenderPass: the formats alone say where this pipeline may draw.
    //! https://docs.vulkan.org/spec/latest/chapters/pipelines.html#VkPipelineRenderingCreateInfo
    const VkPipelineRenderingCreateInfo rendering{.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                                                  .colorAttachmentCount = formats.colourCount(),
                                                  .pColorAttachmentFormats = &formats.colour,
                                                  .depthAttachmentFormat = formats.depth};
    const VkGraphicsPipelineCreateInfo info{.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
                                            .pNext = &rendering,
                                            .stageCount = recipe.fragment != VK_NULL_HANDLE ? 2u : 1u,
                                            .pStages = stages.data(),
                                            .pVertexInputState = &vertices,
                                            .pInputAssemblyState = &assembly,
                                            .pViewportState = &viewport,
                                            .pRasterizationState = &raster,
                                            .pMultisampleState = &samples,
                                            .pDepthStencilState = &depth,
                                            .pColorBlendState = &blending,
                                            .pDynamicState = &dynamic,
                                            .layout = recipe.layout,
                                            .basePipelineIndex = -1};
    VkPipeline pipeline = VK_NULL_HANDLE;
    reportRejected(recipe.label, vkCreateGraphicsPipelines(device, cache, 1, &info, nullptr, &pipeline));
    return {device, pipeline};
}

PipelineObject createComputePipeline(VkDevice device, VkPipelineCache cache, VkPipelineLayout layout,
                                     VkShaderModule module, const std::string &entry)
{
    const VkComputePipelineCreateInfo info{.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                           .stage = stage(VK_SHADER_STAGE_COMPUTE_BIT, module, entry),
                                           .layout = layout,
                                           .basePipelineIndex = -1};
    VkPipeline pipeline = VK_NULL_HANDLE;
    reportRejected("a compute kernel", vkCreateComputePipelines(device, cache, 1, &info, nullptr, &pipeline));
    return {device, pipeline};
}

VkPipelines::VkPipelines(VkDevice device, VkPipelineCache cache, VkDescriptorSetLayout bindless)
    : _device(device), _cache(cache)
{
    const std::array frame{VkDescriptorSetLayoutBinding{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, kDrawStages,
                                                        nullptr},
                           VkDescriptorSetLayoutBinding{1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1,
                                                        VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
    const VkDescriptorSetLayoutBinding instances{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT,
                                                 nullptr};
    _frameLayout = createSetLayout(device, frame);
    _instanceLayout = createSetLayout(device, {&instances, 1});
    _layout = createPipelineLayout(device, std::array{_frameLayout.get(), bindless, _instanceLayout.get()},
                                   kDrawConstantBytes);
    _shaders = _compile({scene_vulkan, batch_vulkan});
    if (!_shaders.scene || !_shaders.batch)
        throw AuraException("Vulkan: the built-in shaders do not compile on this device");
}

VkPipelines::Modules VkPipelines::_compile(const gpu::EngineShaders &shaders) const
{
    return {createShaderModule(_device, shaders.scene.spirv), createShaderModule(_device, shaders.batch.spirv)};
}

VkPipelines::Set VkPipelines::_build(const Modules &modules, const PassFormats &formats) const
{
    const auto build = [&](const char *label, VkShaderModule shader, const gpu::DrawState &state,
                           const char *vertexEntry = "vs_main")
    {
        PipelineRecipe recipe{.label = label,
                              .layout = _layout.get(),
                              .vertex = shader,
                              .fragment = shader,
                              .vertexEntry = vertexEntry,
                              .draw = state};
        //! A depth-only pass has nothing for a fragment shader to write, and is much faster without one.
        if (formats.colour == VK_FORMAT_UNDEFINED)
            recipe.fragment = VK_NULL_HANDLE;
        return createGraphicsPipeline(_device, _cache, recipe, formats);
    };
    return {build("the scene pipeline", modules.scene.get(), gpu::kSceneState),
            build("the batch pipeline", modules.batch.get(), gpu::kBatchState),
            build("the quad pipeline", modules.batch.get(), gpu::kQuadState, "vs_quad")};
}

const VkPipelines::Set *VkPipelines::find(const PassFormats &formats)
{
    const Set *made = _sets.find(formats);
    if (!made)
        made = &_sets.add(formats, _build(_shaders, formats));
    return made->complete() ? made : nullptr;
}

bool VkPipelines::reload(const gpu::EngineShaders &shaders)
{
    //! Everything is built before anything running is replaced.
    Modules modules = _compile(shaders);
    if (!modules.scene || !modules.batch)
        return false;
    gpu::PerPass<PassFormats, Set> sets;
    for (const auto &[formats, running] : _sets.entries())
        if (const Set &built = sets.add(formats, _build(modules, formats)); !built.complete())
            return false;
    _shaders = std::move(modules);
    _sets = std::move(sets);
    return true;
}

} // namespace vk
} // namespace aura3d
