#include "aura/Renderer/Vulkan/VulkanRenderer.h"

#include <algorithm>

#include "aura/Core/AuraException/AuraException.h"
#include "aura/Core/Profiling/FrameProfiler.h"
#include "aura/aura.h"

namespace aura3d
{
namespace vk
{

wma::WindowDetails VulkanRenderer::_drawableDetails() const
{
    const auto framebuffer = _windowManagerApi->getFramebufferSize();
    auto details = *_windowManagerApi->getWindowDetails();
    details.width = framebuffer.width;
    details.height = framebuffer.height;
    return details;
}

bool VulkanRenderer::_swapchainMatchesSurface()
{
    auto details = _drawableDetails();
    return _vkSwapChainManager->matchesSurface(*_vkDeviceManager->getPhysicalDevice(), *_vkSurfaceManager->getSurface(),
                                               &details);
}

void VulkanRenderer::_buildSwapchainResources()
{
    auto details = _drawableDetails();
    _vkSwapChainManager->createSwapChain(&details, *_vkSurfaceManager->getSurface(), _vkDeviceManager.get(), 2,
                                         _windowManagerApi->transparentFramebuffer());

    _windowFormats = {_vkSwapChainManager->getChoosedSurfaceFormat()->format, kDepthFormat, _msaaSamples};
    const std::vector<VkImage> &images = _vkSwapChainManager->getSwapChainImages();
    _windowAttachments->create(images, *_vkSwapChainManager->getExtent2D(), _windowFormats);
    _imagesCount = static_cast<u32>(images.size());
    _frameSync->resizeSwapchain(_imagesCount);
}

void VulkanRenderer::handleWindowChanges()
{
    //! The old images may still be drawn to or shown, and only an idle queue proves the presents are over too. This is
    //! the one wait of a resize: pipelines, descriptor sets and uniform buffers do not depend on the window's size.
    //! Until everything is rebuilt no frame may use it, so a throw below leaves the window out of the frame.
    _pipelineReady = false;
    _queue->waitIdle();
    _vkSwapChainManager->initSwapChainSupportDetails(*_vkDeviceManager->getPhysicalDevice(),
                                                     *_vkSurfaceManager->getSurface());
    _buildSwapchainResources();
    //! A no-op unless the surface came back with another format, as a window moved to an HDR display can.
    _addPass(_windowFormats);
    _pipelineReady = true;
}

void VulkanRenderer::_recreateSurfaceAndSwapchain()
{
    _pipelineReady = false;
    _queue->waitIdle();

    //! The swapchain belongs to the surface, so here it cannot be handed on to the new one.
    _windowAttachments->destroy();
    _vkSwapChainManager->cleanup();
    _vkSurfaceManager.reset();
    _vkSurfaceManager = std::make_unique<VkSurfaceManager>(
        _vkInstance->getVkInstance(), _windowManagerApi->getBackendType(), _windowManagerApi->getWindowInstance(),
        _windowManagerApi->getNativeDisplayHandle());
    handleWindowChanges();
}

glm::uvec2 VulkanRenderer::renderTargetSize() const noexcept
{
    if (_recordState == RecordState::InPass)
        return {_pass.extent.width, _pass.extent.height};
    if (!_vkSwapChainManager || !_vkSwapChainManager->getExtent2D())
        return glm::uvec2{0};
    const VkExtent2D extent = *_vkSwapChainManager->getExtent2D();
    return {extent.width, extent.height};
}

} // namespace vk
} // namespace aura3d
