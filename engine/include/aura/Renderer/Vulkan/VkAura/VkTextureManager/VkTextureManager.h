#ifndef VKTEXTUREMANAGER_H
#define VKTEXTUREMANAGER_H

#pragma once

#include <cstddef>
#include <span>
#include <utility>
#include <vector>

#include "aura/Renderer/Texture.h"
#include "aura/Renderer/Vulkan/VkAura/VkUploadQueue/VkUploadQueue.h"
#include "aura/aura.h"

namespace aura3d
{
namespace vk
{

/**
 * @class VkTextureManager
 * @brief Every sampled image: textures, atlases and the colour or depth of render targets.
 *
 * Between passes each one rests in SHADER_READ_ONLY_OPTIMAL, so any draw may sample any of them. Copies into them are
 * batched by VkUploadQueue. Texture guidance:
 * https://docs.vulkan.org/tutorial/latest/06_Texture_mapping/00_Images.html
 */
class VkTextureManager
{
  public:
    /**
     * @struct TextureData
     * @brief Contains all resources associated with a texture
     *
     * Holds Vulkan handles and metadata for a complete texture
     * including the image, memory allocation, view, and sampler.
     */
    //! Dense 1-based identifier issued by the create* methods; 0 means "none".
    using TextureId = u32;
    static constexpr TextureId kInvalidTextureId = 0;

    struct TextureData
    {
        AllocatedImage image{};
        VkImageView view = VK_NULL_HANDLE;
        VkSampler sampler = VK_NULL_HANDLE; //!< Shared: see samplerFor().
        u32 width = 0;
        u32 height = 0;
        VkFormat format = VK_FORMAT_UNDEFINED;
        u32 bytesPerTexel = 0;
        u32 mipLevels = 1;
        bool attachment = false; //! A render target's colour: drawn by the GPU, never updated from the CPU.
    };

    //! @p maxAnisotropy: what samplers are clamped to, 1 where the device has no anisotropic filtering.
    VkTextureManager(VulkanMemoryManager &memory, VkUploadQueue &uploads, VkTimelineQueue &queue, VkDevice device,
                     f32 maxAnisotropy);

    ~VkTextureManager();

    VkTextureManager(const VkTextureManager &) = delete;
    VkTextureManager &operator=(const VkTextureManager &) = delete;

    /**
     * @brief Creates a 1x1 solid color texture
     *
     * @param r Red component (0-255)
     * @param g Green component (0-255)
     * @param b Blue component (0-255)
     * @param a Alpha component (0-255, default 255)
     * @return Id of the new texture, or kInvalidTextureId on failure.
     */
    TextureId createSolidColorTexture(u8 r, u8 g, u8 b, u8 a = 255);

    /**
     * @brief Uploads arbitrary RGBA8 pixel data through a staging buffer.
     *
     * The general upload path: createSolidColorTexture() is a 1x1 case of it.
     *
     * @param rgba Tightly packed @p width * @p height * 4 bytes, RGBA order.
     * @param width Texture width in pixels.
     * @param height Texture height in pixels.
     * @return Id of the new texture, or kInvalidTextureId when the input is empty.
     */
    TextureId createTextureFromPixels(const u8 *rgba, u32 width, u32 height);

    /**
     * @brief Allocates an empty texture whose texels are written later by
     *        updateRegion().
     *
     * Records a clear to transparent black and a transition to
     * SHADER_READ_ONLY_OPTIMAL. Because the VkImage, view and sampler never
     * change afterwards, the descriptor sets pointing at it stay valid for the
     * texture's whole life -- which is what makes an atlas that keeps growing
     * affordable on this backend.
     *
     * @param width Texture width in pixels.
     * @param height Texture height in pixels.
     * @return Id of the new texture, or kInvalidTextureId on failure.
     */
    TextureId createDynamicTexture(u32 width, u32 height);

    //! Linear R8 coverage, sampled as white RGB with coverage in alpha.
    TextureId createCoverageTexture(u32 width, u32 height);

    /// @p desc's format, sampler and, when the format can be blitted with linear filtering, mip chain;
    /// a format that cannot keeps one level. @p pixels is level 0, tightly packed.
    TextureId createTexture(const TextureDesc &desc, std::span<const std::byte> pixels);

    /// A render target's colour image, left SHADER_READ_ONLY_OPTIMAL between passes, sampled clamped.
    /// A valid @p replace is destroyed and its id reused (a resized target keeps its handle); the GPU must be done
    /// with it and its uploads submitted.
    TextureId createAttachment(u32 width, u32 height, TextureFormat format, TextureId replace = kInvalidTextureId);

    /// A depth image to render into and then sample, as a shadow atlas is: nearest, clamped. A valid @p replace is
    /// destroyed and its id reused, so a resized atlas keeps its handle and bindless slot; the GPU must be done with
    /// it.
    TextureId createDepthAttachment(u32 width, u32 height, VkFormat format, TextureId replace = kInvalidTextureId);

    /// Level 0 as RGBA8 rows, top first. Blocks until every frame submitted so far, and the copy, are done.
    bool readPixels(TextureId id, std::span<u8> rgba);

    /**
     * @brief Uploads RGBA8 texels into a sub-rectangle of an existing texture.
     *
     * Stages through a host-visible buffer and copies only the named rectangle,
     * transitioning the image to TRANSFER_DST and back around the copy.
     * Every patch of a frame goes out with that frame's submission.
     *
     * @param id Identifier of the texture to update.
     * @param x Left edge of the destination rectangle, in pixels.
     * @param y Top edge of the destination rectangle, in pixels.
     * @param width Rectangle width in pixels.
     * @param height Rectangle height in pixels.
     * @param rgba Tightly packed @p width * @p height * 4 bytes.
     */
    void updateRegion(TextureId id, u32 x, u32 y, u32 width, u32 height, const u8 *rgba);
    void updateCoverageRegion(TextureId id, u32 x, u32 y, u32 width, u32 height, const u8 *coverage);

    /**
     * @brief Retrieves a texture by id.
     *
     * Ids are dense and allocated sequentially by the create* methods, so this
     * is a bounds check and an indexed load -- no hashing, and nothing to
     * allocate at the call site. It is called on the per-frame descriptor
     * path, which is why it is not keyed by a string name.
     *
     * @param id The identifier of the texture to retrieve.
     * @return Pointer to the texture data, or nullptr if @p id was never issued.
     */
    [[nodiscard]] const TextureData *getTexture(TextureId id) const noexcept;

    //! Number of ids issued so far; valid ids are [1, textureCount()].
    [[nodiscard]] u32 textureCount() const noexcept
    {
        return static_cast<u32>(_textures.size());
    }

  private:
    TextureId createTexture(u32 width, u32 height, VkFormat format, const void *pixels = nullptr, u32 mipLevels = 1,
                            const SamplerDesc &sampler = {}, VkImageUsageFlags extraUsage = 0,
                            TextureId replace = kInvalidTextureId);
    //! Puts @p texture in @p replace's slot, destroying what was there, or in a new one.
    TextureId store(const TextureData &texture, TextureId replace);
    /**
     * @brief The sampler for @p desc, created the first time it is asked for.
     *
     * Shared rather than one per texture: a device may allow as few as 4000 samplers in all, fewer than the bindless
     * table has slots. https://docs.vulkan.org/spec/latest/chapters/limits.html#limits-maxSamplerAllocationCount
     */
    [[nodiscard]] VkSampler samplerFor(const SamplerDesc &desc);
    //! Blits level 0 down the chain, leaving every level sampled.
    //! https://docs.vulkan.org/tutorial/latest/09_Generating_Mipmaps.html
    static void recordMipChain(VkCommandBuffer cmd, VkImage image, u32 width, u32 height, u32 mipLevels);
    static void recordRegionCopy(VkCommandBuffer cmd, const VkUploadQueue::Staged &source, VkImage image, u32 x, u32 y,
                                 u32 width, u32 height);
    [[nodiscard]] bool canGenerateMips(VkFormat format) const;
    void updateRegion(TextureId id, u32 x, u32 y, u32 width, u32 height, const u8 *pixels, VkFormat format);

    //! Destroys the image, view and allocation of @p texture; its sampler is shared.
    void destroyTextureData(TextureData &texture) noexcept;

    VulkanMemoryManager &_memory;
    VkUploadQueue &_uploads;
    VkTimelineQueue &_queue;
    VkDevice _device;
    f32 _maxAnisotropy;
    //! Dense, id-indexed (id - 1). Textures are never individually removed, so ids stay stable for the manager's
    //! lifetime and no free-list or generation counter is needed.
    std::vector<TextureData> _textures;
    std::vector<std::pair<SamplerDesc, VkSampler>> _samplers;
};

} // namespace vk
} // namespace aura3d

#endif
