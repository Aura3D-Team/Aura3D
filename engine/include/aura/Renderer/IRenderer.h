#ifndef IRENDERER_H
#define IRENDERER_H

#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <wma/wma.hpp>

#include "aura/Platform/PlatformCompat.h"

#include "aura/Core/AuraCore.h"
#include "aura/Core/AuraSettings/AuraSettings.h"
#include "aura/Core/Culling.h"
#include "aura/Core/HandleTable.h"
#include "aura/Core/Profiling/GpuTiming.h"
#include "aura/Core/Quad.h"
#include "aura/Renderer/Compute.h"
#include "aura/Renderer/Material.h"
#include "aura/Renderer/Pipeline.h"
#include "aura/Renderer/RenderHandles.h"
#include "aura/Renderer/RendererTypes.h"
#include "aura/Renderer/Texture.h"

namespace aura3d
{

class Camera;
class IGpuDebugSource;
class JobSystem;

//! What run() has already tried in this iteration, so each is tried once whether or not it worked.
enum class FrameTried : u8
{
    None = 0,
    Frame = 1u << 0u,  //!< The frame was started (or refused).
    Window = 1u << 1u, //!< The window's target was asked for (or the window was found unable to show it).
};
INK_ENUM_FLAGS(FrameTried) // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange)

/// What run() hands its callback each iteration: dt, time, index, the framebuffer size and whether it was resized.
using Frame = wma::Frame;

/**
 * @class IRenderer
 * @brief What an application draws with, whatever draws it: Vulkan, WebGPU or the software rasteriser.
 *
 * RendererFactory makes one, Engine owns it. Behind it there are two implementations: gpu::GpuRenderer, shared by both
 * GPU APIs, and cpu::CPURenderer. What they have in common, the frame's state machine and the mesh, material and light
 * registries, is here; what one of them may lack is announced by caps() and does nothing, logged, when called anyway.
 *
 * A resource is named by a handle, valid until its destroy call or cleanup(); an invalid one stands for "failed" when
 * returned, and for the default (the window, a white texture, the default Material) when passed. A handle kept after
 * its resource was destroyed names nothing, even once another resource has taken its place (Handle::generation()).
 *
 * **Errors.** Only initialize() throws, and only when this machine cannot run the backend at all, so that Engine can
 * try the next one. Past it nothing here throws for a reason an app or the machine can cause:
 *  - a create call that fails (bad arguments, no memory, a shader the driver rejects) returns an invalid handle and
 *    logs why;
 *  - a call that does something returns false, or does nothing, and logs, when it cannot: a wrong handle, the wrong
 *    point in the frame, a feature caps() does not list;
 *  - a lost window surface is rebuilt by a later frame, and a lost device ends the frames: see deviceLost().
 *
 * Everything here belongs to the thread that runs the loop.
 */
class IRenderer
{
  public:
    explicit IRenderer(const wma::WindowDetails &windowDetails) : _windowDetails(windowDetails)
    {
    }
    virtual ~IRenderer() = default;

    IRenderer(const IRenderer &) = delete;
    IRenderer &operator=(const IRenderer &) = delete;

    /// @name Lifetime and window
    /// @{

    /// Opens the window and the graphics API. @p jobs is the engine's worker pool, which outlives every renderer.
    /// @throws AuraException when this machine cannot run the backend, so that the engine can try another.
    virtual void initialize(AuraSettings *settings, const JobSystem *jobs) = 0;
    /// Releases everything, the window included. Every handle is invalid afterwards.
    virtual void cleanup() = 0;
    /// Fits the window's images to its current size. A frame does this by itself after a resize. Between frames only;
    /// never throws: images that cannot be rebuilt mark the surface lost, and the next frame makes a new one.
    virtual void handleWindowChanges() = 0;

    [[nodiscard]] virtual RendererChoice getBackendType() const = 0;
    /// What this backend can do beyond the common API.
    [[nodiscard]] virtual RendererCaps caps() const noexcept;

    virtual wma::IWindowManager *getWindowManager();
    /// What initialize() was given; null before it. Nothing in the renderer reads settings from anywhere else.
    [[nodiscard]] const AuraSettings *settings() const noexcept
    {
        return _settings;
    }
    /// The window as it was asked for; renderTargetSize() is what it became, in pixels.
    [[nodiscard]] const wma::WindowDetails &getWindowDetails() const
    {
        return _windowDetails;
    }
    using WindowFactory = std::function<std::unique_ptr<wma::IWindowManager>(
        wma::WindowBackend, const wma::WindowDetails &, wma::GraphicsAPI)>;
    /// Makes the window instead of wma. Set before initialize(); kept when the engine switches backends.
    void setWindowFactory(WindowFactory factory)
    {
        _windowFactory = std::move(factory);
    }
    /// @}

    /// @name The frame
    /// @{

    /**
     * @brief Drives the render loop: polls window events and calls @p onFrame
     *        every iteration, blocking until the window closes.
     *
     * @p onFrame advances state and draws: beginRenderPass()/draw
     * calls/endRenderPass(). Its frame begins at the first call that records
     * (a render pass, updateMesh(), updateBuffer(),
     * dispatch()), the window's target is acquired at the window's pass, and
     * run() submits the frame after the callback returns, presenting it only
     * if the window's pass was opened. beginFrame()/endFrame() are not yours
     * to call.
     *
     * An iteration that opens no window pass presents nothing: the window
     * keeps its last frame, and the loop sleeps until the next event (at most
     * 100 ms) rather than spin; offscreen work recorded in it still runs.
     * That makes an idle window free. Draw while needsFrame() holds, as well
     * as when your own state changed, or a window that was resized or exposed
     * keeps a stale picture. Drawing is the callback's choice, not run()'s: an
     * app that animates simply opens a pass every time.
     *
     * The renderer applies a resize when the frame begins; @p onFrame sees it as Frame::resized.
     *
     * @code
     * renderer.run([&](const Frame &frame) {
     *     if (frame.resized)
     *         camera.setAspect(frame.aspect());
     *     ui.update(frame.dt);
     *     if (!ui.needsDraw() || !renderer.beginRenderPass())
     *         return;
     *     ui.draw();
     *     renderer.endRenderPass();
     * });
     * @endcode
     * @param[in] onFrame Called once per iteration.
     */
    void run(move_only_function<void(const Frame &)> onFrame);

    /// run() for a callback that needs no Frame.
    void run(move_only_function<void()> onFrame);

    /**
     * @brief Acquires the window's image and begins a frame, in a loop of your own.
     *
     * Call it only when you drive the loop yourself through getWindowManager()
     * instead of run(), immediately before that frame's first beginRenderPass().
     * run() does not need it: there the frame begins by itself at the first
     * beginRenderPass().
     *
     * The frame begins only when the window can show it; see frameBegun(). A
     * frame still open from a beginFrame() without its endFrame() is presented
     * first.
     * @return frameBegun(): whether there is a frame to draw into and present.
     *         When false no frame is open, so endFrame() may be skipped.
     */
    bool beginFrame();

    /**
     * @brief Whether the current frame has a target that reaches the screen.
     *
     * True from the beginFrame() that acquired the window's target (inside
     * run(), the first beginRenderPass() of the iteration) until the
     * endFrame() that presents it. False outside a frame, and for a frame that
     * could not begin: the window is minimized or occluded (wma::WindowFlags),
     * still waiting for the last frame to be shown (wma::IWindowManager::readyToPresent()),
     * its surface is not available (an Android or iOS app in the background),
     * or the backend could not
     * acquire a target (an out-of-date swapchain or a lost surface). The same on every backend.
     *
     * In a frame that did not begin, draws go nowhere, endFrame() presents
     * nothing and needsFrame() holds, so a loop that draws only on change
     * draws again once the window can show it. beginRenderPass() returns it.
     *
     * Inside run() a frame can record without reaching the screen: offscreen
     * passes, updateMesh(), updateBuffer() and dispatch() run in a frame whose
     * window pass was never opened. That frame is submitted, not presented, and
     * the window keeps its last picture.
     */
    [[nodiscard]] bool frameBegun() const noexcept;

    /**
     * @brief Whether the window needs a frame even though nothing drawn changed.
     *
     * True while what the window shows is not the last frame presented: before
     * the first present, after a resize (from the event until a frame at the
     * new size presents), after the platform dropped the window's pixels (an
     * expose: restored from minimized, or uncovered without a compositor),
     * after a rebuilt or out-of-date swapchain, a lost surface or a present
     * that failed. False again once a frame reaches the
     * screen. The same on every backend, so a loop that draws only on change
     * must draw while this holds.
     */
    [[nodiscard]] bool needsFrame() const noexcept;

    /**
     * @brief Submits the frame and presents it to the window.
     *
     * run() calls this itself, after your callback, for a frame it began. Call
     * it directly only in a hand-rolled loop, after the frame's last
     * endRenderPass(). Presents nothing for a frame that did not begin, and
     * only submits one whose window pass was never opened.
     */
    void endFrame();

    /// @}

    /// @name Passes and render targets (targets: RendererCaps::RenderTargets)
    /// @{

    /**
     * @brief Opens a render pass: clears the target and readies it for draw
     *        calls. Pair with endRenderPass() around every
     *        draw()/drawIndexed()/drawBatch() call.
     *
     * Always called by hand: neither run() nor beginFrame() has an opinion on
     * how many passes a frame has. Inside run(), the window's pass is what
     * acquires the window's target, so an iteration that opens none presents
     * nothing.
     *
     * @return Whether there is a frame to draw into, i.e. frameBegun(). False
     *         for a minimized window or one with no surface; the pass is then
     *         not opened, so skip the draws.
     */
    bool beginRenderPass();
    /**
     * @brief The same into @p target, from createRenderTarget(); an invalid handle is the window's pass.
     *
     * Needs no window: inside run() it also records while the window is minimized.
     * @return Whether the pass opened.
     */
    bool beginRenderPass(RenderTargetHandle target);

    /// Closes the pass beginRenderPass() opened.
    virtual void endRenderPass() = 0;

    /// What the passes after this call clear their colour to.
    virtual void setClearColor(f32 r, f32 g, f32 b, f32 a = 1.0f);
    /// Size in pixels of what is being drawn into, a target inside its pass and the window otherwise: what
    /// screen-space batches and line widths are measured in.
    [[nodiscard]] virtual glm::uvec2 renderTargetSize() const noexcept;

    /**
     * @brief An offscreen target: draws between beginRenderPass(target) and endRenderPass() land in it,
     *        and renderTargetTexture() samples the result in any later pass.
     *
     * Single-sampled whatever the window's MSAA, cleared to the clear colour at the start of every pass.
     * Screen batches use the target's size while it is bound.
     *
     * @code
     * const RenderTargetHandle mirror = renderer.createRenderTarget({.width = 512, .height = 512});
     * renderer.beginRenderPass(mirror);
     * drawScene(renderer);
     * renderer.endRenderPass();
     * renderer.beginRenderPass();
     * renderer.drawMesh(mirrorQuad, renderer.renderTargetTexture(mirror));
     * renderer.endRenderPass();
     * @endcode
     */
    virtual RenderTargetHandle createRenderTarget(const RenderTargetDesc &desc);
    [[nodiscard]] virtual TextureHandle renderTargetTexture(RenderTargetHandle target) const;
    /// New storage at @p width x @p height, its contents undefined; the handle and its texture handle stay valid,
    /// so a window-sized target follows the window. Between frames only, since the GPU may still use the old.
    virtual bool resizeRenderTarget(RenderTargetHandle target, u32 width, u32 height);

    /// The target's pixels as RGBA8 rows, top row first, as stored: an sRGB target reads back encoded,
    /// half floats clamp to [0, 1]. Waits for the GPU to go idle, so it is for tests and captures, not
    /// every frame. False when @p target is unknown or @p rgba is not width * height * 4 bytes.
    virtual bool readPixels(RenderTargetHandle target, std::span<u8> rgba);

    /// @p target's size in pixels; zero for an unknown handle.
    [[nodiscard]] virtual glm::uvec2 targetSize(RenderTargetHandle target) const;
    /// @}

    /// @name Textures
    /// @{

    /**
     * @brief A texture of any format, mip chain and sampler: what every other create function here ends in.
     *
     * @p pixels holds width * height * bytesPerTexel(format) bytes, rows tightly packed, top row first. Without them
     * the texture starts transparent black, for updateTextureRegion() to fill.
     *
     * @code
     * const TextureHandle albedo = renderer.createTexture(
     *     {.width = w, .height = h, .format = TextureFormat::Rgba8Srgb, .sampler = {.maxAnisotropy = 8}},
     *     std::as_bytes(std::span(pixels)));
     * @endcode
     */
    virtual TextureHandle createTexture(const TextureDesc &desc, std::span<const std::byte> pixels = {}) = 0;

    /**
     * @brief Overwrites a rectangle of a texture in place.
     *
     * Only the rectangle travels to the GPU, so adding one glyph to a 2048x2048 atlas costs a few hundred bytes.
     *
     * @param pixels Tightly packed texels in the texture's own format: four bytes each, or one for Coverage8.
     *
     * A mipmapped, half-float or render-target texture is rejected, and so is a rectangle reaching outside the
     * texture: logged, and nothing is written.
     */
    virtual void updateTextureRegion(TextureHandle handle, u32 x, u32 y, u32 width, u32 height, const u8 *pixels) = 0;

    /// RGBA8 pixels sampled as stored, one level.
    TextureHandle createTextureFromPixels(const u8 *rgbaPixels, u32 width, u32 height);
    /// The same, transparent black until updateTextureRegion() fills it: for contents that change.
    TextureHandle createDynamicTexture(u32 width, u32 height);
    /// One linear byte per texel, initially zero, sampled as (1, 1, 1, coverage).
    TextureHandle createCoverageTexture(u32 width, u32 height);
    TextureHandle createSolidColorTexture(u8 r, u8 g, u8 b, u8 a = 255);
    /// The magenta and black "missing texture" pattern.
    TextureHandle createCheckerboardTexture(u32 size = 64);
    /// A PNG, JPEG, TGA, BMP... from disk, sampled as stored, one level. Never fails: a missing or corrupt file logs a
    /// warning and gives the checkerboard, so a broken asset is obvious on screen rather than fatal.
    TextureHandle createTextureFromFile(const std::string &path);
    /// The same with @p desc's format, mipmaps and sampler; the size comes from the file. An image decodes to 8 bits a
    /// channel, so @p desc must name an Rgba8 format.
    TextureHandle createTextureFromFile(const std::string &path, TextureDesc desc);
    /// @}

    /// @name Meshes, materials and lights
    /// @{

    /// @p mesh as a vertex and an index buffer of the backend's; invalid for an empty one. The rvalue overload moves
    /// the arrays instead of copying them, which for a loaded model is megabytes.
    MeshHandle createMesh(const gfx::Mesh3D &mesh);
    MeshHandle createMesh(gfx::Mesh3D &&mesh);

    /**
     * @brief Replaces @p mesh's vertices, as many as it was created with; its indices stay. For skinned or
     *        otherwise deforming geometry, every frame if need be.
     *
     * A copy recorded into the frame on the GPU backends, so call it between beginFrame() and the pass that
     * draws the mesh, with no pass open. The bounds culling uses follow.
     *
     * @return false for an unknown mesh, a different vertex count, or outside that window.
     */
    bool updateMesh(MeshHandle mesh, std::span<const gfx::Vertex3D> vertices);

    /// The box around @p mesh's vertices in its own space; empty for an unknown handle. With
    /// transformed() it places the mesh in the world, for culling or collision of your own.
    [[nodiscard]] Aabb meshBounds(MeshHandle mesh) const;

    /// The index count to put in a DrawIndexedIndirect for @p mesh; 0 for an unknown mesh.
    [[nodiscard]] u32 meshIndexCount(MeshHandle mesh) const;

    /// After initialize(), like every create call; the GPU backends return an invalid handle before it.
    virtual MaterialHandle createMaterial(const Material &material);

    /// Every light the built-in shaders use, replacing the last set; the first kMaxLights count. Until called, one
    /// default Light and a 0.15 ambient. A backend without RendererCaps::Pbr uses only directional and ambient ones.
    virtual void setLights(std::span<const gfx::Light> lights);

    [[nodiscard]] std::span<const gfx::Light> lights() const noexcept;
    /// @}

    /// @name Destroying resources
    /// Each call frees its resource and makes the handle stale at once: from then on the handle names nothing, as an
    /// invalid one does, even after another resource takes its place. The memory goes when the GPU has finished the
    /// frames that may still use it, so a resource drawn earlier in this frame can be destroyed right away. Every call
    /// returns false, and does nothing, when the handle names nothing of its kind.
    /// @code
    /// renderer.destroyMesh(level.terrain);  // its vertex and index buffers go with it
    /// renderer.destroyTexture(level.atlas);
    /// level = {};
    /// @endcode
    /// @{
    /// Its vertex and index buffers too.
    bool destroyMesh(MeshHandle mesh);
    /// Draws that name it afterwards use the default Material.
    virtual bool destroyMaterial(MaterialHandle material);
    /// Draws that sample it afterwards sample white. Not a render target's texture: destroyRenderTarget() frees both.
    virtual bool destroyTexture(TextureHandle texture) = 0;
    /// With its texture (renderTargetTexture()).
    virtual bool destroyRenderTarget(RenderTargetHandle target);
    virtual bool destroyBuffer(BufferHandle buffer);
    virtual bool destroyPipeline(PipelineHandle pipeline);
    virtual bool destroyCompute(ComputeHandle kernel);
    /// Buffers made with createVertexBuffer() and createIndexBuffer(); a mesh's go with destroyMesh().
    virtual bool destroyVertexBuffer(VertexBufferHandle buffer) = 0;
    virtual bool destroyIndexBuffer(IndexBufferHandle buffer) = 0;
    /// @}

    /// @name Drawing
    /// @{

    /// The view and projection every later draw uses, until the next setCamera() or setTransform().
    void setCamera(const Camera &camera);

    /// @p mesh with @p material at @p model; culled like drawMeshes(). An invalid @p material draws with the default
    /// Material.
    void drawMesh(MeshHandle mesh, MaterialHandle material, const glm::mat4 &model);

    /// One drawable of drawMeshes().
    struct DrawItem
    {
        MeshHandle mesh;
        MaterialHandle material; //!< Invalid: the default Material.
        glm::mat4 model{1.0f};
    };

    /**
     * @brief Draws many meshes, in the order given: the call for a scene.
     *
     * What it draws is what drawMesh() in a loop would. Seeing the whole list lets the GPU backends do it faster:
     * neighbours that differ only in where they stand become one instanced draw, so sort by mesh and material where
     * order does not matter, and Vulkan records a long list on several threads.
     *
     * Items whose bounds lie wholly outside the camera are skipped. The last item's material is the current one after.
     */
    virtual void drawMeshes(std::span<const DrawItem> items);
    /// @p mesh once per entry of @p models, culled like drawMeshes(): one instanced draw with
    /// RendererCaps::Instancing, a loop without.
    virtual void drawMeshInstanced(MeshHandle mesh, MaterialHandle material, std::span<const glm::mat4> models);

    /// One draw call of unlit straight-alpha triangles, in submission order with meshes,
    /// depth-tested less-or-equal without depth writes: draw opaque meshes first and UI last.
    /// An invalid texture samples white; both arrays may be reused on return.
    virtual void drawBatch(std::span<const gfx::BatchVertex> vertices, std::span<const u32> indices,
                           TextureHandle texture, gfx::BatchSpace space = gfx::BatchSpace::Screen) = 0;

    /// drawBatch() for rectangles, one instance each: same pipeline state, ordering and texture rules.
    /// Backends without an instanced path expand the quads into a drawBatch().
    virtual void drawQuads(std::span<const gfx::Quad> quads, TextureHandle texture,
                           gfx::BatchSpace space = gfx::BatchSpace::Screen);

    /// Room for @p count quads, written in place and then passed to drawQuads(), which then skips its copy. Draw it
    /// before the next allocateQuads(); write it front to back and never read it: it may be write-combined GPU memory.
    /// https://docs.vulkan.org/spec/latest/chapters/memory.html#memory-device-hostaccess
    [[nodiscard]] virtual std::span<gfx::Quad> allocateQuads(usize count);

    /// @}

    /// @name Drawing from bound state
    /// What setTransform() and bind*() leave is what the next draw() or drawIndexed() uses, unculled.
    /// @{
    virtual void setTransform(const gfx::TransformUBO &ubo);
    virtual VertexBufferHandle createVertexBuffer(std::vector<gfx::Vertex3D> &&vertices) = 0;
    virtual IndexBufferHandle createIndexBuffer(std::vector<u16> &&indices) = 0;
    virtual IndexBufferHandle createIndexBuffer(std::vector<u32> &&indices) = 0;
    void bindVertexBuffer(VertexBufferHandle handle);
    void bindIndexBuffer(IndexBufferHandle handle);
    void bindTexture(TextureHandle handle);
    /// Makes @p handle the current material and its albedo the current texture. Invalid selects the default Material,
    /// and a material without an albedo samples white, so what was bound before never shows through.
    void bindMaterial(MaterialHandle handle);
    virtual void drawIndexed(u32 indexCount, u32 instanceCount = 1) = 0;
    virtual void draw(u32 vertexCount, u32 instanceCount = 1) = 0;
    /// A whole mesh with the current state; a valid @p texture is bound first.
    void drawMesh(MeshHandle mesh, TextureHandle texture = {});
    /// @}

    /// @name Your own shaders (RendererCaps::CustomPipelines)
    /// @{
    /// Builds a pipeline from @p desc's shaders, for the window and for every render target: an invalid handle,
    /// logged, when the backend takes none or a shader is rejected.
    virtual PipelineHandle createPipeline(const PipelineDesc &desc);
    /// How much a pipeline may read here; all zero without RendererCaps::CustomPipelines.
    [[nodiscard]] virtual PipelineLimits pipelineLimits() const noexcept;
    /// Draws with @p draw's pipeline into the open pass. The state bound above is left as it was.
    virtual void drawPipeline(const PipelineDraw &draw);
    /// @}

    /// @name Buffers, compute and indirect drawing (RendererCaps::Compute)
    /// @{
    /// Memory that kernels write and draws read: a pipeline's uniform buffers (BufferN, up to 16 KiB), storage,
    /// instances and draw arguments at once. The rest past @p initial is zero.
    virtual BufferHandle createBuffer(usize bytes, std::span<const std::byte> initial = {});
    /// Overwrites @p bytes at @p offset, both multiples of 4: a copy recorded into the frame between passes, like
    /// updateMesh(), or an immediate write outside a frame.
    virtual bool updateBuffer(BufferHandle buffer, usize offset, std::span<const std::byte> bytes);
    /// What frames already ended wrote. Waits for the GPU, so it is for tests and tools.
    virtual bool readBuffer(BufferHandle buffer, usize offset, std::span<std::byte> out);
    virtual ComputeHandle createCompute(const ComputeDesc &desc);
    /// @p groups workgroups of @p kernel over @p buffers, with no pass open; what it writes is visible to the draws,
    /// dispatches and copies after it.
    virtual void dispatch(ComputeHandle kernel, std::span<const BufferHandle> buffers, glm::uvec3 groups,
                          std::span<const std::byte> constants = {});
    /// drawMeshInstanced() with its instances (InstanceTransform) and its DrawIndexedIndirect read from buffers a
    /// kernel may have filled, so the GPU decides how many; inside a pass, with no culling of its own. The software
    /// backend draws the whole mesh per instance whatever the arguments' index range.
    virtual void drawMeshInstancedIndirect(MeshHandle mesh, MaterialHandle material, BufferHandle instances,
                                           BufferHandle arguments, usize argumentOffset = 0);
    /// @}

    /// @name Development
    /// @{

    /**
     * @brief Rebuilds the engine's own pipelines from the shaders in @p directory, laid out as an app's staged
     *        resources/shaders: the composed .wgsl files and the .spv beside each.
     *
     * Between frames only. A shader that fails leaves the running ones in place and is logged. run() calls this by
     * itself when renderer.shader_hot_reload is on and a file under paths.shaders changes.
     * @return false when anything failed, and where there are no shaders (software).
     */
    virtual bool reloadShaders(const std::filesystem::path &directory);

    /// GPU time of the last frame the GPU finished. Measured in AURA_PROFILE_FRAME builds once setGpuTimingEnabled()
    /// or `renderer.gpu_timing` turns it on; otherwise, and in software, it says it is unavailable.
    /// The GPU is gone for good (a driver reset, a GPU removed, a crash on it): no frame begins any more, and nothing
    /// in the frame loop throws because of it. A new Engine, or a switch to another backend, is the way back.
    /// https://docs.vulkan.org/spec/latest/chapters/devsandqueues.html#devsandqueues-lost-device
    [[nodiscard]] virtual bool deviceLost() const noexcept;
    [[nodiscard]] virtual GpuTimingStats gpuTiming() const noexcept;
    /// Off by default: reading a frame's queries back costs about a microsecond of CPU.
    void setGpuTimingEnabled(bool enabled) noexcept;
    [[nodiscard]] bool gpuTimingEnabled() const noexcept;

    /// GPU allocation counters for aura3d::DebugMode's report: Vulkan's, in AURA_ENABLE_DEBUG_MODE builds, and null
    /// everywhere else.
    [[nodiscard]] virtual const IGpuDebugSource *gpuDebugSource() const noexcept
    {
        return nullptr;
    }
    /// @}

  protected:
    //! The window can show a frame now: it has a surface, is neither minimized nor occluded, and is not still waiting
    //! for the last frame to be shown (wma::IWindowManager::readyToPresent()). Asked of the window each time.
    [[nodiscard]] bool windowShowable() const;

    /**
     * @brief Begins the frame a call is about to record into, inside run().
     *
     * A no-op outside run() (the caller begins it) and once the iteration's frame has been tried. The calls that
     * record into a frame -- the render passes, updateMesh(), and a backend's updateBuffer() and dispatch() -- start
     * with it. It acquires nothing from the window: the window's pass does that.
     */
    void ensureFrame();

    //! True once for each burst of window resizes since the last call. The renderer's own view: the app and
    //! the UI keep theirs (wma::ResizeWatch), so taking a resize here hides it from neither.
    [[nodiscard]] bool consumeResize() noexcept;

    //! What the open frame can draw into. _acquireFrame() answers with one of the first three.
    enum class FrameReach : u8
    {
        None,        //!< No frame is open.
        Offscreen,   //!< It records, but the window cannot show it (minimized, occluded, not ready).
        WindowReady, //!< The window can show it; the window's target is acquired at its first pass.
        Window,      //!< The window's target is acquired: frameBegun().
    };

    /// Clip transform the batch pipeline applies for @p space on this backend.
    [[nodiscard]] glm::mat4 batchTransform(gfx::BatchSpace space) const;

    /// A backend that cannot run on this machine (X11 without libX11, ...) is replaced by one that can.
    [[nodiscard]] std::unique_ptr<wma::IWindowManager>
    makeWindow(wma::WindowBackend backend, const wma::WindowDetails &details, wma::GraphicsAPI api);

    //! The vertex and index buffer a MeshHandle stands for.
    struct MeshRecord
    {
        VertexBufferHandle vertexBuffer;
        IndexBufferHandle indexBuffer;
        u32 indexCount = 0;
        u32 vertexCount = 0;
        Aabb bounds; //! In the mesh's own space, for culling.
    };

    //! The camera's view volume from the last setTransform().
    [[nodiscard]] Frustum viewFrustum() const noexcept;
    //! @p mesh at @p model lies wholly outside @p frustum, so drawing it would draw nothing.
    [[nodiscard]] static bool culled(const MeshRecord &mesh, const glm::mat4 &model, const Frustum &frustum) noexcept;

    //! The mesh @p handle names, or nullptr when it names none (any more).
    const MeshRecord *getMesh(MeshHandle handle) const;

    //! The material @p handle names, or nullptr when it names none (any more).
    const Material *getMaterial(MaterialHandle handle) const;

    //! When a slot freed now may be reused: 0 for at once. A GPU backend's slots wait for the frames in flight, as
    //! the GPU indexes materials and textures by slot. See HandleTable::remove().
    [[nodiscard]] virtual u64 _reuseTime() const noexcept;

    //! Drops every mesh and material, and what is bound. Backends call this from cleanup(), as the buffers die with
    //! their own pools.
    void clearSharedResources();

    wma::WindowDetails _windowDetails; //! Copy of current platform dimension attributes
    //! From initialize(); see settings().
    const AuraSettings *_settings = nullptr;
    //! Declared before anything a backend builds on it, and reset by each backend's cleanup().
    std::unique_ptr<wma::IWindowManager> _windowManagerApi;
    //! Backends create their queries lazily, on the first frame that sees this set.
    bool _gpuTimingEnabled = false;

    HandleTable<MeshHandle, MeshRecord> _meshes;
    std::vector<DrawItem> _instanceItems; //! drawMeshInstanced()'s scratch, kept so a frame does not allocate
    std::vector<gfx::BatchVertex> _quadVertices; //! drawQuads()' fallback scratch, likewise
    std::vector<u32> _quadIndices;
    std::vector<gfx::Quad> _quadScratch; //! allocateQuads()' storage where the backend has none of its own
    HandleTable<MaterialHandle, Material> _materials;
    std::vector<gfx::Light> _lights{gfx::Light{}, gfx::Light{.type = gfx::LightType::Ambient, .intensity = 0.15f}};
    //! The directional and punctual lights packed for a shader.
    [[nodiscard]] gfx::LightingUBO lighting() const noexcept;
    //! @p material's factors and map flags; Vulkan fills in the texture references itself.
    [[nodiscard]] static gfx::MaterialUniforms materialUniforms(const Material &material) noexcept;
    Material _currentMaterial{};      //! Material bound by the last bindMaterial()
    MaterialHandle _currentMaterialHandle; //! Its handle; invalid until a material is bound
    VertexBufferHandle _currentVertexBuffer;
    IndexBufferHandle _currentIndexBuffer;
    TextureHandle _currentTexture;
    f32 _clearR = 0.05f, _clearG = 0.05f, _clearB = 0.05f, _clearA = 1.0f;
    gfx::TransformUBO _currentTransform{}; //! From the last setTransform()

  private:
    /// @name The backend's half of the frame
    /// Each backend overrides these; only IRenderer calls them, from the frame functions above.
    /// @{
    /**
     * @brief Readies the backend to record a frame, without taking anything from the window.
     *
     * Called only while the platform lets the app render (the window has a surface). When windowShowable(), apply a
     * pending resize (consumeResize()) and any surface change here, before anything is recorded; otherwise leave the
     * window's state alone, as the frame records offscreen work only.
     * @return What the frame can reach: None leaves no frame open, Offscreen records without the window (also the
     *         answer when a window that windowShowable() allowed could not be readied), WindowReady may draw it.
     */
    virtual FrameReach _acquireFrame() = 0;

    /**
     * @brief Acquires the window's target (swapchain image, drawable) for the frame _acquireFrame() began.
     *
     * Called once, at the frame's first window pass, so a frame that never opens one takes no image it would then
     * have to present. The default is for a backend whose window needs nothing acquired.
     * @return Whether the window can be drawn this frame; false leaves frameBegun() false.
     */
    virtual bool _acquireWindowTarget();

    /**
     * @brief Submits the frame _acquireFrame() began.
     *
     * Presents only when the window's target was acquired (frameBegun() is still true during the call); otherwise
     * submits the recorded work and leaves the window as it is.
     * @return Whether a presented frame reached the screen; false keeps needsFrame() true. Ignored for a frame that
     *         presented nothing.
     */
    virtual bool _presentFrame() = 0;

    //! Opens the window's pass, only in a frame that began.
    virtual void _openRenderPass() = 0;
    //! The same into a valid @p target, from createRenderTarget(); the base has none. Whether the pass opened.
    virtual bool _openRenderPass(RenderTargetHandle target);

    //! Overwrites @p handle's vertices from the start; updateMesh() has checked the count fits.
    virtual bool _updateVertexBuffer(VertexBufferHandle handle, std::span<const gfx::Vertex3D> vertices);
    /// @}

    //! A resize consumeResize() has yet to take.
    [[nodiscard]] bool _resizePending() const noexcept;

    wma::ResizeWatch _resizeWatch;
    wma::ExposeWatch _exposeWatch;
    //! Starts a frame: _acquireFrame(), only while the platform lets the app render.
    void _startFrame();
    //! Acquires the open frame's window target, once per frame; frameBegun() is the result.
    bool _acquireWindow();
    //! Inside run(): begins the frame for the window's pass and acquires its target, once per iteration.
    void _ensureWindowFrame();

    //! The window shows the last frame presented: false until the first present, after a resize or anything else that
    //! drops what it shows, and after a present that failed. needsFrame() holds until a frame reaches the screen.
    bool _targetValid = false;
    FrameReach _reach = FrameReach::None;
    //! Inside run(): the frame begins at the first call that records instead of before the callback, and _tried
    //! records what has been attempted this iteration, whether or not it worked.
    bool _lazyFrames = false;
    FrameTried _tried = FrameTried::None;
    WindowFactory _windowFactory;
};

} // namespace aura3d

#endif // IRENDERER_H
