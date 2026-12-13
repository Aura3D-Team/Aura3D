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
    std::vector<gfx::MaterialUniforms> materials; //!< By slot, as the shaders index them.
    gfx::MaterialUniforms lastMaterial;           //!< The one written last.
    std::vector<TextureHandle> textures;          //!< Where createTexture() was asked to make each.
    usize destroyed = 0;                          //!< destroy() calls, of any kind.
    bool submitThrows = false;                    //!< submit() fails as a lost Vulkan device does.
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
        if (submitThrows)
            throw AuraException("scripted: the device was lost");
    }
    Presented present() override
    {
        return {.queued = true, .shown = true};
    }
    [[nodiscard]] gpu::FrameArena &arena() noexcept override
    {
        return _arena;
    }
    [[nodiscard]] bool createVertexBuffer(VertexBufferHandle, std::span<const gfx::Vertex3D>) override
    {
        return true;
    }
    [[nodiscard]] bool createIndexBuffer(IndexBufferHandle, std::span<const std::byte>, u32) override
    {
        return true;
    }
    [[nodiscard]] bool createTexture(TextureHandle at, const TextureDesc &, std::span<const std::byte>) override
    {
        textures.push_back(at);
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
    void createMaterial(MaterialHandle at, const gfx::MaterialUniforms &uniforms,
                        const std::array<TextureHandle, 3> &) override
    {
        const usize slot = at.isValid() ? at.slot() : 0;
        if (slot >= materials.size())
            materials.resize(slot + 1);
        materials[slot] = uniforms;
        lastMaterial = uniforms;
    }
    [[nodiscard]] bool createBuffer(BufferHandle, usize, std::span<const std::byte>) override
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
    [[nodiscard]] bool createPipeline(PipelineHandle, const PipelineDesc &) override
    {
        return true;
    }
    [[nodiscard]] bool createKernel(ComputeHandle, const ComputeDesc &) override
    {
        return true;
    }
    void destroy(VertexBufferHandle) override
    {
        ++destroyed;
    }
    void destroy(IndexBufferHandle) override
    {
        ++destroyed;
    }
    void destroy(TextureHandle) override
    {
        ++destroyed;
    }
    void destroy(RenderTargetHandle) override
    {
        ++destroyed;
    }
    void destroy(MaterialHandle) override
    {
        ++destroyed;
    }
    void destroy(BufferHandle) override
    {
        ++destroyed;
    }
    void destroy(PipelineHandle) override
    {
        ++destroyed;
    }
    void destroy(ComputeHandle) override
    {
        ++destroyed;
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
    AURA_CHECK(isValidHandle(first) && first.slot() < rig.backend->materials.size(), "the backend holds it");
    AURA_CHECK(first.slot() < rig.backend->materials.size() &&
                   rig.backend->materials[first.slot()].tint == glm::vec4(1, 0, 0, 1),
               "at the slot its handle names");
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
    const gfx::MaterialUniforms made = rig.backend->lastMaterial;
    AURA_CHECK((made.maps & gfx::MaterialUniforms::kNormalMap) == 0, "a depth map given as normal map is not flagged");
    AURA_CHECK((made.maps & gfx::MaterialUniforms::kEmissiveMap) != 0, "a colour texture still is");

    rig.backend->limitsGiven.textures = colour.slot() - 1;
    renderer.createMaterial(Material{.emissiveMap = colour});
    AURA_CHECK((rig.backend->lastMaterial.maps & gfx::MaterialUniforms::kEmissiveMap) == 0,
               "nor is a texture past the ones the shaders can tell apart");
}

void destroyedTexturesGoStale()
{
    //! A handle kept after destroy() must not name whatever takes its slot next:
    //! https://floooh.github.io/2018/06/17/handles-vs-pointers.html
    Rig rig;
    IRenderer &renderer = *rig.renderer;
    const TextureHandle texture = renderer.createSolidColorTexture(255, 0, 0, 255);
    const MaterialHandle material = renderer.createMaterial(Material{.normalMap = texture});
    AURA_CHECK((rig.backend->lastMaterial.maps & gfx::MaterialUniforms::kNormalMap) != 0, "a material uses the map");

    const usize destroyed = rig.backend->destroyed;
    AURA_CHECK(renderer.destroyTexture(texture), "a texture is destroyed");
    AURA_CHECK(rig.backend->destroyed == destroyed + 1, "the backend is told");
    AURA_CHECK(!renderer.destroyTexture(texture), "only once: the handle is stale");
    AURA_CHECK(rig.backend->materials[material.slot()].maps == 0,
               "a material that used it is written again without the map, as its slot may go to another texture");

    //! The bindless slot may still be read by the frames in flight: it is not given out again until they are done.
    const TextureHandle soon = renderer.createSolidColorTexture(0, 255, 0, 255);
    AURA_CHECK(soon.slot() != texture.slot(), "a texture made at once gets another slot");
    for (u32 frame = 0; frame <= rig.backend->limitsGiven.framesInFlight; ++frame)
    {
        AURA_CHECK(renderer.beginFrame(), "frames go by");
        renderer.endFrame();
    }
    const TextureHandle later = renderer.createSolidColorTexture(0, 0, 255, 255);
    AURA_CHECK(later.slot() == texture.slot() && later != texture, "after them the slot is reused, under a new handle");
    AURA_CHECK(rig.backend->textures.back() == later, "and the backend is asked to make it at that handle");
    AURA_CHECK(!renderer.destroyTexture(texture) && renderer.destroyTexture(later),
               "the old handle still names nothing, the new one its texture");
}

void destroyingFreesWhatEachResourceOwns()
{
    Rig rig;
    IRenderer &renderer = *rig.renderer;
    const MeshHandle mesh = renderer.createMesh(gfx::Mesh3D{{{}, {}, {}}, {0, 1, 2}});
    AURA_CHECK(isValidHandle(mesh) && renderer.meshIndexCount(mesh) == 3, "a mesh is made");
    usize destroyed = rig.backend->destroyed;
    AURA_CHECK(renderer.destroyMesh(mesh), "and destroyed");
    AURA_CHECK(rig.backend->destroyed == destroyed + 2, "with its vertex and index buffers");
    AURA_CHECK(renderer.meshIndexCount(mesh) == 0 && !renderer.destroyMesh(mesh), "its handle names nothing after");

    const RenderTargetHandle target = renderer.createRenderTarget({.width = 8, .height = 8});
    const TextureHandle picture = renderer.renderTargetTexture(target);
    AURA_CHECK(!renderer.destroyTexture(picture), "a target's texture is not destroyed on its own");
    AURA_CHECK(renderer.beginFrame() && renderer.beginRenderPass(target), "a pass draws into the target");
    AURA_CHECK(!renderer.destroyRenderTarget(target), "the target of the open pass is not destroyed");
    renderer.endRenderPass();
    renderer.endFrame();
    destroyed = rig.backend->destroyed;
    AURA_CHECK(renderer.destroyRenderTarget(target), "after it, it is");
    AURA_CHECK(rig.backend->destroyed == destroyed + 2, "with its texture");
    AURA_CHECK(!isValidHandle(renderer.renderTargetTexture(target)), "and both handles are stale");

    const BufferHandle buffer = renderer.createBuffer(16);
    const MaterialHandle material = renderer.createMaterial(Material{});
    AURA_CHECK(renderer.destroyBuffer(buffer) && !renderer.destroyBuffer(buffer), "buffers are destroyed once");
    AURA_CHECK(renderer.destroyMaterial(material) && !renderer.destroyMaterial(material), "materials too");
    std::array<std::byte, 4> out{};
    AURA_CHECK(!renderer.readBuffer(buffer, 0, out), "a destroyed buffer cannot be read");
}

void aLostDeviceStopsFramesWithoutThrowing()
{
    //! The frame loop never throws (IRenderer, "Errors"): a device lost while submitting ends the frames, as WebGPU's
    //! lost() does. https://docs.vulkan.org/spec/latest/chapters/devsandqueues.html#devsandqueues-lost-device
    Rig rig;
    IRenderer &renderer = *rig.renderer;
    AURA_CHECK(!renderer.deviceLost(), "a working device is not lost");
    rig.backend->submitThrows = true;
    bool threw = false;
    try
    {
        AURA_CHECK(renderer.beginFrame(), "a frame begins");
        renderer.endFrame();
    }
    catch (...)
    {
        threw = true;
    }
    AURA_CHECK(!threw, "a submit that fails does not throw out of endFrame()");
    AURA_CHECK(renderer.deviceLost(), "the renderer reports the device lost");
    AURA_CHECK(!renderer.beginFrame(), "and begins no frame after it");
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
    destroyedTexturesGoStale();
    destroyingFreesWhatEachResourceOwns();
    aLostDeviceStopsFramesWithoutThrowing();
#ifdef AURA_HAS_VULKAN
    vulkanAsksForWhatIndirectDrawsNeed();
#endif
    return aura3d::test::failureCount() == 0 ? 0 : 1;
}
