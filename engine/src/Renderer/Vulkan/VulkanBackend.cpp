#include "aura/Renderer/Vulkan/VulkanBackend.h"

#include <algorithm>
#include <array>

#include "aura/Core/AuraException/AuraException.h"
#include "aura/Core/JobSystem/JobSystem.h"
#include "aura/Core/Profiling/FrameProfiler.h"
#include "aura/aura.h"

/**
 * @file VulkanBackend.cpp
 * @brief Opening the device, the window's images and the frame. VulkanResources.cpp has the objects, VulkanDraw.cpp the
 *        draws.
 */

namespace aura3d
{
namespace vk
{

namespace
{

// NOLINTNEXTLINE(bugprone-signed-bitwise): Vulkan flag bits are C enums.
constexpr VkQueueFlags kQueue = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT;

//! The largest count that is both at most @p requested and supported; 1 for a nonsensical request.
[[nodiscard]] VkSampleCountFlagBits resolveSampleCount(i32 requested, VkSampleCountFlagBits deviceMax) noexcept
{
    VkSampleCountFlagBits resolved = VK_SAMPLE_COUNT_1_BIT;
    for (const VkSampleCountFlagBits candidate :
         {VK_SAMPLE_COUNT_2_BIT, VK_SAMPLE_COUNT_4_BIT, VK_SAMPLE_COUNT_8_BIT, VK_SAMPLE_COUNT_16_BIT,
          VK_SAMPLE_COUNT_32_BIT, VK_SAMPLE_COUNT_64_BIT})
        if (static_cast<i32>(candidate) <= requested && candidate <= deviceMax)
            resolved = candidate;
    return resolved;
}

} // namespace

VulkanBackend::~VulkanBackend()
{
    close();
}

void VulkanBackend::open(wma::IWindowManager &window, AuraSettings &settings, const JobSystem *jobs)
{
    _window = &window;
    _jobs = jobs;
    _minDrawsToThread = static_cast<usize>(settings.get(setting::vulkanMinDrawsToThread));
    _minDrawsPerChunk = static_cast<usize>(settings.get(setting::vulkanMinDrawsPerChunk));
    _openDevice(settings);
    const bool workers = _jobs && _jobs->workerCount() > 1;
    _contents = !workers                              ? PassContents::Inline
                : _deviceManager->mixedPassContents() ? PassContents::Mixed
                                                      : PassContents::Secondary;
    _openResources(settings);
    _windowFormats = {
        .depth = kDepthFormat,
        .samples = resolveSampleCount(settings.get(setting::rendererMsaa), _deviceManager->getMaxUsableSampleCount())};
    _createSwapchain();
}

void VulkanBackend::_openDevice(AuraSettings &settings)
{
    _instance =
        std::make_unique<VkInstanceManager>(VkInstanceData{.appName = "Aura3D",
                                                           .engineName = "Aura3DEngine",
                                                           .appVersion = {1, 0, 0},
                                                           .vkInstanceExtensions = _window->getVulkanExtensions(),
                                                           .vkValidationLayers = {"VK_LAYER_KHRONOS_validation"}},
                                            settings.get(setting::vulkanValidation));
    //! Before the device, which is chosen for being able to show it.
    _createSurface();
    _deviceManager = std::make_unique<VkDeviceManager>(
        _instance->getVkInstance(), VkDeviceData{.vkDeviceExtensions = {VK_KHR_SWAPCHAIN_EXTENSION_NAME},
                                                 .vkEnabledLayers = {},
                                                 .concurrentQueueFlags = {},
                                                 .exclusiveQueueFlags = kQueue,
                                                 .presentTo = *_surface->getSurface(),
                                                 .gpuPreference = settings.get(setting::vulkanGpu)});
    _device = *_deviceManager->getDevice();

    VulkanMemoryManager::Config memory = VulkanMemoryManager::loadConfig(&settings);
    memory.bufferDeviceAddress = memory.bufferDeviceAddress && _deviceManager->supportsBufferDeviceAddress();
    _memory = std::make_unique<VulkanMemoryManager>();
    _memory->initialize(*_instance->getVkInstance(), *_deviceManager->getPhysicalDevice(), _device, memory);
#ifdef AURA_ENABLE_DEBUG_MODE
    _debugMetrics.setAllocator(_memory->getAllocator());
#endif

    _queueFamily =
        VkQueueManager::findQueueFamilyIndex(*_deviceManager->getPhysicalDevice(), kQueue, *_surface->getSurface());
    if (_queueFamily == VK_QUEUE_FAMILY_IGNORED)
        throw AuraException("Vulkan: the device cannot present to this window");
    _queue = std::make_unique<VkTimelineQueue>(
        _device, _deviceManager->getQueueManager()->getQueues(kQueue).front()->queues.front());
}

void VulkanBackend::_openResources(AuraSettings &settings)
{
    _limits = _queryLimits();
    const u32 frames = GetMaxFramesInFlight(settings);
    _presentMode = settings.presentMode();
    _limits.framesInFlight = frames;
    _frameSync = std::make_unique<VkFrameSync>(_device, frames);
    _commands = std::make_unique<VkCommandManager>(_deviceManager->getDevice(), _queueFamily, frames);
    _uploads = std::make_unique<VkUploadQueue>(*_memory, *_queue, _device, _commands->getThreadCommandPool());
    _table = std::make_unique<VkBindlessTable>(*_memory, _device);
    _textures = std::make_unique<VkTextureStore>(*_memory, *_uploads, *_queue, *_table, _device,
                                                 _deviceManager->maxSamplerAnisotropy());
    _pipelineCache = std::make_unique<VkPipelineCacheFile>(_device, *_deviceManager->getPhysicalDevice(),
                                                           settings.get(setting::vulkanPipelineCache));
    _pipelines = std::make_unique<VkPipelines>(_device, _pipelineCache->handle(), _table->layout());

    const auto constants = [&](VkShaderStageFlags stages)
    {
        const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, stages, nullptr};
        return createSetLayout(_device, {&binding, 1});
    };
    _constantLayout = constants(kDrawStages);
    _kernelConstantLayout = constants(VK_SHADER_STAGE_COMPUTE_BIT);
    _bufferSets = std::make_unique<VkDescriptorPools>(_device);
    _textureSets = std::make_unique<VkDescriptorPools>(_device);

    for (const VkCommandBuffer commands : _commands->createCommandBuffer())
        _frames.push_back({.commands = commands,
                           .arena = std::make_unique<gpu::FrameArena>(
                               [this](usize bytes)
                               {
                                   return _createBlock(bytes);
                               }),
                           .retired = {}});
    _swapchain = std::make_unique<VkSwapChainManager>(*_deviceManager->getPhysicalDevice(), _deviceManager->getDevice(),
                                                      *_surface->getSurface());
    _windowAttachments = std::make_unique<VkWindowAttachments>(*_memory, _device);
}

gpu::GpuLimits VulkanBackend::_queryLimits() const
{
    const VkPhysicalDeviceProperties *properties = nullptr;
    vmaGetPhysicalDeviceProperties(_memory->getAllocator(), &properties);
    const VkPhysicalDeviceLimits &device = properties->limits;
    VkPhysicalDeviceVulkan13Properties vk13{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES};
    VkPhysicalDeviceProperties2 all{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &vk13};
    vkGetPhysicalDeviceProperties2(*_deviceManager->getPhysicalDevice(), &all);
    return {
        .uniformAlignment = static_cast<u32>(device.minUniformBufferOffsetAlignment),
        .textureSize = device.maxImageDimension2D,
        .textures = kBindlessTextures,
        .materials = VkBindlessTable::kMaterials,
        .coverage = true,
        .bufferSize = vk13.maxBufferSize,
        .pipeline =
            {.textures = std::min({device.maxPerStageDescriptorSamplers, device.maxPerStageDescriptorSampledImages,
                                   device.maxDescriptorSetSamplers, device.maxDescriptorSetSampledImages}),
             //! One is the Constants.
             .buffers = std::min(device.maxPerStageDescriptorUniformBuffers, device.maxDescriptorSetUniformBuffers) - 1,
             .constantBytes = gpu::kConstantWindow,
             .bufferBytes = device.maxUniformBufferRange},
    };
}

void VulkanBackend::close() noexcept
{
    if (_device != VK_NULL_HANDLE)
        vkDeviceWaitIdle(_device);
    //! The GPU is idle: whatever destroy() held back can go, before the memory and the device it came from.
    _graveyard.clear();
    _dying.clear();

    _recorder = {};
    _secondaries.clear();
    _passPipelines = nullptr;
#ifdef AURA_PROFILE_FRAME
    _timestamps.destroy();
    _timestampsMissing = false;
#endif
#ifdef AURA_ENABLE_DEBUG_MODE
    //! Before the allocator goes: a report made later must not ask it. The counters of what was allocated live on.
    _debugMetrics.setAllocator(VK_NULL_HANDLE);
#endif

    _frames.clear();
    _slot = 0;
    _customPipelines.clear();
    _kernels.clear();
    for (Buffer &buffer : _buffers)
        _memory->destroyBuffer(buffer.memory);
    _buffers.clear();
    for (Target &target : _targets)
    {
        vkDestroyImageView(_device, target.depthView, nullptr);
        _memory->destroyImage(target.depth);
    }
    _targets.clear();
    for (IndexBuffer &indices : _indexBuffers)
        _memory->destroyBuffer(indices.memory);
    _indexBuffers.clear();
    for (AllocatedBuffer &vertices : _vertexBuffers)
        _memory->destroyBuffer(vertices);
    _vertexBuffers.clear();

    _windowAttachments.reset();
    _swapchain.reset();
    _windowSize = glm::uvec2{0};
    _textureSets.reset();
    _bufferSets.reset();
    _kernelConstantLayout.reset();
    _constantLayout.reset();
    _pipelines.reset();
    _pipelineCache.reset();
    _textures.reset();
    _table.reset();
    _uploads.reset();
    _commands.reset();
    _frameSync.reset();
    _queue.reset();
    _memory.reset();
    _surface.reset();
    _deviceManager.reset();
    _device = VK_NULL_HANDLE;
    _instance.reset();
    _jobs = nullptr;
    _window = nullptr;
}

// The window

void VulkanBackend::_createSurface()
{
    _surface = std::make_unique<VkSurfaceManager>(_instance->getVkInstance(), _window->getBackendType(),
                                                  _window->getWindowInstance(), _window->getNativeDisplayHandle());
}

wma::WindowDetails VulkanBackend::_drawableDetails() const
{
    const auto framebuffer = _window->getFramebufferSize();
    auto details = *_window->getWindowDetails();
    details.width = framebuffer.width;
    details.height = framebuffer.height;
    return details;
}

bool VulkanBackend::_swapchainMatchesSurface()
{
    auto details = _drawableDetails();
    return _swapchain->matchesSurface(*_deviceManager->getPhysicalDevice(), *_surface->getSurface(), &details);
}

void VulkanBackend::_createSwapchain()
{
    auto details = _drawableDetails();
    _swapchain->createSwapChain(&details, *_surface->getSurface(), _deviceManager.get(), _presentMode, 2,
                                _window->transparentFramebuffer());
    const VkExtent2D extent = *_swapchain->getExtent2D();
    const std::vector<VkImage> &images = _swapchain->getSwapChainImages();
    _windowSize = {extent.width, extent.height};
    _windowFormats.colour = _swapchain->getChoosedSurfaceFormat()->format;
    _windowAttachments->create(images, extent, _windowFormats);
    _frameSync->resizeSwapchain(static_cast<u32>(images.size()));

    //! Already there, unless the surface came back with another format, as a window moved to an HDR display can.
    if (!_pipelines->find(_windowFormats))
        throw AuraException("Vulkan: the driver rejected the built-in pipelines");
    for (Pipeline &pipeline : _customPipelines)
        (void)_variant(pipeline, _windowFormats);
}

void VulkanBackend::refreshWindow(bool resized)
{
    //! Size events repeat without the size changing (a system bar appearing, a focus change), and a rebuild is a blank
    //! stretch the user sees: only a stale swapchain or another extent earns one.
    if (!_swapchain->outOfDate() && (!resized || _swapchainMatchesSurface()))
        return;
    //! The old images may still be drawn to or shown, and only an idle queue proves the presents are over too. This is
    //! the one wait of a resize.
    _queue->waitIdle();
    _swapchain->initSwapChainSupportDetails(*_deviceManager->getPhysicalDevice(), *_surface->getSurface());
    _createSwapchain();
}

void VulkanBackend::recreateSurface()
{
    _queue->waitIdle();
    //! The swapchain belongs to the surface, so here it cannot be handed on to the new one.
    _windowAttachments->destroy();
    _swapchain->cleanup();
    _surface.reset();
    _createSurface();
    _swapchain->initSwapChainSupportDetails(*_deviceManager->getPhysicalDevice(), *_surface->getSurface());
    _createSwapchain();
}

// The frame

bool VulkanBackend::beginFrame([[maybe_unused]] bool timed)
{
    {
        AURA_FRAME_SCOPE(FramePhase::WaitFence);
        _frameSync->wait(*_queue, _slot);
    }
    //! From here on the GPU is done with everything this slot wrote last time.
    _sweep(_queue->reached());
    Frame &frame = _frames[_slot];
    _commands->resetRenderPools(_slot);
    frame.arena->reset();
    frame.retired.clear();
    VkCommandManager::beginCommandBuffer(frame.commands);

#ifdef AURA_PROFILE_FRAME
    //! Its timestamps are readable now, and at no cost; asked for any earlier they would stall the CPU. The time
    //! reported therefore trails by the frames in flight.
    _timestamps.resolve(_slot);
    if (timed && !_timestamps.isReady() && !_timestampsMissing)
        _timestampsMissing = !_timestamps.initialize(_device, *_deviceManager->getPhysicalDevice(), _queueFamily,
                                                     static_cast<u32>(_frames.size()));
    _timed = timed && _timestamps.isReady();
    if (_timed)
        _timestamps.writeBegin(frame.commands, _slot);
#endif
    return true;
}

bool VulkanBackend::acquireWindow()
{
    //! Waits with no timeout, which IRenderer keeps away from a minimized window and a backgrounded Android surface.
    _image = _swapchain->acquireNextImage(_frameSync->acquired(_slot), _window->getWindowFlags());
    //! None when the swapchain is stale or the surface lost: the next frame rebuilds it.
    return _image < _swapchain->getSwapChainImages().size();
}

VulkanBackend::Pass VulkanBackend::_passOn(const Target *target) const
{
    if (!target)
    {
        const VkWindowAttachments &window = *_windowAttachments;
        return {.formats = _windowFormats,
                .extent = {_windowSize.x, _windowSize.y},
                .colour = _swapchain->getSwapChainImages()[_image],
                .colourView = window.swapchainView(_image),
                .multisampled = window.multisampled().image.image,
                .multisampledView = window.multisampled().view,
                .depth = window.depth().image.image,
                .depthView = window.depth().view,
                .rest = ImageUse::Present};
    }
    const VkTextureStore::Entry &picture = (*_textures)[target->picture];
    Pass pass{.formats = target->formats, .extent = target->extent};
    if (target->formats.colour == VK_FORMAT_UNDEFINED)
    {
        pass.depth = picture.image.image;
        pass.depthView = picture.view;
        return pass;
    }
    pass.colour = picture.image.image;
    pass.colourView = picture.view;
    pass.depth = target->depth.image;
    pass.depthView = target->depthView;
    return pass;
}

bool VulkanBackend::beginPass(RenderTargetHandle handle, const glm::vec4 &clear)
{
    _pass = _passOn(_targets.find(handle));
    _passPipelines = _pipelines->find(_pass.formats);
    const VkCommandBuffer cmd = _frames[_slot].commands;
    const bool coloured = _pass.colour != VK_NULL_HANDLE;
    const bool resolved = _pass.multisampled != VK_NULL_HANDLE;

    /*
     * Everything is cleared, so nothing has to survive the transition into the pass: `discard` throughout. What does
     * matter is the order against the last use of each image, which its `from` names. The window's depth and
     * multisampled images are one of each for all frames in flight, so for them that last use is the previous frame's
     * pass, possibly still running.
     */
    std::array<ImageTransition, 3> transitions;
    usize count = 0;
    if (coloured)
        transitions[count++] = {
            .image = _pass.colour, .from = _pass.rest, .to = ImageUse::ColourAttachment, .discard = true};
    if (resolved)
        transitions[count++] = {.image = _pass.multisampled,
                                .from = ImageUse::ColourAttachment,
                                .to = ImageUse::ColourAttachment,
                                .discard = true};
    if (_pass.depth != VK_NULL_HANDLE)
        transitions[count++] = {.image = _pass.depth,
                                .from = coloured ? ImageUse::DepthAttachment : _pass.rest,
                                .to = ImageUse::DepthAttachment,
                                .discard = true,
                                .aspect = VK_IMAGE_ASPECT_DEPTH_BIT};
    recordTransitions(cmd, std::span{transitions}.first(count));

    //! With MSAA only the resolved picture is kept; the samples never leave the tile memory of a GPU that has it.
    //! https://docs.vulkan.org/samples/latest/samples/performance/msaa/README.html
    const VkRenderingAttachmentInfo colour{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = resolved ? _pass.multisampledView : _pass.colourView,
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .resolveMode = resolved ? VK_RESOLVE_MODE_AVERAGE_BIT : VK_RESOLVE_MODE_NONE,
        .resolveImageView = resolved ? _pass.colourView : VK_NULL_HANDLE,
        .resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = resolved ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue = {.color = {{clear.r, clear.g, clear.b, clear.a}}},
    };
    const VkRenderingAttachmentInfo depth{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = _pass.depthView,
        .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        //! Depth is wanted after the pass only where it is the picture.
        .storeOp = coloured ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue = {.depthStencil = {1.0f, 0}},
    };
#ifdef VK_KHR_maintenance7
    constexpr VkRenderingFlags kMixed = VK_RENDERING_CONTENTS_INLINE_BIT_KHR;
#else
    constexpr VkRenderingFlags kMixed = 0; //!< Never used: the device manager reports no maintenance7.
#endif
    constexpr std::array kContents{VkRenderingFlags{0},
                                   VkRenderingFlags{kMixed | VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT},
                                   VkRenderingFlags{VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT}};
    const VkRenderingInfo rendering{
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .flags = kContents[static_cast<usize>(_contents)],
        .renderArea = {{0, 0}, _pass.extent},
        .layerCount = 1,
        .colorAttachmentCount = _pass.formats.colourCount(),
        .pColorAttachments = &colour,
        .pDepthAttachment = _pass.depth != VK_NULL_HANDLE ? &depth : nullptr,
    };
    vkCmdBeginRendering(cmd, &rendering);
    _openSecondary();
    return true;
}

void VulkanBackend::_openSecondary()
{
    //! A fresh recorder either way: nothing bound in the frame's buffer survives executing secondary ones.
    //! https://docs.vulkan.org/spec/latest/chapters/cmdbuffers.html#vkCmdExecuteCommands
    if (_contents != PassContents::Secondary)
    {
        _recorder = {_frames[_slot].commands, _pass.extent};
        return;
    }
    const VkCommandBuffer cmd = _commands->acquireSecondaryCommandBuffer(_slot);
    VkCommandManager::beginSecondaryCommandBuffer(cmd, _pass.formats);
    _recorder = {cmd, _pass.extent};
}

void VulkanBackend::_closeSecondary()
{
    if (_contents == PassContents::Secondary)
    {
        VkCommandManager::endCommandBuffer(_recorder.get());
        _secondaries.push_back(_recorder.get());
    }
    _recorder = {};
}

void VulkanBackend::endPass()
{
    _closeSecondary();
    const VkCommandBuffer cmd = _frames[_slot].commands;
    if (!_secondaries.empty())
        vkCmdExecuteCommands(cmd, static_cast<u32>(_secondaries.size()), _secondaries.data());
    _secondaries.clear();
    vkCmdEndRendering(cmd);

    //! The picture goes back to its resting use, where a present, a later pass or a readback expects it.
    if (_pass.colour != VK_NULL_HANDLE)
        recordTransition(cmd, {.image = _pass.colour, .from = ImageUse::ColourAttachment, .to = _pass.rest});
    else
        recordTransition(cmd, {.image = _pass.depth,
                               .from = ImageUse::DepthAttachment,
                               .to = _pass.rest,
                               .aspect = VK_IMAGE_ASPECT_DEPTH_BIT});
    _passPipelines = nullptr;
}

void VulkanBackend::submit(bool window)
{
    Frame &frame = _frames[_slot];
#ifdef AURA_PROFILE_FRAME
    if (_timed)
        _timestamps.writeEnd(frame.commands, _slot);
#endif
    VkCommandManager::endCommandBuffer(frame.commands);
    _flush(*frame.arena);

    //! The uploads first, in the same submission: the barriers that end them hold for the frame's commands too.
    std::array<VkCommandBuffer, 2> commands{};
    usize count = 0;
    if (const VkCommandBuffer uploads = _uploads->close(); uploads != VK_NULL_HANDLE)
        commands[count++] = uploads;
    commands[count++] = frame.commands;
    const u64 value = _queue->submit({
        .commands = std::span{commands}.first(count),
        .acquired = window ? _frameSync->acquired(_slot) : VK_NULL_HANDLE,
        .renderFinished = window ? _frameSync->renderFinished(_image) : VK_NULL_HANDLE,
    });
    _uploads->submitted(value);
    _frameSync->submitted(_slot, value);
    for (std::unique_ptr<Grave> &grave : _dying)
        _graveyard.emplace_back(value, std::move(grave));
    _dying.clear();
    _slot = (_slot + 1) % static_cast<u32>(_frames.size());
}

gpu::IGpuBackend::Presented VulkanBackend::present()
{
    wma::WindowFlags *flags = _window->getWindowFlags();
    const bool queued =
        _swapchain->presentBackToSwapChain(_queue->handle(), _frameSync->renderFinished(_image), _image, flags);
    //! A rotation can raise its size event before the surface has the new size; the swapchain was then built to the old
    //! one, and Android reports that only as the suboptimal result a rotated phone gives permanently.
    if (_swapchain->takeUnverified() && !_swapchainMatchesSurface())
        _swapchain->markOutOfDate();
    return {.queued = queued,
            .shown = !_swapchain->outOfDate() && !flags->surfaceLost,
            .waitsForDisplay = _swapchain->presentWaitsForDisplay()};
}

} // namespace vk
} // namespace aura3d
