#include "aura/Renderer/RendererFactory.h"

#if defined(AURA_HAS_VULKAN) || defined(AURA_HAS_WEBGPU)
#include "aura/Renderer/Gpu/GpuRenderer.h"
#endif
#ifdef AURA_HAS_VULKAN
#include "aura/Renderer/Vulkan/VkAura/VkLoader/VkLoader.h"
#include "aura/Renderer/Vulkan/VulkanBackend.h"
#endif
#ifdef AURA_HAS_WEBGPU
#include "aura/Renderer/WebGPU/WebGpuBackend.h"
#endif
#ifdef AURA_HAS_CPU
#include "aura/Renderer/Software/CPURenderer.h"
#endif

#include <array>
#include <stdexcept>

#include "aura/aura.h"

namespace aura3d
{

namespace
{

/*
 * Degradation order shared by resolve() and create(). Starting from the requested backend we walk towards
 * progressively more portable ones: no usable Vulkan driver lands on WebGPU, which can also run over Direct3D 12,
 * Metal or OpenGL ES, and then on the software rasteriser, which needs no GPU at all.
 */
constexpr std::array<RendererChoice, 3> kFallbackChain = {
    RendererChoice::VULKAN,
    RendererChoice::WEBGPU,
    RendererChoice::SOFTWARE,
};

} // namespace

Camera::ClipSpace RendererFactory::clipSpaceFor(RendererChoice choice) noexcept
{
    switch (choice)
    {
    case RendererChoice::VULKAN:
    case RendererChoice::WEBGPU: //! https://www.w3.org/TR/webgpu/#coordinate-systems
        return Camera::ClipSpace::Vulkan;

    case RendererChoice::SOFTWARE:
        return Camera::ClipSpace::OpenGL;
    }

    //! Unreachable for any enumerator -- the switch is exhaustive, so adding a
    //! backend without answering here is a -Wswitch warning, not a silent
    //! fall-through to the wrong convention.
    return Camera::ClipSpace::OpenGL;
}

RendererChoice RendererFactory::defaultChoice() noexcept
{
#if defined(AURA_HAS_VULKAN)
    return RendererChoice::VULKAN;
#elif defined(AURA_HAS_WEBGPU)
    return RendererChoice::WEBGPU; //! Apple and the web, where cmake/Platform.cmake leaves Vulkan out.
#else
    return RendererChoice::SOFTWARE;
#endif
}

bool RendererFactory::isAvailable(RendererChoice choice) noexcept
{
    switch (choice)
    {
    case RendererChoice::VULKAN:
#ifdef AURA_HAS_VULKAN
        //! Compiled in is not enough where libvulkan is opened at run time.
        return vk::loader::load();
#else
        return false;
#endif

#ifdef AURA_HAS_WEBGPU
    case RendererChoice::WEBGPU:
#endif
#ifdef AURA_HAS_CPU
    case RendererChoice::SOFTWARE:
#endif
        return true;
    default:
        return false;
    }
}

RendererChoice RendererFactory::resolve(RendererChoice choice) noexcept
{
    if (isAvailable(choice))
        return choice;

    //! The platform's own preference outranks the chain below.
    const RendererChoice preferred = defaultChoice();
    if (preferred != choice && isAvailable(preferred))
        return preferred;

    //! Continue the chain from the requested entry downwards.
    bool reached = false;
    for (RendererChoice candidate : kFallbackChain)
    {
        if (candidate == choice)
            reached = true;

        if (reached && isAvailable(candidate))
            return candidate;
    }

    //! The request sits outside the chain (or nothing below it exists):
    //! accept anything that was compiled in.
    for (RendererChoice candidate : kFallbackChain)
    {
        if (isAvailable(candidate))
            return candidate;
    }

    return choice;
}

std::optional<RendererChoice> RendererFactory::fallbackAfter(RendererChoice choice) noexcept
{
    bool reached = false;
    for (RendererChoice candidate : kFallbackChain)
    {
        if (reached && isAvailable(candidate))
            return candidate;
        if (candidate == choice)
            reached = true;
    }
    return std::nullopt;
}

std::unique_ptr<IRenderer> RendererFactory::create(RendererChoice choice, const wma::WindowDetails &details)
{
    const RendererChoice resolved = resolve(choice);

    if (resolved != choice)
    {
        INK_WARN << "RendererFactory: backend '" << RendererChoiceToString(choice)
                 << "' is not available (not compiled in, or its system library is missing); falling back to '"
                 << RendererChoiceToString(resolved) << "'";
    }

    std::unique_ptr<IRenderer> renderer;

    switch (resolved)
    {
#ifdef AURA_HAS_VULKAN
    case RendererChoice::VULKAN:
        renderer = std::make_unique<gpu::GpuRenderer>(details, std::make_unique<vk::VulkanBackend>());
        break;
#endif

#ifdef AURA_HAS_WEBGPU
    case RendererChoice::WEBGPU:
        renderer = std::make_unique<gpu::GpuRenderer>(details, std::make_unique<webgpu::WebGpuBackend>());
        break;
#endif

#ifdef AURA_HAS_CPU
    case RendererChoice::SOFTWARE:
        renderer = std::make_unique<cpu::CPURenderer>(details);
        break;
#endif

    default:
        //! Only reachable when every backend was switched off at configure time,
        //! which leaves nothing to degrade to.
        throw std::runtime_error("RendererFactory: no renderer backend was compiled into this build "
                                 "(enable at least one of AURA_ENABLE_VULKAN/WEBGPU/CPU)");
    }

    /*
     * Applied here rather than left to the caller because this is the single
     * point every renderer is constructed through. A projection built for the
     * wrong depth range does not fail -- it z-fights -- so the one thing that
     * must not be possible is constructing a backend and forgetting.
     */
    Camera::setClipSpace(clipSpaceFor(resolved));

    return renderer;
}

} // namespace aura3d
