#ifndef AURA_GPU_BACKEND_H
#define AURA_GPU_BACKEND_H

#pragma once

#include <array>
#include <span>

#include <glm/glm.hpp>
#include <wma/wma.hpp>

#include "aura/Core/Profiling/GpuTiming.h"
#include "aura/Renderer/Compute.h"
#include "aura/Renderer/Gpu/FrameArena.h"
#include "aura/Renderer/Gpu/GpuTypes.h"
#include "aura/Renderer/Pipeline.h"
#include "aura/Renderer/RendererTypes.h"
#include "aura/Renderer/Texture.h"

namespace aura3d
{

class AuraSettings;
class IGpuDebugSource;
class JobSystem;

namespace gpu
{

/**
 * @class IGpuBackend
 * @brief One graphics API under GpuRenderer: the objects, the frame and the draws, and nothing that is the same on two.
 *
 * GpuRenderer checks every argument, substitutes the defaults and decides what is drawn; a backend only translates. Its
 * part of the contract:
 *
 *   - **Handles.** GpuRenderer issues them and gives each create call the handle to make its object at; a backend
 *     stores it there (HandleTable::put()), so a handle means the same object on both sides. A failed create, logged,
 *     makes none. destroy() comes only for a handle that names an object, and the backend frees it once the GPU has
 *     finished every frame submitted so far and the one being recorded. A destroyed handle's slot comes back in a
 *     create call only after limits().framesInFlight more frames have begun, so a slot the GPU indexes (a texture's,
 *     a material's) is never rewritten under a frame still drawing with it.
 *   - **Order.** A frame is beginFrame(), passes and work between them, submit(), and present() when acquireWindow()
 *     succeeded. Draws come inside a pass; copy*() and dispatch() in a frame but outside a pass; the rest outside a
 *     frame or between passes, taking effect before everything the frame has yet to submit.
 *   - **Conventions.** y-up clip space with depth in [0, 1], counter-clockwise front faces, textures with their first
 *     row on top, 32-bit depth buffers.
 *   - **Errors.** open(), recreateSurface() and refreshWindow() throw AuraException; nothing else does for a reason an
 *     app can cause.
 */
class IGpuBackend
{
  public:
    IGpuBackend() = default;
    virtual ~IGpuBackend() = default;
    IGpuBackend(const IGpuBackend &) = delete;
    IGpuBackend &operator=(const IGpuBackend &) = delete;

    /// @name Lifetime
    /// @{
    [[nodiscard]] virtual RendererChoice choice() const noexcept = 0;
    /// What the window must be created for.
    [[nodiscard]] virtual wma::GraphicsAPI windowApi(wma::WindowBackend window) const noexcept = 0;
    /// Opens the device for @p window, which outlives the backend's use of it, and builds the engine's own pipelines.
    virtual void open(wma::IWindowManager &window, AuraSettings &settings, const JobSystem *jobs) = 0;
    /// Waits for the GPU and releases everything; also halfway through open() or a frame. open() may follow.
    virtual void close() noexcept = 0;
    [[nodiscard]] virtual const GpuLimits &limits() const noexcept = 0;
    /// The device is gone for good: no frame can begin.
    [[nodiscard]] virtual bool lost() const noexcept
    {
        return false;
    }
    /// @}

    /// @name The window
    /// @{
    /// Its drawable size in pixels, as of the last refreshWindow().
    [[nodiscard]] virtual glm::uvec2 windowSize() const noexcept = 0;
    /// The platform took the surface away and gave the window another one.
    virtual void recreateSurface() = 0;
    /// Fits the window's images to it when @p resized, or when the API said they no longer do.
    virtual void refreshWindow(bool resized) = 0;
    /// @}

    /// @name The frame
    /// @{
    /// Waits until there is room for another frame, then starts recording one, timed on the GPU when @p timed.
    virtual bool beginFrame(bool timed) = 0;
    /// Takes the window's next image for this frame.
    virtual bool acquireWindow() = 0;
    /// Opens a pass that clears @p target, or the window's acquired image when it is invalid.
    virtual bool beginPass(RenderTargetHandle target, const glm::vec4 &clear) = 0;
    virtual void endPass() = 0;
    /// Sends the frame to the GPU; @p window: present() follows.
    virtual void submit(bool window) = 0;
    struct Presented
    {
        bool queued = false;          //!< The image is on its way to the screen.
        bool shown = false;           //!< And nothing suggests it will not get there.
        bool waitsForDisplay = false; //!< The present mode in use paces frames to the display.
    };
    virtual Presented present() = 0;
    /// This frame's memory, valid from beginFrame() to submit().
    [[nodiscard]] virtual FrameArena &arena() noexcept = 0;
    /// @}

    /// @name Resources
    /// @{
    [[nodiscard]] virtual bool createVertexBuffer(VertexBufferHandle at, std::span<const gfx::Vertex3D> vertices) = 0;
    /// @p indexBytes is 2 or 4.
    [[nodiscard]] virtual bool createIndexBuffer(IndexBufferHandle at, std::span<const std::byte> indices,
                                                 u32 indexBytes) = 0;
    /// @p pixels is level 0, or empty for transparent black. TextureFormat::Depth makes a depth map cleared to far.
    [[nodiscard]] virtual bool createTexture(TextureHandle at, const TextureDesc &desc,
                                             std::span<const std::byte> pixels) = 0;
    virtual void writeTexture(TextureHandle texture, glm::uvec2 at, glm::uvec2 size,
                              std::span<const std::byte> texels) = 0;
    /// Level 0, rows tightly packed. Waits for the GPU; false where that is impossible.
    [[nodiscard]] virtual bool readTexture(TextureHandle texture, std::span<std::byte> texels) = 0;

    /// Makes @p target, and @p picture for what a shader samples of it, or gives both new storage for a new @p desc.
    /// Either is a new handle or one this backend already has.
    [[nodiscard]] virtual bool buildTarget(RenderTargetHandle target, TextureHandle picture,
                                           const RenderTargetDesc &desc) = 0;

    /// Material slot @p at.slot(), which the engine's shaders read; an invalid @p at is slot 0, the default material.
    /// @p maps: normal, metallic-roughness and emissive.
    virtual void createMaterial(MaterialHandle at, const gfx::MaterialUniforms &uniforms,
                                const std::array<TextureHandle, 3> &maps) = 0;

    /// Usable as uniform, storage, instance and draw-argument data; zero past @p initial.
    [[nodiscard]] virtual bool createBuffer(BufferHandle at, usize bytes, std::span<const std::byte> initial) = 0;
    /// Outside a frame, after everything submitted so far.
    virtual void writeBuffer(BufferHandle buffer, usize offset, std::span<const std::byte> bytes) = 0;
    /// As readTexture().
    [[nodiscard]] virtual bool readBuffer(BufferHandle buffer, usize offset, std::span<std::byte> out) = 0;
    /// Recorded into the frame: what came before still reads the old contents, what follows the new.
    virtual void copyToBuffer(const Slice &source, BufferHandle buffer, usize offset) = 0;
    virtual void copyToVertices(const Slice &source, VertexBufferHandle vertices) = 0;

    [[nodiscard]] virtual bool createPipeline(PipelineHandle at, const PipelineDesc &desc) = 0;
    [[nodiscard]] virtual bool createKernel(ComputeHandle at, const ComputeDesc &desc) = 0;
    /// Frees the object, after the frames that may still use it (see Handles above). A render target's picture comes
    /// as a destroy() of its own TextureHandle, after the target's.
    virtual void destroy(VertexBufferHandle handle) = 0;
    virtual void destroy(IndexBufferHandle handle) = 0;
    virtual void destroy(TextureHandle handle) = 0;
    virtual void destroy(RenderTargetHandle handle) = 0;
    virtual void destroy(MaterialHandle handle) = 0;
    virtual void destroy(BufferHandle handle) = 0;
    virtual void destroy(PipelineHandle handle) = 0;
    virtual void destroy(ComputeHandle handle) = 0;
    /// Replaces the engine's own shaders, or none of them when one is rejected.
    [[nodiscard]] virtual bool reload(const EngineShaders &shaders) = 0;
    /// @}

    /// @name Drawing
    /// @{
    /// @p draws in order, their instances in @p instances, InstanceTransforms from its start.
    virtual void drawScene(const FrameUniforms &frame, ArenaBlock &instances, std::span<const SceneDraw> draws) = 0;
    /// @p draw with its counts read from the DrawIndexedIndirect in @p arguments at @p offset.
    virtual void drawSceneIndirect(const FrameUniforms &frame, BufferHandle instances, const SceneDraw &draw,
                                   BufferHandle arguments, usize offset) = 0;
    virtual void drawBatch(const BatchDraw &draw) = 0;
    virtual void drawQuads(const QuadDraw &draw) = 0;
    virtual void drawPipeline(const PipelineCall &call) = 0;
    virtual void dispatch(const KernelCall &call) = 0;
    /// @}

    /// @name Development
    /// @{
    [[nodiscard]] virtual GpuTimingStats timing() const noexcept
    {
        return {};
    }
    [[nodiscard]] virtual const IGpuDebugSource *debugSource() const noexcept
    {
        return nullptr;
    }
    /// @}
};

} // namespace gpu
} // namespace aura3d

#endif // AURA_GPU_BACKEND_H
