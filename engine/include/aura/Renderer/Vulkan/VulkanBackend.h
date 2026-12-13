#ifndef VULKANBACKEND_H
#define VULKANBACKEND_H

#pragma once

#include <array>
#include <deque>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

#include "aura/Core/AuraSettings/AuraSettings.h"
#include "aura/Renderer/Gpu/GpuBackend.h"
#include "aura/Renderer/Vulkan/VkAura/VkBarrier/VkBarrier.h"
#include "aura/Renderer/Vulkan/VkAura/VkCommandManager/VkCommandManager.h"
#include "aura/Renderer/Vulkan/VkAura/VkDescriptors/VkDescriptors.h"
#include "aura/Renderer/Vulkan/VkAura/VkDeviceManager/VkDeviceManager.h"
#include "aura/Renderer/Vulkan/VkAura/VkFrameSync/VkFrameSync.h"
#include "aura/Renderer/Vulkan/VkAura/VkInstanceManager/VkInstanceManager.h"
#include "aura/Renderer/Vulkan/VkAura/VkMemory/VulkanMemoryManager/VulkanMemoryManager.h"
#include "aura/Renderer/Vulkan/VkAura/VkPassRecorder/VkPassRecorder.h"
#include "aura/Renderer/Vulkan/VkAura/VkPipelineCache/VkPipelineCacheFile.h"
#include "aura/Renderer/Vulkan/VkAura/VkPipelines/VkPipelines.h"
#include "aura/Renderer/Vulkan/VkAura/VkSurfaceManager/VkSurfaceManager.h"
#include "aura/Renderer/Vulkan/VkAura/VkSwapChainManager/VkSwapChainManager.h"
#include "aura/Renderer/Vulkan/VkAura/VkTextureStore/VkTextureStore.h"
#include "aura/Renderer/Vulkan/VkAura/VkTimelineQueue/VkTimelineQueue.h"
#include "aura/Renderer/Vulkan/VkAura/VkUploadQueue/VkUploadQueue.h"
#include "aura/Renderer/Vulkan/VkAura/VkWindowAttachments/VkWindowAttachments.h"

#ifdef AURA_PROFILE_FRAME
#include "aura/Renderer/Vulkan/VkAura/VkTimestampQuery/VkTimestampQuery.h"
#endif
#ifdef AURA_ENABLE_DEBUG_MODE
#include "aura/Renderer/Vulkan/VkAura/VkDebugMode/VkDebugMetrics.h"
#endif

namespace aura3d
{
namespace vk
{

/**
 * @class VulkanBackend
 * @brief The Vulkan 1.3 backend.
 *
 * How a frame goes through it:
 *  1. beginFrame() waits for the timeline value this frame slot was last submitted with, then recycles the slot's
 *     command pools and arena. Nothing else on this path blocks on the GPU.
 *  2. Each pass is a vkCmdBeginRendering on the primary buffer, with explicit layout transitions around it, whose draws
 *     are recorded into secondary buffers: one on this thread, or many at once for a long drawScene().
 *  3. submit() hands the uploads made since the last frame and the frame itself to one vkQueueSubmit2, which signals
 *     the next timeline value.
 *
 * What is particular to it:
 *  - Its arena is mapped memory the GPU reads directly, device-local where the device lets the CPU write there.
 *  - Every texture is in one table and every material in one buffer (VkBindlessTable), so a scene draw changes two push
 *    constants and nothing more.
 *  - Pipelines depend on attachment formats only (PassFormats), so a resize rebuilds images and no pipeline.
 *
 * The techniques, in Khronos' own words:
 *  - Dynamic rendering: https://docs.vulkan.org/samples/latest/samples/extensions/dynamic_rendering/README.html
 *  - Synchronization2: https://docs.vulkan.org/guide/latest/extensions/VK_KHR_synchronization2.html
 *  - Timeline semaphores: https://docs.vulkan.org/samples/latest/samples/extensions/timeline_semaphore/README.html
 *  - Descriptor indexing: https://docs.vulkan.org/samples/latest/samples/extensions/descriptor_indexing/README.html
 *  - Threaded recording: https://docs.vulkan.org/samples/latest/samples/performance/command_buffer_usage/README.html
 */
class VulkanBackend final : public gpu::IGpuBackend
{
  public:
    VulkanBackend() = default;
    ~VulkanBackend() override;

    [[nodiscard]] RendererChoice choice() const noexcept override
    {
        return RendererChoice::VULKAN;
    }
    [[nodiscard]] wma::GraphicsAPI windowApi(wma::WindowBackend) const noexcept override
    {
        return wma::GraphicsAPI::Vulkan;
    }
    void open(wma::IWindowManager &window, AuraSettings &settings, const JobSystem *jobs) override;
    void close() noexcept override;
    [[nodiscard]] const gpu::GpuLimits &limits() const noexcept override
    {
        return _limits;
    }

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
        return *_frames[_slot].arena;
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

#ifdef AURA_PROFILE_FRAME
    [[nodiscard]] GpuTimingStats timing() const noexcept override
    {
        return _timestamps.stats();
    }
#endif
#ifdef AURA_ENABLE_DEBUG_MODE
    [[nodiscard]] const IGpuDebugSource *debugSource() const noexcept override
    {
        return &_debugMetrics;
    }
#endif

  private:
    struct IndexBuffer
    {
        AllocatedBuffer memory;
        VkIndexType type = VK_INDEX_TYPE_UINT32;
    };
    struct Target
    {
        TextureHandle picture;
        AllocatedImage depth; //!< The depth beside a colour; empty without one and for a depth map.
        VkImageView depthView = VK_NULL_HANDLE;
        VkExtent2D extent{};
        PassFormats formats;
    };
    struct Buffer
    {
        AllocatedBuffer memory; //!< Device-local: the CPU reaches it through the upload batch.
        usize bytes = 0;
        VkDescriptorSet instances = VK_NULL_HANDLE; //!< As drawSceneIndirect()'s instances; made on first use.
    };
    using Sets = gpu::BindingCache<VkDescriptorSet>;
    struct Kernel
    {
        SetLayoutObject bufferLayout;
        PipelineLayoutObject layout;
        PipelineObject pipeline;
        Sets sets;
    };
    struct Pipeline
    {
        PipelineRecipe recipe;
        ShaderModuleObject vertex;
        ShaderModuleObject fragment;
        SetLayoutObject textureLayout;
        SetLayoutObject bufferLayout;
        PipelineLayoutObject layout;
        gpu::PerPass<PassFormats, PipelineObject> variants;
        Sets textureSets;
        Sets bufferSets;
    };

    //! The ways an arena block is bound, each a descriptor set with dynamic offsets but Instances.
    enum class BlockUse : u8
    {
        Frame,
        Instances,
        Constants,
        KernelConstants,
        Count,
    };
    struct Block;

    //! What is rewritten every frame, once per frame in flight.
    struct Frame
    {
        VkCommandBuffer commands = VK_NULL_HANDLE;
        std::unique_ptr<gpu::FrameArena> arena;
        std::vector<VkDescriptorPools> retired; //!< Sets this frame may still read, replaced since.
    };

    //! What a pass draws into: one colour and one depth attachment at most, either optional.
    struct Pass
    {
        PassFormats formats{};
        VkExtent2D extent{};
        VkImage colour = VK_NULL_HANDLE; //!< The image that ends up with the picture.
        VkImageView colourView = VK_NULL_HANDLE;
        VkImage multisampled = VK_NULL_HANDLE; //!< Drawn into instead, then resolved to colour; null without MSAA.
        VkImageView multisampledView = VK_NULL_HANDLE;
        VkImage depth = VK_NULL_HANDLE;
        VkImageView depthView = VK_NULL_HANDLE;
        //! The use the pass finds its picture in and leaves it in: Present for the window, Sampled for a target. It is
        //! the colour image's, or the depth image's where there is no colour.
        ImageUse rest = ImageUse::Sampled;
    };

    //! What every draw of a drawScene() call shares.
    struct SceneSets
    {
        VkDescriptorSet frame = VK_NULL_HANDLE;
        u32 camera = 0;
        u32 lighting = 0;
        VkDescriptorSet instances = VK_NULL_HANDLE;
    };

    void _openDevice(AuraSettings &settings);
    void _openResources(AuraSettings &settings);
    [[nodiscard]] gpu::GpuLimits _queryLimits() const;
    void _createSurface();
    //! The window's details with the size swapped for the framebuffer's: what the swapchain is sized from.
    [[nodiscard]] wma::WindowDetails _drawableDetails() const;
    [[nodiscard]] bool _swapchainMatchesSurface();
    void _createSwapchain();

    //! The pass on @p target, or on the window's acquired image when it is null.
    [[nodiscard]] Pass _passOn(const Target *target) const;
    //! Opens another buffer for what follows in this pass: the frame's own, or with PassContents::Secondary a secondary
    //! one that _closeSecondary() queues for endPass().
    void _openSecondary();
    void _closeSecondary();

    [[nodiscard]] std::unique_ptr<gpu::ArenaBlock> _createBlock(usize bytes);
    //! Makes what the CPU wrote to @p arena visible to the GPU.
    void _flush(const gpu::FrameArena &arena) const;
    [[nodiscard]] VkDescriptorSet _blockSet(gpu::ArenaBlock &block, BlockUse use) const;
    [[nodiscard]] static VkBuffer _blockBuffer(const gpu::ArenaBlock &block) noexcept;
    //! Runs @p create, turning the AuraException an allocation that failed throws into a logged false.
    template <typename Create> [[nodiscard]] bool _created(const char *what, usize bytes, Create &&create);
    //! Something destroy() took out of use; its destructor frees it. A type of its own rather than a
    //! std::move_only_function, which the Android NDK's libc++ lacks, while std::function cannot hold what is moved in.
    struct Grave
    {
        virtual ~Grave() = default;
    };
    template <typename Free> struct GraveOf final : Grave
    {
        explicit GraveOf(Free free) : free(std::move(free))
        {
        }
        ~GraveOf() override
        {
            free();
        }
        GraveOf(const GraveOf &) = delete;
        GraveOf &operator=(const GraveOf &) = delete;
        GraveOf(GraveOf &&) = delete;
        GraveOf &operator=(GraveOf &&) = delete;
        Free free;
    };
    //! Runs @p free once the GPU has finished every frame submitted so far and the one being recorded: it is stamped
    //! with the next frame's submission and run by the first beginFrame() that finds the timeline past it.
    template <typename Free> void _bury(Free free)
    {
        _dying.push_back(std::make_unique<GraveOf<Free>>(std::move(free)));
    }
    //! Runs what the timeline is past @p reached for.
    void _sweep(u64 reached);
    //! Drops every cached descriptor set that may name a destroyed texture or buffer.
    void _retireBindingSets();
    //! Records a copy of @p bytes into @p buffer at @p offset into the upload batch.
    void _copyIn(VkBuffer buffer, usize offset, std::span<const std::byte> bytes);
    //! @p buffers at bindings 0 and up as @p type; each shows at most @p maxBytes.
    [[nodiscard]] VkDescriptorSet _bufferSet(Sets &cache, VkDescriptorSetLayout layout, VkDescriptorType type,
                                             std::span<const BufferHandle> buffers, VkDeviceSize maxBytes);
    [[nodiscard]] VkDescriptorSet _customTextures(Pipeline &pipeline, std::span<const TextureHandle> textures);
    //! @p pipeline for passes of @p formats, built the first time; null when the driver rejected it.
    [[nodiscard]] VkPipeline _variant(Pipeline &pipeline, const PassFormats &formats);

    //! The scene pipeline and its sets, then @p draws, each with its own geometry and surface. On any thread.
    void _bindScene(VkPassRecorder &pass, const SceneSets &sets) const;
    void _bindGeometry(VkPassRecorder &pass, const gpu::SceneDraw &draw) const;
    //! What drawBatch() and drawQuads() share: everything but the index buffer, with @p vertices bound at 0.
    void _bindBatch(VkPipeline pipeline, const glm::mat4 &transform, TextureHandle texture,
                    const gpu::ArenaBlock &vertices);
    void _recordScene(VkPassRecorder &pass, const SceneSets &sets, std::span<const gpu::SceneDraw> draws) const;
    //! The same from @p chunks secondary buffers recorded at once, replayed in order.
    void _recordSceneThreaded(const SceneSets &sets, std::span<const gpu::SceneDraw> draws, usize chunks);

    wma::IWindowManager *_window = nullptr;
    const JobSystem *_jobs = nullptr;
    gpu::GpuLimits _limits;
    VSyncMode _presentMode = VSyncMode::Fifo; //!< The present.mode setting, as open() found it.
    usize _minDrawsToThread = 0;
    usize _minDrawsPerChunk = 1;
    /**
     * Where a pass' commands go. A secondary buffer costs an allocation, a begin, an end and an execute, and on tilers
     * more than that, so only workers record into them where the device lets a pass mix the two.
     * https://docs.vulkan.org/samples/latest/samples/performance/command_buffer_usage/README.html
     */
    enum class PassContents : u8
    {
        Inline,    //!< No workers: everything in the frame's own buffer.
        Mixed,     //!< VK_KHR_maintenance7: inline, with the workers' secondary buffers executed where they were made.
        Secondary, //!< Workers but no maintenance7: everything in secondary buffers, as a pass cannot mix them.
    };
    PassContents _contents = PassContents::Secondary;

    //! In the order they are made; close() takes them down in the opposite one.
    std::unique_ptr<VkInstanceManager> _instance;
    std::unique_ptr<VkDeviceManager> _deviceManager;
    std::unique_ptr<VkSurfaceManager> _surface;
    std::unique_ptr<VulkanMemoryManager> _memory;
    VkDevice _device = VK_NULL_HANDLE;
    u32 _queueFamily = 0;
    std::unique_ptr<VkTimelineQueue> _queue;
    std::unique_ptr<VkFrameSync> _frameSync;
    std::unique_ptr<VkCommandManager> _commands;
    std::unique_ptr<VkUploadQueue> _uploads;
    std::unique_ptr<VkBindlessTable> _table;
    std::unique_ptr<VkTextureStore> _textures;
    std::unique_ptr<VkPipelineCacheFile> _pipelineCache;
    std::unique_ptr<VkPipelines> _pipelines;
    SetLayoutObject _constantLayout;       //!< Set 2 of a pipeline of your own, and
    SetLayoutObject _kernelConstantLayout; //!< set 1 of a kernel.
    std::unique_ptr<VkDescriptorPools> _bufferSets;
    std::unique_ptr<VkDescriptorPools> _textureSets; //!< Apart, as a resized target makes every one of them stale.

    std::unique_ptr<VkSwapChainManager> _swapchain;
    std::unique_ptr<VkWindowAttachments> _windowAttachments;
    PassFormats _windowFormats;
    glm::uvec2 _windowSize{0};
    u32 _image = 0; //!< Of the swapchain, acquired for this frame.

    gpu::HandleTable<VertexBufferHandle, AllocatedBuffer> _vertexBuffers;
    gpu::HandleTable<IndexBufferHandle, IndexBuffer> _indexBuffers;
    gpu::HandleTable<RenderTargetHandle, Target> _targets;
    gpu::HandleTable<BufferHandle, Buffer> _buffers;
    gpu::HandleTable<ComputeHandle, Kernel> _kernels;
    gpu::HandleTable<PipelineHandle, Pipeline> _customPipelines;

    std::vector<std::unique_ptr<Grave>> _dying; //!< Destroyed since the last frame was submitted.
    //! (timeline value, grave) in submission order: what destroy() took out of use, waiting for the GPU.
    std::deque<std::pair<u64, std::unique_ptr<Grave>>> _graveyard;

    std::vector<Frame> _frames;
    u32 _slot = 0; //!< The frame being recorded, or recorded next.
    Pass _pass;
    const VkPipelines::Set *_passPipelines = nullptr;
    VkPassRecorder _recorder;                  //!< What draws on this thread go into.
    std::vector<VkCommandBuffer> _secondaries; //!< This pass', in drawing order.

#ifdef AURA_PROFILE_FRAME
    VkTimestampQuery _timestamps;
    bool _timed = false;             //!< This frame writes them.
    bool _timestampsMissing = false; //!< The device cannot on this queue; stops a retry every frame.
#endif
#ifdef AURA_ENABLE_DEBUG_MODE
    VkDebugMetrics _debugMetrics;
#endif
};

} // namespace vk
} // namespace aura3d

#endif // VULKANBACKEND_H
