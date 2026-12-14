#ifndef WEBGPUBACKEND_H
#define WEBGPUBACKEND_H

#pragma once

#include <memory>
#include <unordered_map>
#include <vector>

#include "aura/Core/AuraSettings/AuraSettings.h"
#include "aura/Renderer/Gpu/GpuBackend.h"
#include "aura/Renderer/WebGPU/WgpuAura/WgpuCore.h"
#include "aura/Renderer/WebGPU/WgpuAura/WgpuDevice/WgpuDevice.h"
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
 * @class WebGpuBackend
 * @brief The portable GPU backend: Metal on Apple, Direct3D 12 or Vulkan on Windows, the browser's WebGPU on the web,
 *        and what a desktop falls back to when VulkanBackend cannot run there.
 *
 * What is particular to it:
 *   - One command encoder per frame, submitted once. WebGPU tracks resource states itself, so there is no barrier, no
 *     fence and no semaphore here: https://toji.dev/webgpu-best-practices/
 *   - Its arena is a copy in CPU memory, uploaded whole before the frame is submitted.
 *   - Without bindless textures in the standard, each material has a bind group, made once and kept.
 *
 * In a browser two things are missing, both because nothing there may block: readTexture() and readBuffer() return
 * false, and a rejected createPipeline() is only logged.
 */
class WebGpuBackend final : public gpu::IGpuBackend
{
  public:
    WebGpuBackend() = default;
    ~WebGpuBackend() override;

    [[nodiscard]] RendererChoice choice() const noexcept override
    {
        return RendererChoice::WEBGPU;
    }
    [[nodiscard]] wma::GraphicsAPI windowApi(wma::WindowBackend window) const noexcept override;
    void open(wma::IWindowManager &window, AuraSettings &settings, const JobSystem *jobs) override;
    void close() noexcept override;
    [[nodiscard]] const gpu::GpuLimits &limits() const noexcept override
    {
        return _limits;
    }
    [[nodiscard]] bool lost() const noexcept override;

    [[nodiscard]] glm::uvec2 windowSize() const noexcept override
    {
        return _windowSize;
    }
    void recreateSurface() override;
    void refreshWindow(bool resized) override;

    bool beginFrame(bool timed) override;
    bool acquireWindow() override;
    bool beginPass(RenderTargetHandle target, const glm::vec4 &clear) override;
    void endPass() override;
    void submit(bool window) override;
    Presented present() override;
    [[nodiscard]] gpu::FrameArena &arena() noexcept override
    {
        return *_arena;
    }

    [[nodiscard]] bool createVertexBuffer(VertexBufferHandle at, std::span<const gfx::Vertex3D> vertices) override;
    [[nodiscard]] bool createIndexBuffer(IndexBufferHandle at, std::span<const std::byte> indices,
                                         u32 indexBytes) override;
    [[nodiscard]] bool createTexture(TextureHandle at, const TextureDesc &desc,
                                     std::span<const std::byte> pixels) override;
    void writeTexture(TextureHandle texture, glm::uvec2 at, glm::uvec2 size,
                      std::span<const std::byte> texels) override;
    [[nodiscard]] bool readTexture(TextureHandle texture, std::span<std::byte> texels) override;
    [[nodiscard]] bool buildTarget(RenderTargetHandle target, TextureHandle picture,
                                   const RenderTargetDesc &desc) override;
    void createMaterial(MaterialHandle at, const gfx::MaterialUniforms &uniforms,
                        const std::array<TextureHandle, 3> &maps) override;
    void destroy(VertexBufferHandle handle) override;
    void destroy(IndexBufferHandle handle) override;
    void destroy(TextureHandle handle) override;
    void destroy(RenderTargetHandle handle) override;
    void destroy(MaterialHandle handle) override;
    void destroy(BufferHandle handle) override;
    void destroy(PipelineHandle handle) override;
    void destroy(ComputeHandle handle) override;
    [[nodiscard]] bool createBuffer(BufferHandle at, usize bytes, std::span<const std::byte> initial) override;
    void writeBuffer(BufferHandle buffer, usize offset, std::span<const std::byte> bytes) override;
    [[nodiscard]] bool readBuffer(BufferHandle buffer, usize offset, std::span<std::byte> out) override;
    void copyToBuffer(const gpu::Slice &source, BufferHandle buffer, usize offset) override;
    void copyToVertices(const gpu::Slice &source, VertexBufferHandle vertices) override;
    [[nodiscard]] bool createPipeline(PipelineHandle at, const PipelineDesc &desc) override;
    [[nodiscard]] bool createKernel(ComputeHandle at, const ComputeDesc &desc) override;
    [[nodiscard]] bool reload(const gpu::EngineShaders &shaders) override;

    void drawScene(const gpu::FrameUniforms &frame, gpu::ArenaBlock &instances,
                   std::span<const gpu::SceneDraw> draws) override;
    void drawSceneIndirect(const gpu::FrameUniforms &frame, BufferHandle instances, const gpu::SceneDraw &draw,
                           BufferHandle arguments, usize offset) override;
    void drawBatch(const gpu::BatchDraw &draw) override;
    void drawQuads(const gpu::QuadDraw &draw) override;
    void drawPipeline(const gpu::PipelineCall &call) override;
    void dispatch(const gpu::KernelCall &call) override;

    [[nodiscard]] GpuTimingStats timing() const noexcept override;

  private:
    //! An image only the GPU sees: depth, or multisampled colour.
    struct Attachment
    {
        Ref<WGPUTexture> texture;
        Ref<WGPUTextureView> view;
    };
    struct IndexBuffer
    {
        Ref<WGPUBuffer> buffer;
        WGPUIndexFormat format = WGPUIndexFormat_Uint32;
    };
    struct Target
    {
        TextureHandle picture;
        Attachment depth; //!< The depth beside a colour; empty without one and for a depth map.
        PassFormats formats;
    };
    struct Buffer
    {
        Ref<WGPUBuffer> buffer;
        usize bytes = 0;
        Ref<WGPUBindGroup> instances; //!< The buffer as drawSceneIndirect()'s instances; made on first use.
    };
    struct Material
    {
        Ref<WGPUBuffer> uniforms;
        std::array<TextureHandle, 3> maps;
    };
    using Groups = gpu::BindingCache<Ref<WGPUBindGroup>>;
    struct Kernel
    {
        Ref<WGPUComputePipeline> pipeline;
        Ref<WGPUBindGroupLayout> bufferLayout;
        Groups groups;
    };
    struct Pipeline
    {
        PipelineRecipe recipe;
        Ref<WGPUShaderModule> vertex;
        Ref<WGPUShaderModule> fragment;
        Ref<WGPUBindGroupLayout> textureLayout;
        Ref<WGPUBindGroupLayout> bufferLayout;
        Ref<WGPUPipelineLayout> layout;
        gpu::PerPass<PassFormats, Ref<WGPURenderPipeline>> variants;
        Groups textureGroups;
        Groups bufferGroups;
    };
    //! The ways an arena block is bound, each a bind group with a dynamic offset but Instances.
    enum class BlockUse : u8
    {
        Frame,
        Instances,
        BatchTransform,
        Constants,
        KernelConstants,
        Count,
    };
    struct Block final : gpu::ArenaBlock
    {
        Ref<WGPUBuffer> buffer;
        std::vector<std::byte> copy;
        std::array<Ref<WGPUBindGroup>, static_cast<usize>(BlockUse::Count)> groups;
    };

    void _configureSurface();
    void _createWindowAttachments();
    [[nodiscard]] Attachment _createAttachment(glm::uvec2 size, WGPUTextureFormat format, u32 samples) const;
    [[nodiscard]] std::unique_ptr<gpu::ArenaBlock> _createBlock(usize bytes) const;

    [[nodiscard]] WGPUBindGroup _blockGroup(gpu::ArenaBlock &block, BlockUse use) const;
    [[nodiscard]] WGPUBindGroup _materialGroup(u32 material, TextureHandle albedo);
    //! Drops every cached bind group, which may name a destroyed or rewritten object; WebGPU frees what they held once
    //! the work using them is done.
    void _forgetGroups();
    [[nodiscard]] WGPUBindGroup _textureGroup(TextureHandle texture);
    //! @p buffers at bindings 0 and up; each shows at most @p maxBytes.
    [[nodiscard]] WGPUBindGroup _bufferGroup(Groups &cache, WGPUBindGroupLayout layout,
                                             std::span<const BufferHandle> buffers, u64 maxBytes);
    [[nodiscard]] WGPUBindGroup _customTextures(Pipeline &pipeline, std::span<const TextureHandle> textures);
    //! @p pipeline for passes of @p formats, built the first time; null when the device rejected it.
    [[nodiscard]] WGPURenderPipeline _variant(Pipeline &pipeline, const PassFormats &formats);
    [[nodiscard]] const WGPUPassTimestampWrites *_passTimestamps();

    //! Everything a scene draw needs but its instances and what differs per draw; false when the pass has no scene
    //! pipeline.
    bool _bindScene(const gpu::FrameUniforms &frame);
    void _bindGeometry(const gpu::SceneDraw &draw);
    //! What drawBatch() and drawQuads() share: everything but the index buffer, with @p vertices bound at 0; false when
    //! there is no pipeline or no room for the transform.
    bool _bindBatch(WGPURenderPipeline pipeline, const glm::mat4 &transform, TextureHandle texture,
                    const gpu::ArenaBlock &vertices);

    wma::IWindowManager *_window = nullptr;
    std::unique_ptr<WgpuDevice> _device;
    std::unique_ptr<WgpuSurface> _surface;
    std::unique_ptr<gpu::FrameArena> _arena;
    std::unique_ptr<WgpuTextureStore> _textures;
    std::unique_ptr<WgpuPipelines> _pipelines;
    std::unique_ptr<WgpuTimestamps> _timestamps;
    u64 _timedFrames = 0;
    gpu::GpuLimits _limits;

    VSyncMode _presentMode = VSyncMode::Fifo;
    PassFormats _windowFormats;
    Attachment _windowDepth;
    Attachment _windowColour; //!< Multisampled; empty without MSAA.
    glm::uvec2 _windowSize{0};

    gpu::HandleTable<VertexBufferHandle, Ref<WGPUBuffer>> _vertexBuffers;
    gpu::HandleTable<IndexBufferHandle, IndexBuffer> _indexBuffers;
    gpu::HandleTable<RenderTargetHandle, Target> _targets;
    gpu::HandleTable<BufferHandle, Buffer> _buffers;
    gpu::HandleTable<ComputeHandle, Kernel> _kernels;
    gpu::HandleTable<PipelineHandle, Pipeline> _customPipelines;
    std::vector<Material> _materials;                            //!< By slot; 0 is the default one.
    std::unordered_map<u64, Ref<WGPUBindGroup>> _materialGroups; //!< By material and albedo.
    //! The last of them _materialGroup() returned; cleared with the map.
    struct
    {
        u64 key = 0;
        WGPUBindGroup group = nullptr;
    } _lastMaterial;
    std::unordered_map<u32, Ref<WGPUBindGroup>> _textureGroups;
    Ref<WGPUBindGroupLayout> _constantLayout;       //!< Group 2 of a pipeline of your own, and
    Ref<WGPUBindGroupLayout> _kernelConstantLayout; //!< group 1 of a kernel.

    Ref<WGPUCommandEncoder> _encoder;
    bool _timed = false; //!< This frame's passes write timestamps.
    WgpuPassRecorder _pass;
    PassFormats _passFormats;
    const WgpuPipelines::Set *_passPipelines = nullptr;
    //! The last batch transform stored this frame. Consecutive batches and quads share it, so the group and its dynamic
    //! offset stay set: https://www.w3.org/TR/webgpu/#dom-gpubindingcommandsmixin-setbindgroup
    struct
    {
        glm::mat4 value{0.0f};
        gpu::Slice slice;
    } _batchTransform;
};

} // namespace webgpu
} // namespace aura3d

#endif // WEBGPUBACKEND_H
