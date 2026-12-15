// The GPU backends' side of the IGpuBackend contract, on a real device. Opens windows, so it only runs against a
// disposable X server named by AURA_TEST_DISPLAY (Xvfb), like test_frame_conformance, and reports skipped without one.
//
// Vulkan runs under its validation layer with GPU-assisted validation, which also reads indirect arguments on the GPU;
// WebGPU validates everything itself. Any error either API reports fails the run: see gpu::apiErrors().
//   https://vulkan.lunarg.com/doc/sdk/latest/linux/khronos_validation_layer.html
//   https://vulkan.lunarg.com/doc/sdk/latest/linux/gpu_validation.html
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "aura/Core/Engine.h"
#include "aura/Renderer/Gpu/GpuTypes.h"
#include "aura/Renderer/RendererFactory.h"

#include "TestUtils.h"

using namespace aura3d;

namespace
{

constexpr int kSkipped = 77;
constexpr u32 kSize = 32;
//! Clip space as it is: the scene's square stands where its vertices say.
gfx::TransformUBO identity()
{
    return {glm::mat4{1.0f}, glm::mat4{1.0f}, glm::mat4{1.0f}};
}

//! A window that waits for the display refuses frames until it has shown the last one.
bool beginFrameWhenReady(IRenderer &renderer)
{
    const auto giveUp = std::chrono::steady_clock::now() + std::chrono::seconds{2};
    while (!renderer.beginFrame())
    {
        if (std::chrono::steady_clock::now() > giveUp)
            return false;
        renderer.getWindowManager()->waitEvents(10);
    }
    return true;
}

//! A square from -0.5 to 0.5 facing +z, counter-clockwise with y up.
gfx::Mesh3D square()
{
    gfx::Mesh3D mesh;
    for (const glm::vec2 corner : {glm::vec2{-0.5f, -0.5f}, {0.5f, -0.5f}, {0.5f, 0.5f}, {-0.5f, 0.5f}})
        mesh.vertices.push_back({{corner, 0.5f}, corner + 0.5f, glm::vec4{1.0f}, {0.0f, 0.0f, 1.0f}});
    mesh.indices = {0, 1, 2, 2, 3, 0};
    return mesh;
}

struct Pixels
{
    std::vector<u8> rgba = std::vector<u8>(usize{kSize} * kSize * 4);

    [[nodiscard]] const u8 *at(u32 x, u32 y) const
    {
        return rgba.data() + (usize{y} * kSize + x) * 4;
    }
    [[nodiscard]] bool dark(u32 x, u32 y) const
    {
        return at(x, y)[0] < 8 && at(x, y)[1] < 8 && at(x, y)[2] < 8;
    }
};

//! One frame drawing into @p target, cleared to black, read back after it.
template <typename Draw> Pixels drawInto(IRenderer &renderer, RenderTargetHandle target, Draw &&draw)
{
    Pixels pixels;
    renderer.setClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    if (!beginFrameWhenReady(renderer) || !renderer.beginRenderPass(target))
        return pixels;
    draw();
    renderer.endRenderPass();
    renderer.endFrame();
    (void)renderer.readPixels(target, pixels.rgba);
    return pixels;
}

void outOfMemoryIsAnInvalidHandle(IRenderer &renderer, const std::string &name)
{
    //! IGpuBackend: only open(), recreateSurface() and refreshWindow() throw. A terabyte is past either the device's
    //! largest buffer or its memory: https://docs.vulkan.org/spec/latest/chapters/limits.html#limits-maxBufferSize
    BufferHandle huge;
    bool threw = false;
    try
    {
        huge = renderer.createBuffer(usize{1} << 40U);
    }
    catch (...)
    {
        threw = true;
    }
    AURA_CHECK(!threw && !isValidHandle(huge), name + ": a buffer there is no memory for is an invalid handle");
}

void targetsResizeBetweenFrames(IRenderer &renderer, const std::string &name)
{
    //! The old images may still be used by frames in flight when the target is rebuilt.
    const RenderTargetHandle target = renderer.createRenderTarget({.width = kSize / 2, .height = kSize / 2});
    (void)drawInto(renderer, target,
                   []
                   {
                   });
    AURA_CHECK(renderer.resizeRenderTarget(target, kSize, kSize), name + ": a target resizes between frames");
    renderer.setClearColor(0.0f, 0.0f, 1.0f, 1.0f);
    Pixels pixels;
    if (beginFrameWhenReady(renderer) && renderer.beginRenderPass(target))
    {
        renderer.endRenderPass();
        renderer.endFrame();
        (void)renderer.readPixels(target, pixels.rgba);
    }
    AURA_CHECK(pixels.at(kSize - 1, kSize - 1)[2] > 250, name + ": and is drawn at its new size");
}

void indirectDrawsReadArgumentsWrittenBetweenFrames(IRenderer &renderer, const std::string &name)
{
    //! firstInstance of an indirect draw needs drawIndirectFirstInstance on Vulkan:
    //! https://docs.vulkan.org/spec/latest/chapters/drawing.html#VUID-VkDrawIndexedIndirectCommand-firstInstance-00554
    const MeshHandle mesh = renderer.createMesh(square());
    const std::array<InstanceTransform, 2> instances{
        InstanceTransform{.model = glm::translate(glm::mat4{1.0f}, glm::vec3{10.0f, 0.0f, 0.0f})}, InstanceTransform{}};
    const BufferHandle instanceBuffer = renderer.createBuffer(sizeof(instances), std::as_bytes(std::span{instances}));
    DrawIndexedIndirect arguments{.indexCount = 6, .instanceCount = 1};
    const BufferHandle argumentBuffer =
        renderer.createBuffer(sizeof(arguments), std::as_bytes(std::span{&arguments, 1}));
    const RenderTargetHandle target = renderer.createRenderTarget({.width = kSize, .height = kSize});
    const auto draw = [&]
    {
        renderer.setTransform(identity());
        renderer.drawMeshInstancedIndirect(mesh, {}, instanceBuffer, argumentBuffer);
    };

    const Pixels first = drawInto(renderer, target, draw);
    AURA_CHECK(first.dark(kSize / 2, kSize / 2), name + ": instance 0 stands off screen");

    //! Written between frames, so the next frame must read the new arguments and none still in flight the old.
    arguments.firstInstance = 1;
    AURA_CHECK(renderer.updateBuffer(argumentBuffer, 0, std::as_bytes(std::span{&arguments, 1})),
               name + ": arguments are written between frames");
    const Pixels second = drawInto(renderer, target, draw);
    AURA_CHECK(!second.dark(kSize / 2, kSize / 2), name + ": the next frame draws instance 1, by firstInstance");
}

void buffersRoundTrip(IRenderer &renderer, const std::string &name)
{
    std::array<u32, 16> values{};
    for (u32 i = 0; i < values.size(); ++i)
        values[i] = i * 3 + 1;
    const BufferHandle buffer = renderer.createBuffer(sizeof(values), std::as_bytes(std::span{values}));
    std::array<u32, 16> read{};
    AURA_CHECK(renderer.readBuffer(buffer, 0, std::as_writable_bytes(std::span{read})) && read == values,
               name + ": a buffer reads back what it was made with");

    const std::array<u32, 2> between{0xAAAAAAAAu, 0xBBBBBBBBu};
    AURA_CHECK(renderer.updateBuffer(buffer, 16, std::as_bytes(std::span{between})),
               name + ": it is written between frames");
    std::ranges::copy(between, values.begin() + 4);
    AURA_CHECK(renderer.readBuffer(buffer, 0, std::as_writable_bytes(std::span{read})) && read == values,
               name + ": and reads back the write at once");

    const std::array<u32, 1> during{0xCCCCCCCCu};
    if (beginFrameWhenReady(renderer))
    {
        AURA_CHECK(renderer.updateBuffer(buffer, 60, std::as_bytes(std::span{during})),
                   name + ": it is written inside a frame");
        renderer.endFrame();
    }
    values.back() = during.front();
    AURA_CHECK(renderer.readBuffer(buffer, 0, std::as_writable_bytes(std::span{read})) && read == values,
               name + ": and reads back that write after the frame");
}

void threadedRecordingKeepsOrder(IRenderer &renderer, const std::string &name)
{
    //! The run is configured to record every drawMeshes() on workers: batches before and after it in the same pass
    //! still land in order around it. https://docs.vulkan.org/spec/latest/chapters/drawing.html#drawing-primitive-order
    const MeshHandle mesh = renderer.createMesh(square());
    const RenderTargetHandle target = renderer.createRenderTarget({.width = kSize, .height = kSize});
    std::vector<IRenderer::DrawItem> items;
    for (const glm::vec2 at : {glm::vec2{-0.5f, -0.5f}, {0.5f, -0.5f}, {-0.5f, 0.5f}, {0.5f, 0.5f}})
        items.push_back({mesh, {}, glm::scale(glm::translate(glm::mat4{1.0f}, {at, 0.0f}), glm::vec3{0.5f})});
    const std::array<gfx::Quad, 1> under{{{{0, 0}, gfx::packSize({kSize, kSize}), gfx::packColor({1, 0, 0, 1})}}};
    const std::array<gfx::Quad, 1> over{{{{0, 0}, gfx::packSize({4, 4}), gfx::packColor({0, 1, 0, 1})}}};

    const Pixels pixels = drawInto(renderer, target,
                                   [&]
                                   {
                                       renderer.drawQuads(under, {});
                                       renderer.setTransform(identity());
                                       renderer.drawMeshes(items);
                                       renderer.drawQuads(over, {});
                                   });
    const u8 *centre = pixels.at(kSize / 4, kSize / 4);
    AURA_CHECK(pixels.at(kSize / 2, kSize / 2)[0] > 250,
               name + ": the batch drawn before the meshes shows between them");
    AURA_CHECK(centre[0] < 250 || centre[1] > 0, name + ": the meshes recorded on workers cover it");
    AURA_CHECK(pixels.at(1, 1)[1] > 250 && pixels.at(1, 1)[0] < 8, name + ": the batch drawn after them covers them");
}

void destroyedResourcesOutliveTheirFrames(IRenderer &renderer, const std::string &name)
{
    //! Destroyed while the frame that draws with them is still being recorded: freeing them at once would leave its
    //! command buffer naming freed objects, which validation reports at submit.
    //! https://docs.vulkan.org/spec/latest/chapters/cmdbuffers.html#commandbuffers-lifecycle
    const RenderTargetHandle target = renderer.createRenderTarget({.width = kSize, .height = kSize});
    const auto solid = [&](u8 r, u8 g, u8 b)
    {
        const std::array<u8, 16> texels{r, g, b, 255, r, g, b, 255, r, g, b, 255, r, g, b, 255};
        return renderer.createTextureFromPixels(texels.data(), 2, 2);
    };
    const std::array<gfx::Quad, 1> cover{{{{0, 0}, gfx::packSize({kSize, kSize}), 0xFFFFFFFFu}}};
    const TextureHandle red = solid(255, 0, 0);
    const MeshHandle mesh = renderer.createMesh(square());
    const BufferHandle buffer = renderer.createBuffer(64);

    const Pixels first = drawInto(renderer, target,
                                  [&]
                                  {
                                      renderer.drawQuads(cover, red);
                                      renderer.setTransform(identity());
                                      renderer.drawMesh(mesh, red);
                                      AURA_CHECK(renderer.destroyTexture(red) && renderer.destroyMesh(mesh) &&
                                                     renderer.destroyBuffer(buffer),
                                                 name + ": resources are destroyed in the frame that draws them");
                                  });
    //! The quad alone at the corner; the mesh, lit, over the centre.
    AURA_CHECK(first.at(1, 1)[0] > 250 && first.at(1, 1)[1] < 8 && first.at(kSize / 2, kSize / 2)[0] > 16 &&
                   first.at(kSize / 2, kSize / 2)[1] < 8,
               name + ": and that frame still shows them");

    //! Their slots come back once the frames that could read them are done; a stale handle samples white.
    for (int frame = 0; frame < 4; ++frame)
        (void)drawInto(renderer, target,
                       []
                       {
                       });
    const TextureHandle green = solid(0, 255, 0);
    const Pixels second = drawInto(renderer, target,
                                   [&]
                                   {
                                       renderer.drawQuads(cover, green);
                                   });
    AURA_CHECK(second.at(kSize / 2, kSize / 2)[1] > 250 && second.at(kSize / 2, kSize / 2)[0] < 8,
               name + ": a texture made afterwards draws its own texels");
    const Pixels stale = drawInto(renderer, target,
                                  [&]
                                  {
                                      renderer.drawQuads(cover, red);
                                  });
    AURA_CHECK(stale.at(kSize / 2, kSize / 2)[0] > 250 && stale.at(kSize / 2, kSize / 2)[1] > 250,
               name + ": the destroyed one's handle samples white, not the texture that took its slot");

    //! Many at once, over frames, so that the frees overlap the frames in flight.
    for (int round = 0; round < 24; ++round)
    {
        const TextureHandle texture = solid(static_cast<u8>(round * 10), 0, 0);
        const BufferHandle scratch = renderer.createBuffer(256);
        const RenderTargetHandle extra = renderer.createRenderTarget({.width = 8, .height = 8});
        (void)drawInto(renderer, target,
                       [&]
                       {
                           renderer.drawQuads(cover, texture);
                       });
        AURA_CHECK(renderer.destroyTexture(texture) && renderer.destroyBuffer(scratch) &&
                       renderer.destroyRenderTarget(extra),
                   name + ": round " + std::to_string(round) + " frees what it made");
    }
    AURA_CHECK(renderer.destroyTexture(green) && renderer.destroyRenderTarget(target),
               name + ": and the rest goes too");
}

//! @p workers > 1 records drawMeshes() on workers; 1 records every pass inline. Vulkan picks how a pass holds its
//! commands from that, so both ways are run.
void runBackend(RendererChoice backend, int workers)
{
    std::string api = RendererChoiceToString(backend);
    std::ranges::transform(api, api.begin(),
                           [](unsigned char c)
                           {
                               return static_cast<char>(std::tolower(c));
                           });
    AuraConfig config;
    config.set(setting::rendererApi, api)
        .set(setting::windowWidth, 64)
        .set(setting::windowHeight, 64)
        .set(setting::windowBackend, wma::WindowBackend::X11)
        .set(setting::vulkanGpu, std::string{"any"})
        .set(setting::vulkanValidation, true)
        .set(setting::rendererCpuThreads, workers)
        .set(setting::vulkanMinDrawsToThread, 1)
        .set(setting::vulkanMinDrawsPerChunk, 1)
        .set(setting::audioBackend, wma::AudioBackend::Null)
        .set(setting::loggingLevel, ink::LogLevel::ERROR);
    Engine engine(config);
    IRenderer &renderer = engine.renderer();
    const std::string name = std::string{RendererChoiceToString(backend)} + (workers > 1 ? "" : " (one thread)");
    if (renderer.getBackendType() != backend)
    {
        std::printf("[SKIP] %s: could not start on this display\n", name.c_str());
        return;
    }
    const u64 errors = gpu::apiErrors();
    outOfMemoryIsAnInvalidHandle(renderer, name);
    targetsResizeBetweenFrames(renderer, name);
    indirectDrawsReadArgumentsWrittenBetweenFrames(renderer, name);
    buffersRoundTrip(renderer, name);
    threadedRecordingKeepsOrder(renderer, name);
    destroyedResourcesOutliveTheirFrames(renderer, name);
    AURA_CHECK(gpu::apiErrors() == errors, name + ": the API reported no errors");
}

} // namespace

int main()
{
    const char *display = std::getenv("AURA_TEST_DISPLAY");
    if (!display || !wma::isBackendAvailable(wma::WindowBackend::X11))
    {
        std::puts("[SKIP] gpu backends: needs AURA_TEST_DISPLAY (a disposable X server) and the X11 backend");
        return kSkipped;
    }
    setenv("DISPLAY", display, 1);
    //! GPU-assisted validation reads indirect arguments as the GPU does.
    setenv("VK_KHRONOS_VALIDATION_GPUAV_ENABLE", "1", 0);

    bool ran = false;
    for (const RendererChoice backend : {RendererChoice::VULKAN, RendererChoice::WEBGPU})
        if (RendererFactory::isAvailable(backend))
        {
            ran = true;
            try
            {
                runBackend(backend, 4);
                if (backend == RendererChoice::VULKAN)
                    runBackend(backend, 1);
            }
            catch (const std::exception &error)
            {
                AURA_CHECK(false, std::string{RendererChoiceToString(backend)} + " threw: " + error.what());
            }
        }
    if (!ran)
    {
        std::puts("[SKIP] gpu backends: no GPU backend is built");
        return kSkipped;
    }
    return aura3d::test::failureCount() == 0 ? 0 : 1;
}
