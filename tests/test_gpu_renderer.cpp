// GpuRenderer's side of the IGpuBackend contract, driven headless: a scripted backend that records what it is asked,
// on a FakeWindow. Every check here guards a bug GpuRenderer once had; the backends' own side is test_gpu_backends.
#include <array>
#include <memory>
#include <vector>

#include "aura/Core/AuraException/AuraException.h"
#include "aura/Core/AuraSettings/AuraSettings.h"
#include "aura/Core/JobSystem/JobSystem.h"
#include "aura/Renderer/Gpu/GpuRenderer.h"
#ifdef AURA_HAS_VULKAN
#include "aura/Renderer/Vulkan/VkAura/VkDeviceManager/VkDeviceManager.h"
#endif

#include "TestUtils.h"
#include "WindowTestUtils.h"

using namespace aura3d;

namespace
{

//! Hands out what GpuRenderer asks for and remembers it. Nothing is drawn.
class ScriptedBackend final : public gpu::IGpuBackend
{
  public:
    struct ArenaBlock final : gpu::ArenaBlock
    {
        std::vector<std::byte> storage;
    };

    // What the checks read.
    usize buildTargets = 0;
    usize refreshes = 0;
    bool refreshThrows = false;
    std::vector<gfx::MaterialUniforms> materials;
    gpu::GpuLimits limitsGiven{.uniformAlignment = 256, .textureSize = 4096};

    [[nodiscard]] RendererChoice choice() const noexcept override
    {
        return RendererChoice::VULKAN;
    }
    [[nodiscard]] wma::GraphicsAPI windowApi(wma::WindowBackend) const noexcept override
    {
        return wma::GraphicsAPI::Vulkan;
    }
    void open(wma::IWindowManager &, AuraSettings &, const JobSystem *) override
    {
    }
    void close() noexcept override
    {
    }
    [[nodiscard]] const gpu::GpuLimits &limits() const noexcept override
    {
        return limitsGiven;
    }
    [[nodiscard]] glm::uvec2 windowSize() const noexcept override
    {
        return {64, 48};
    }
    void recreateSurface() override
    {
    }
    void refreshWindow(bool) override
    {
        ++refreshes;
        if (refreshThrows)
            throw AuraException("scripted: the swapchain cannot be rebuilt");
    }
    bool beginFrame(bool) override
    {
        return true;
    }
    bool acquireWindow() override
    {
        return true;
    }
    bool beginPass(RenderTargetHandle, const glm::vec4 &) override
    {
        return true;
    }
    void endPass() override
    {
    }
    void submit(bool) override
    {
        _arena.reset();
    }
    Presented present() override
    {
        return {.queued = true, .shown = true};
    }
    [[nodiscard]] gpu::FrameArena &arena() noexcept override
    {
        return _arena;
    }
    [[nodiscard]] bool createVertexBuffer(std::span<const gfx::Vertex3D>) override
    {
        return true;
    }
    [[nodiscard]] bool createIndexBuffer(std::span<const std::byte>, u32) override
    {
        return true;
    }
    [[nodiscard]] bool createTexture(const TextureDesc &, std::span<const std::byte>) override
    {
        return true;
    }
    void writeTexture(TextureHandle, glm::uvec2, glm::uvec2, std::span<const std::byte>) override
    {
    }
    [[nodiscard]] bool readTexture(TextureHandle, std::span<std::byte>) override
    {
        return true;
    }
    [[nodiscard]] bool buildTarget(RenderTargetHandle, TextureHandle, const RenderTargetDesc &) override
    {
        ++buildTargets;
        return true;
    }
    void createMaterial(const gfx::MaterialUniforms &uniforms, const std::array<TextureHandle, 3> &) override
    {
        materials.push_back(uniforms);
    }
    [[nodiscard]] bool createBuffer(usize, std::span<const std::byte>) override
    {
        return true;
    }
    void writeBuffer(BufferHandle, usize, std::span<const std::byte>) override
    {
    }
    [[nodiscard]] bool readBuffer(BufferHandle, usize, std::span<std::byte>) override
    {
        return true;
    }
    void copyToBuffer(const gpu::Slice &, BufferHandle, usize) override
    {
    }
    void copyToVertices(const gpu::Slice &, VertexBufferHandle) override
    {
    }
    [[nodiscard]] bool createPipeline(const PipelineDesc &) override
    {
        return true;
    }
    [[nodiscard]] bool createKernel(const ComputeDesc &) override
    {
        return true;
    }
    [[nodiscard]] bool reload(const gpu::EngineShaders &) override
    {
        return true;
    }
    void drawScene(const gpu::FrameUniforms &, gpu::ArenaBlock &, std::span<const gpu::SceneDraw>) override
    {
    }
    void drawSceneIndirect(const gpu::FrameUniforms &, BufferHandle, const gpu::SceneDraw &, BufferHandle,
                           usize) override
    {
    }
    void drawBatch(const gpu::BatchDraw &) override
    {
    }
    void drawQuads(const gpu::QuadDraw &) override
    {
    }
    void drawPipeline(const gpu::PipelineCall &) override
    {
    }
    void dispatch(const gpu::KernelCall &) override
    {
    }

  private:
    gpu::FrameArena _arena{[](usize bytes)
                           {
                               auto block = std::make_unique<ArenaBlock>();
                               block->storage.resize(bytes);
                               block->bytes = block->storage;
                               return block;
                           }};
};

//! A GpuRenderer on a ScriptedBackend and a FakeWindow, both kept reachable.
struct Rig
{
    JobSystem jobs{1};
    ScriptedBackend *backend = nullptr;
    test::FakeWindow *window = nullptr;
    std::unique_ptr<gpu::GpuRenderer> renderer;

    explicit Rig(bool initialize = true)
    {
        auto made = std::make_unique<ScriptedBackend>();
        backend = made.get();
        renderer = std::make_unique<gpu::GpuRenderer>(wma::WindowDetails{.width = 64, .height = 48}, std::move(made));
        renderer->setWindowFactory(
            [this](auto, const wma::WindowDetails &details, auto)
            {
                auto fake = std::make_unique<test::FakeWindow>();
                fake->details.width = details.width;
                fake->details.height = details.height;
                window = fake.get();
                return fake;
            });
        if (initialize)
            renderer->initialize(AuraSettings::get(), &jobs);
    }
};

void resizeWaitsForTheFrameToEnd()
{
    //! A frame that drew into a target refers to its images; replacing them under it invalidates its command buffer.
    //! https://docs.vulkan.org/spec/latest/chapters/cmdbuffers.html#commandbuffers-lifecycle
    Rig rig;
    IRenderer &renderer = *rig.renderer;
    const RenderTargetHandle target = renderer.createRenderTarget({.width = 16, .height = 16});
    const usize built = rig.backend->buildTargets;

    AURA_CHECK(renderer.beginFrame(), "a frame begins");
    AURA_CHECK(renderer.beginRenderPass(target), "and draws into the target");
    renderer.endRenderPass();
    AURA_CHECK(!renderer.resizeRenderTarget(target, 32, 32), "a target drawn this frame is not resized mid-frame");
    AURA_CHECK(rig.backend->buildTargets == built, "and its images are left alone");
    renderer.endFrame();

    AURA_CHECK(renderer.resizeRenderTarget(target, 32, 32), "between frames it is resized");
    AURA_CHECK(renderer.targetSize(target) == glm::uvec2(32, 32), "to the new size");
}

void windowChangesNeverThrowOrInterruptAFrame()
{
    //! refreshWindow() may throw (IGpuBackend::Errors); a window change is a lost surface, recovered on the next frame.
    Rig rig;
    IRenderer &renderer = *rig.renderer;
    rig.backend->refreshThrows = true;
    bool threw = false;
    try
    {
        renderer.handleWindowChanges();
    }
    catch (...)
    {
        threw = true;
    }
    AURA_CHECK(!threw, "a swapchain that cannot be rebuilt does not throw out of handleWindowChanges()");
    AURA_CHECK(rig.window->getWindowFlags()->surfaceLost, "it marks the surface lost, to be rebuilt next frame");

    rig.backend->refreshThrows = false;
    rig.window->getWindowFlags()->surfaceLost = false;
    AURA_CHECK(renderer.beginFrame(), "a frame begins");
    const usize refreshes = rig.backend->refreshes;
    renderer.handleWindowChanges();
    AURA_CHECK(rig.backend->refreshes == refreshes, "the swapchain is not rebuilt under a frame being recorded");
    renderer.endFrame();

    //! A minimized window has no size to build images of: zero is invalid usage.
    //! https://docs.vulkan.org/spec/latest/chapters/VK_KHR_surface/wsi.html#VUID-VkSwapchainCreateInfoKHR-imageExtent-01689
    rig.window->getWindowFlags()->setState(wma::WindowState::Minimized, true);
    const usize beforeMinimized = rig.backend->refreshes;
    renderer.handleWindowChanges();
    AURA_CHECK(rig.backend->refreshes == beforeMinimized, "nor for a minimized window");
}

void materialsLineUpWithTheBackend()
{
    //! GpuRenderer's handle n is the backend's material n; the backend's 0 is the default one.
    Rig rig(false);
    IRenderer &renderer = *rig.renderer;
    const MaterialHandle early = renderer.createMaterial(Material{});
    AURA_CHECK(!isValidHandle(early), "a material asked for before initialize() is refused, as a texture is");

    renderer.initialize(AuraSettings::get(), &rig.jobs);
    const MaterialHandle first = renderer.createMaterial(Material{.tint = {1, 0, 0, 1}});
    AURA_CHECK(isValidHandle(first) && first.value() < rig.backend->materials.size(), "the backend holds it");
    AURA_CHECK(first.value() < rig.backend->materials.size() &&
                   rig.backend->materials[first.value()].tint == glm::vec4(1, 0, 0, 1),
               "at the index its handle names");
}

void substitutedMapsAreNotFlagged()
{
    //! A map the engine's shaders cannot read is bound as white; flagged, the normal map would bend every normal.
    Rig rig;
    IRenderer &renderer = *rig.renderer;
    const RenderTargetHandle depth =
        renderer.createRenderTarget({.width = 8, .height = 8, .format = TextureFormat::Depth});
    const TextureHandle depthMap = renderer.renderTargetTexture(depth);
    const TextureHandle colour = renderer.createSolidColorTexture(128, 128, 255, 255);

    renderer.createMaterial(Material{.normalMap = depthMap, .emissiveMap = colour});
    const gfx::MaterialUniforms &made = rig.backend->materials.back();
    AURA_CHECK((made.maps & gfx::MaterialUniforms::kNormalMap) == 0, "a depth map given as normal map is not flagged");
    AURA_CHECK((made.maps & gfx::MaterialUniforms::kEmissiveMap) != 0, "a colour texture still is");

    rig.backend->limitsGiven.textures = colour.value() - 1;
    renderer.createMaterial(Material{.emissiveMap = colour});
    AURA_CHECK((rig.backend->materials.back().maps & gfx::MaterialUniforms::kEmissiveMap) == 0,
               "nor is a texture past the ones the shaders can tell apart");
}

#ifdef AURA_HAS_VULKAN
void vulkanAsksForWhatIndirectDrawsNeed()
{
    //! Without drawIndirectFirstInstance a DrawIndexedIndirect's firstInstance other than 0 is undefined; validation
    //! cannot see it on the CPU, as the arguments are GPU memory.
    //! https://docs.vulkan.org/spec/latest/chapters/drawing.html#VUID-VkDrawIndexedIndirectCommand-firstInstance-00554
    VkPhysicalDeviceFeatures offered{};
    offered.drawIndirectFirstInstance = VK_TRUE;
    offered.samplerAnisotropy = VK_TRUE;
    const VkPhysicalDeviceFeatures chosen = vk::chosenFeatures(offered);
    AURA_CHECK(chosen.drawIndirectFirstInstance == VK_TRUE,
               "Vulkan turns on drawIndirectFirstInstance where it exists");
    AURA_CHECK(chosen.samplerAnisotropy == VK_TRUE, "and anisotropic filtering");
    AURA_CHECK(chosen.shaderSampledImageArrayDynamicIndexing == VK_TRUE, "and what the bindless table requires");

    const VkPhysicalDeviceFeatures bare = vk::chosenFeatures({});
    AURA_CHECK(bare.drawIndirectFirstInstance == VK_FALSE && bare.samplerAnisotropy == VK_FALSE,
               "and asks for no optional feature a device lacks");
}
#endif

} // namespace

int main()
{
    ink::LogManager::getInstance().setGlobalLevel(ink::LogLevel::OFF);
    resizeWaitsForTheFrameToEnd();
    windowChangesNeverThrowOrInterruptAFrame();
    materialsLineUpWithTheBackend();
    substitutedMapsAreNotFlagged();
#ifdef AURA_HAS_VULKAN
    vulkanAsksForWhatIndirectDrawsNeed();
#endif
    return aura3d::test::failureCount() == 0 ? 0 : 1;
}
