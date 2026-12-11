#ifndef WEBGPURENDERER_H
#define WEBGPURENDERER_H

#pragma once

#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "aura/Renderer/IRenderer.h"
#include "aura/Renderer/WebGPU/WgpuAura/WgpuCore.h"
#include "aura/Renderer/WebGPU/WgpuAura/WgpuDevice/WgpuDevice.h"
#include "aura/Renderer/WebGPU/WgpuAura/WgpuFrameArena/WgpuFrameArena.h"
#include "aura/Renderer/WebGPU/WgpuAura/WgpuPassRecorder.h"
#include "aura/Renderer/WebGPU/WgpuAura/WgpuPipelines/WgpuPipelines.h"
#include "aura/Renderer/WebGPU/WgpuAura/WgpuSurface/WgpuSurface.h"
#include "aura/Renderer/WebGPU/WgpuAura/WgpuTextureStore/WgpuTextureStore.h"
#include "aura/Renderer/WebGPU/WgpuAura/WgpuTimestamps/WgpuTimestamps.h"

namespace aura3d
{
namespace webgpu
{

/**
 * @class WebGpuRenderer
 * @brief The portable GPU backend: Metal on Apple, Direct3D 12 or Vulkan on Windows, the browser's WebGPU on the web,
 *        and what a desktop falls back to when VulkanRenderer cannot run there.
 *
 * How a frame is recorded:
 *   - One command encoder per frame, submitted once. WebGPU tracks resource states itself, so there is no barrier, no
 *     fence and no semaphore here: https://toji.dev/webgpu-best-practices/
 *   - Per-frame data (cameras, matrices, batches, constants) goes through WgpuFrameArena, one upload per frame.
 *   - The scene shader reads its matrices at instance_index, so consecutive drawMeshes() items with the same mesh and
 *     material are one instanced draw, and any other draw costs no bind group change for its transform.
 *   - Without bindless textures in the standard, each material has a bind group, made once and kept.
 *
 * In a browser two things are missing, both because nothing there may block: readPixels() and readBuffer() return
 * false, and a rejected createPipeline() is only logged.
 */
class WebGpuRenderer final : public IRenderer
{
  public:
    explicit WebGpuRenderer(const wma::WindowDetails &windowDetails);
    ~WebGpuRenderer() override;

    WebGpuRenderer(const WebGpuRenderer &) = delete;
    WebGpuRenderer &operator=(const WebGpuRenderer &) = delete;

    void initialize(AuraSettings *settings, const JobSystem *jobs) override;
    void handleWindowChanges() override;
    void cleanup() override;

    VertexBufferHandle createVertexBuffer(std::vector<gfx::Vertex3D> &&vertices) override;
    IndexBufferHandle createIndexBuffer(std::vector<u16> &&indices) override;
    IndexBufferHandle createIndexBuffer(std::vector<u32> &&indices) override;

    TextureHandle createTextureFromPixels(const u8 *rgbaPixels, u32 width, u32 height) override;
    TextureHandle createTexture(const TextureDesc &desc, std::span<const std::byte> pixels) override;
    TextureHandle createDynamicTexture(u32 width, u32 height) override;
    void updateTextureRegion(TextureHandle handle, u32 x, u32 y, u32 width, u32 height, const u8 *rgbaPixels) override;

    RenderTargetHandle createRenderTarget(const RenderTargetDesc &desc) override;
    bool resizeRenderTarget(RenderTargetHandle target, u32 width, u32 height) override;
    [[nodiscard]] TextureHandle renderTargetTexture(RenderTargetHandle target) const override;
    [[nodiscard]] glm::uvec2 targetSize(RenderTargetHandle target) const override;
    bool readPixels(RenderTargetHandle target, std::span<u8> rgba) override;

    void setTransform(const gfx::TransformUBO &ubo) override;
    void setLights(std::span<const gfx::Light> lights) override;
    [[nodiscard]] RendererCaps caps() const noexcept override;
    bool reloadShaders(const std::filesystem::path &directory) override;

    BufferHandle createBuffer(usize bytes, std::span<const std::byte> initial = {}) override;
    /// @p offset and the size of @p bytes are multiples of 4, the unit WebGPU copies buffers in.
    bool updateBuffer(BufferHandle buffer, usize offset, std::span<const std::byte> bytes) override;
    bool readBuffer(BufferHandle buffer, usize offset, std::span<std::byte> out) override;
    ComputeHandle createCompute(const ComputeDesc &desc) override;
    void dispatch(ComputeHandle kernel, std::span<const BufferHandle> buffers, glm::uvec3 groups,
                  std::span<const std::byte> constants = {}) override;

    PipelineHandle createPipeline(const PipelineDesc &desc) override;
    [[nodiscard]] PipelineLimits pipelineLimits() const noexcept override;
    void drawPipeline(const PipelineDraw &draw) override;

    void endRenderPass() override;
    void drawIndexed(u32 indexCount, u32 instanceCount = 1) override;
    void draw(u32 vertexCount, u32 instanceCount = 1) override;
    void drawMeshes(std::span<const DrawItem> items) override;
    void drawMeshInstanced(MeshHandle mesh, MaterialHandle material, std::span<const glm::mat4> models) override;
    void drawMeshInstancedIndirect(MeshHandle mesh, MaterialHandle material, BufferHandle instances,
                                   BufferHandle arguments, usize argumentOffset = 0) override;
    void drawBatch(std::span<const gfx::BatchVertex> vertices, std::span<const u32> indices, TextureHandle texture,
                   gfx::BatchSpace space = gfx::BatchSpace::Screen) override;

    [[nodiscard]] glm::uvec2 renderTargetSize() const noexcept override;
    [[nodiscard]] RendererChoice getBackendType() const override
    {
        return RendererChoice::WEBGPU;
    }
#ifdef AURA_PROFILE_FRAME
    [[nodiscard]] GpuTimingStats gpuTiming() const noexcept override;
#endif

  private:
    struct VertexBuffer
    {
        Ref<WGPUBuffer> buffer;
        u32 count = 0;
    };
    struct IndexBuffer
    {
        Ref<WGPUBuffer> buffer;
        WGPUIndexFormat format = WGPUIndexFormat_Uint32;
        u32 count = 0;
    };
    //! An image only the GPU sees: depth, or multisampled colour.
    struct Attachment
    {
        Ref<WGPUTexture> texture;
        Ref<WGPUTextureView> view;
    };
    struct RenderTarget
    {
        TextureHandle texture; //!< What renderTargetTexture() gives: the colour, or a depth map.
        Attachment depth;      //!< The depth beside a colour; empty without one and for a depth map.
        glm::uvec2 size{0};
        TextureFormat format = TextureFormat::Rgba8Srgb;
        PassFormats formats;
    };
    struct Buffer
    {
        Ref<WGPUBuffer> buffer;
        usize bytes = 0;
        Ref<WGPUBindGroup> instances; //!< The buffer as drawMeshInstancedIndirect()'s instances; made on first use.
    };
    //! Bind groups by the handles they were made from, 0 for a missing one.
    using GroupCache = std::map<std::vector<u32>, Ref<WGPUBindGroup>>;
    struct Kernel
    {
        Ref<WGPUComputePipeline> pipeline;
        Ref<WGPUBindGroupLayout> bufferLayout;
        GroupCache groups;
        u32 buffers = 0;
    };
    struct MaterialGroup
    {
        Ref<WGPUBuffer> uniforms;
        Ref<WGPUBindGroup> group;
    };
    struct CustomPipeline
    {
        PipelineRecipe recipe;
        Ref<WGPUShaderModule> vertex;
        Ref<WGPUShaderModule> fragment;
        Ref<WGPUBindGroupLayout> textureLayout;
        Ref<WGPUBindGroupLayout> bufferLayout;
        Ref<WGPUPipelineLayout> layout;
        std::vector<std::pair<PassFormats, Ref<WGPURenderPipeline>>> variants;
        GroupCache textureGroups;
        GroupCache bufferGroups;
        u32 textures = 0;
        u32 depthTextures = 0;
        u32 buffers = 0;
        u32 constantBytes = 0;
    };
    //! What _openPass() draws into.
    struct PassTarget
    {
        WGPUTextureView colour = nullptr;  //!< Null: a depth-only pass.
        WGPUTextureView resolve = nullptr; //!< Where a multisampled colour ends up.
        WGPUTextureView depth = nullptr;
        bool keepDepth = false;
        PassFormats formats;
        glm::uvec2 size{0};
    };

    FrameReach _acquireFrame() override;
    bool _acquireWindowTarget() override;
    bool _presentFrame() override;
    void _openRenderPass() override;
    bool _openRenderPass(RenderTargetHandle target) override;
    bool _updateVertexBuffer(VertexBufferHandle handle, std::span<const gfx::Vertex3D> vertices) override;

    void _createWindow(const std::string &title, wma::WindowBackend backend);
    void _configureSurface();
    //! A resize, or a surface Android took away and gave back. False leaves the window out of this frame.
    bool _readyWindow();
    void _createWindowAttachments();
    [[nodiscard]] Attachment _createAttachment(glm::uvec2 size, WGPUTextureFormat format, u32 samples) const;
    bool _openPass(const PassTarget &target);

    template <typename Index>
    IndexBufferHandle _createIndexBuffer(const std::vector<Index> &indices, WGPUIndexFormat format);
    [[nodiscard]] const VertexBuffer *_vertexBuffer(VertexBufferHandle handle) const noexcept;
    [[nodiscard]] const IndexBuffer *_indexBuffer(IndexBufferHandle handle) const noexcept;
    [[nodiscard]] Buffer *_buffer(BufferHandle handle) noexcept;
    [[nodiscard]] const RenderTarget *_target(RenderTargetHandle handle) const noexcept;
    bool _createTarget(RenderTarget &target, const RenderTargetDesc &desc);

    //! @p handle's texture for a shader that filters colour: white for none, and for a depth map, which cannot be.
    [[nodiscard]] const WgpuTextureStore::Entry &_colourTexture(TextureHandle handle);
    [[nodiscard]] Ref<WGPUBindGroup> _createBindGroup(WGPUBindGroupLayout layout,
                                                      std::span<const WGPUBindGroupEntry> entries) const;
    //! The bind group of @p block whose one entry is @p bytes of it at a dynamic offset, or all of it.
    [[nodiscard]] WGPUBindGroup _blockGroup(WgpuFrameArena::Block &block, WGPUBindGroupLayout layout, u64 bytes) const;
    [[nodiscard]] WGPUBindGroup _materialGroup();
    [[nodiscard]] WGPUBindGroup _textureGroup(TextureHandle texture);
    //! Texture storage changed under its handle, so every group that views it is stale.
    void _forgetTextureGroups();

    //! Sets everything a scene draw needs but its instances; false when the pass cannot draw scenes.
    bool _bindScene();
    void _bindInstances(const WgpuFrameArena::Slice &instances);
    [[nodiscard]] WgpuFrameArena::Slice _allocateInstances(usize count);
    //! @p buffers, all valid, at bindings 0 and up; each shows at most @p maxBytes.
    [[nodiscard]] WGPUBindGroup _bufferGroup(GroupCache &cache, WGPUBindGroupLayout layout,
                                             std::span<const BufferHandle> buffers, u64 maxBytes);
    [[nodiscard]] WGPUBindGroup _customTextures(CustomPipeline &pipeline, std::span<const TextureHandle> textures);
    //! @p pipeline for passes of @p formats, built the first time; null when the device rejected it.
    [[nodiscard]] WGPURenderPipeline _variant(CustomPipeline &pipeline, const PassFormats &formats);

    std::unique_ptr<WgpuDevice> _device;
    std::unique_ptr<WgpuSurface> _surface;
    std::unique_ptr<WgpuFrameArena> _arena;
    std::unique_ptr<WgpuTextureStore> _textures;
    std::unique_ptr<WgpuPipelines> _pipelines;
#ifdef AURA_PROFILE_FRAME
    std::unique_ptr<WgpuTimestamps> _timestamps;
    u64 _timedFrames = 0;
#endif
    VSyncMode _presentMode = VSyncMode::Fifo;

    PassFormats _windowFormats;
    Attachment _windowDepth;
    Attachment _windowColour; //! Multisampled; empty without MSAA.
    glm::uvec2 _windowSize{0};

    //! Handle == index + 1, in each of these.
    std::vector<VertexBuffer> _vertexBuffers;
    std::vector<IndexBuffer> _indexBuffers;
    std::vector<RenderTarget> _renderTargets;
    std::vector<Buffer> _buffers;
    std::vector<Kernel> _kernels;
    std::vector<CustomPipeline> _customPipelines;

    TextureHandle _whiteTexture;
    TextureHandle _farDepthTexture; //! What an unbound depth map samples: nothing in front of anything.
    bool _warnedDepthTexture = false;
    std::unordered_map<u64, MaterialGroup> _materialGroups; //! By material, and the texture bound over its albedo.
    std::unordered_map<u32, Ref<WGPUBindGroup>> _textureGroups;
    Ref<WGPUBindGroupLayout> _constantLayout; //! One uniform buffer at a dynamic offset, for shaders of your own.
    Ref<WGPUBindGroupLayout> _kernelConstantLayout;

    std::vector<u32> _groupKey; //! Reused by every GroupCache lookup.

    Ref<WGPUCommandEncoder> _encoder;
    WgpuPassRecorder _pass;
    const WgpuPipelines::Set *_passPipelines = nullptr;
    PassFormats _passFormats;
    glm::uvec2 _passSize{0};
    RecordState _recordState = RecordState::Idle;
    bool _windowPassRecorded = false;

    //! Camera and lighting as last written this frame; empty once either changed.
    WgpuFrameArena::Slice _frameUniforms;

    bool _isInitialized = false;
};

} // namespace webgpu
} // namespace aura3d

#endif // WEBGPURENDERER_H
