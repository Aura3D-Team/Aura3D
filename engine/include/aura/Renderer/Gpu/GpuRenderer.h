#ifndef AURA_GPU_RENDERER_H
#define AURA_GPU_RENDERER_H

#pragma once

#include <memory>
#include <vector>

#include "aura/Renderer/Gpu/GpuBackend.h"
#include "aura/Renderer/IRenderer.h"

namespace aura3d
{
namespace gpu
{

/**
 * @class GpuRenderer
 * @brief IRenderer for every GPU API: all that does not depend on which one, over an IGpuBackend for the rest.
 *
 * @verbatim
 *   IRenderer ── cpu::CPURenderer
 *       └─────── gpu::GpuRenderer ── gpu::IGpuBackend ──┬─ vk::VulkanBackend
 *                (validation, frame,   (objects, sync,   └─ webgpu::WebGpuBackend
 *                 culling, batching)    recording)
 * @endverbatim
 *
 * How a frame is drawn, on either API:
 *   - What the CPU writes for it goes through one FrameArena: matrices, cameras, lights, batches, constants.
 *   - The scene shader reads its matrices at instance_index, so a draw needs an offset and no binding of its own, and
 *     neighbouring drawMeshes() items with the same mesh and material are one instanced draw.
 *   - What lies outside the camera is dropped here, before either API hears of it.
 */
class GpuRenderer final : public IRenderer
{
  public:
    GpuRenderer(const wma::WindowDetails &windowDetails, std::unique_ptr<IGpuBackend> backend);
    ~GpuRenderer() override;

    void initialize(AuraSettings *settings, const JobSystem *jobs) override;
    void cleanup() override;
    void handleWindowChanges() override;
    [[nodiscard]] RendererChoice getBackendType() const override;
    [[nodiscard]] RendererCaps caps() const noexcept override;

    void endRenderPass() override;
    [[nodiscard]] glm::uvec2 renderTargetSize() const noexcept override;
    RenderTargetHandle createRenderTarget(const RenderTargetDesc &desc) override;
    [[nodiscard]] TextureHandle renderTargetTexture(RenderTargetHandle target) const override;
    bool resizeRenderTarget(RenderTargetHandle target, u32 width, u32 height) override;
    [[nodiscard]] glm::uvec2 targetSize(RenderTargetHandle target) const override;
    bool readPixels(RenderTargetHandle target, std::span<u8> rgba) override;

    TextureHandle createTexture(const TextureDesc &desc, std::span<const std::byte> pixels = {}) override;
    void updateTextureRegion(TextureHandle handle, u32 x, u32 y, u32 width, u32 height, const u8 *pixels) override;

    VertexBufferHandle createVertexBuffer(std::vector<gfx::Vertex3D> &&vertices) override;
    IndexBufferHandle createIndexBuffer(std::vector<u16> &&indices) override;
    IndexBufferHandle createIndexBuffer(std::vector<u32> &&indices) override;
    MaterialHandle createMaterial(const Material &material) override;
    bool destroyMaterial(MaterialHandle material) override;
    bool destroyTexture(TextureHandle texture) override;
    bool destroyRenderTarget(RenderTargetHandle target) override;
    bool destroyBuffer(BufferHandle buffer) override;
    bool destroyPipeline(PipelineHandle pipeline) override;
    bool destroyCompute(ComputeHandle kernel) override;
    bool destroyVertexBuffer(VertexBufferHandle buffer) override;
    bool destroyIndexBuffer(IndexBufferHandle buffer) override;
    void setLights(std::span<const gfx::Light> lights) override;
    void setTransform(const gfx::TransformUBO &ubo) override;

    void drawMeshes(std::span<const DrawItem> items) override;
    void drawMeshInstanced(MeshHandle mesh, MaterialHandle material, std::span<const glm::mat4> models) override;
    void drawMeshInstancedIndirect(MeshHandle mesh, MaterialHandle material, BufferHandle instances,
                                   BufferHandle arguments, usize argumentOffset = 0) override;
    void drawIndexed(u32 indexCount, u32 instanceCount = 1) override;
    void draw(u32 vertexCount, u32 instanceCount = 1) override;
    void drawBatch(std::span<const gfx::BatchVertex> vertices, std::span<const u32> indices, TextureHandle texture,
                   gfx::BatchSpace space = gfx::BatchSpace::Screen) override;
    void drawQuads(std::span<const gfx::Quad> quads, TextureHandle texture,
                   gfx::BatchSpace space = gfx::BatchSpace::Screen) override;
    [[nodiscard]] std::span<gfx::Quad> allocateQuads(usize count) override;

    PipelineHandle createPipeline(const PipelineDesc &desc) override;
    [[nodiscard]] PipelineLimits pipelineLimits() const noexcept override;
    void drawPipeline(const PipelineDraw &draw) override;

    BufferHandle createBuffer(usize bytes, std::span<const std::byte> initial = {}) override;
    bool updateBuffer(BufferHandle buffer, usize offset, std::span<const std::byte> bytes) override;
    bool readBuffer(BufferHandle buffer, usize offset, std::span<std::byte> out) override;
    ComputeHandle createCompute(const ComputeDesc &desc) override;
    void dispatch(ComputeHandle kernel, std::span<const BufferHandle> buffers, glm::uvec3 groups,
                  std::span<const std::byte> constants = {}) override;

    bool reloadShaders(const std::filesystem::path &directory) override;
    [[nodiscard]] GpuTimingStats gpuTiming() const noexcept override;
    [[nodiscard]] bool deviceLost() const noexcept override;
    [[nodiscard]] const IGpuDebugSource *gpuDebugSource() const noexcept override;

  private:
    enum class State : u8
    {
        Closed,
        Idle,      //!< Between frames.
        Recording, //!< In a frame, between passes.
        InPass,
    };
    //! What the API needs to know of an object to check its use; the object itself is the backend's.
    struct Texture
    {
        glm::uvec2 size{0};
        TextureFormat format = TextureFormat::Rgba8Unorm; //!< As asked for: Coverage8 even when it is kept as RGBA8.
        bool updatable = false;                           //!< updateTextureRegion() may write it.
        bool target = false;                              //!< A render target's: destroyRenderTarget() frees it.
    };
    struct Target
    {
        RenderTargetDesc desc;
        TextureHandle picture;
    };
    struct Pipeline
    {
        VertexInput input = VertexInput::Mesh;
        u32 textures = 0;
        u32 depthTextures = 0;
        u32 buffers = 0;
        u32 constantBytes = 0;
    };

    FrameReach _acquireFrame() override;
    bool _acquireWindowTarget() override;
    bool _presentFrame() override;
    void _openRenderPass() override;
    bool _openRenderPass(RenderTargetHandle target) override;
    bool _updateVertexBuffer(VertexBufferHandle handle, std::span<const gfx::Vertex3D> vertices) override;
    [[nodiscard]] u64 _reuseTime() const noexcept override;

    //! Runs @p call, a frame call into the backend; an AuraException from it marks the device lost. False then.
    template <typename Call> bool _survived(const char *what, Call &&call);
    //! Rebuilds what a lost surface or a resize invalidated. False leaves the window out of this frame.
    bool _readyWindow();
    bool _beginPass(RenderTargetHandle target);
    template <typename Index> IndexBufferHandle _createIndices(const std::vector<Index> &indices);
    bool _validSize(const char *what, u32 width, u32 height) const;

    //! @p handle where the engine's shaders can filter it as a colour; white for anything else.
    [[nodiscard]] TextureHandle _colour(TextureHandle handle);
    [[nodiscard]] u32 _materialIndex(MaterialHandle handle) const noexcept;
    //! @p material into the backend's slot of @p handle, with what the shaders cannot sample replaced.
    void _writeMaterial(MaterialHandle handle, const Material &material);
    //! What still names @p handle after it was destroyed: materials using it as a map, and the bound texture.
    void _forgetTexture(TextureHandle handle);
    //! Camera and lights as the next scene draw sees them, written again only after one changed.
    [[nodiscard]] const FrameUniforms *_scene();
    //! Memory for @p count instances, at a whole number of them from its block's start.
    [[nodiscard]] Slice _allocateInstances(usize count);
    //! A run of the instances written so far as one more entry of _draws.
    void _pushDraw(const MeshRecord &mesh, TextureHandle texture, u32 material, const Slice &instances, u32 first,
                   u32 end);
    void _drawBound(u32 count, IndexBufferHandle indices, u32 instanceCount);
    //! @p quads as a slice of this frame's arena: where allocateQuads() put them, or a copy.
    [[nodiscard]] Slice _quadSlice(std::span<const gfx::Quad> quads);
    //! Constants as the shaders are bound to them: @p bytes long, zero past @p given.
    [[nodiscard]] Slice _constants(std::span<const std::byte> given, usize bytes);

    std::unique_ptr<IGpuBackend> _backend;
    State _state = State::Closed;
    glm::uvec2 _passSize{0};
    bool _windowDrawn = false; //!< This frame had a pass on the window.
    //! Frames begun since initialize(): the clock destroyed slots wait on (_reuseTime()).
    u64 _framesBegun = 0;
    bool _deviceLost = false;       //!< A frame call failed for good; see deviceLost().
    RenderTargetHandle _passTarget; //!< What the open pass draws into; invalid for the window.

    HandleTable<VertexBufferHandle, u32> _vertexCounts;
    HandleTable<IndexBufferHandle, u32> _indexCounts;
    HandleTable<TextureHandle, Texture> _textures;
    HandleTable<RenderTargetHandle, Target> _targets;
    HandleTable<BufferHandle, usize> _buffers; //!< Their sizes.
    HandleTable<ComputeHandle, u32> _kernels;  //!< How many buffers each takes.
    HandleTable<PipelineHandle, Pipeline> _pipelines;

    TextureHandle _white;    //!< What no texture samples,
    TextureHandle _farDepth; //!< and no depth map: nothing in front of anything.
    bool _warnedDepthTexture = false;

    FrameUniforms _frameUniforms; //!< No block: to be written again.
    //! Scratch of the draw calls, kept so that none of them allocates.
    std::vector<SceneDraw> _draws;
    std::vector<TextureHandle> _boundTextures;
};

} // namespace gpu
} // namespace aura3d

#endif // AURA_GPU_RENDERER_H
