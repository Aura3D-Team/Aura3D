#ifndef VKTEXTURESTORE_H
#define VKTEXTURESTORE_H

#pragma once

#include <cstddef>
#include <span>
#include <vector>

#include "aura/Renderer/Gpu/GpuTypes.h"
#include "aura/Renderer/Vulkan/VkAura/VkDescriptors/VkDescriptors.h"
#include "aura/Renderer/Vulkan/VkAura/VkUploadQueue/VkUploadQueue.h"

namespace aura3d
{
namespace vk
{

[[nodiscard]] VkFormat nativeFormat(TextureFormat format) noexcept;

/**
 * @class VkTextureStore
 * @brief Every image behind a TextureHandle, the samplers they share, and mipmap generation.
 *
 * Between passes each one rests in SHADER_READ_ONLY_OPTIMAL, so any draw may sample any of them, and has its slot in
 * the VkBindlessTable. Copies into them are batched by VkUploadQueue.
 * https://docs.vulkan.org/tutorial/latest/06_Texture_mapping/00_Images.html
 */
class VkTextureStore
{
  public:
    struct Entry
    {
        AllocatedImage image{};
        VkImageView view = VK_NULL_HANDLE;  //!< Every level.
        VkSampler sampler = VK_NULL_HANDLE; //!< Shared: see _samplerFor().
        u32 reference = 0;                  //!< How bindless.wgsl finds both.
        glm::uvec2 size{0};
        TextureFormat format = TextureFormat::Rgba8Unorm;
    };

    /// @p maxAnisotropy is what samplers are clamped to, 1 where the device has no anisotropic filtering.
    VkTextureStore(VulkanMemoryManager &memory, VkUploadQueue &uploads, VkTimelineQueue &queue, VkBindlessTable &table,
                   VkDevice device, f32 maxAnisotropy);
    ~VkTextureStore();

    VkTextureStore(const VkTextureStore &) = delete;
    VkTextureStore &operator=(const VkTextureStore &) = delete;

    /// The texture at @p handle. @p pixels is level 0, tightly packed; empty leaves it transparent black, or a depth
    /// map far.
    [[nodiscard]] bool create(TextureHandle handle, const TextureDesc &desc, std::span<const std::byte> pixels);
    /// What a pass draws into and a shader then samples, clamped: a new texture, or new storage for an existing one,
    /// which the GPU must be done with. It starts as create() without pixels leaves it.
    [[nodiscard]] bool createAttachment(TextureHandle handle, glm::uvec2 size, TextureFormat format);
    /// Goes out with the next frame submitted, ahead of its draws.
    void write(TextureHandle handle, glm::uvec2 at, glm::uvec2 size, std::span<const std::byte> texels);
    /// Level 0 of an attachment, after every frame submitted so far.
    [[nodiscard]] bool read(TextureHandle handle, std::span<std::byte> texels);

    /// Takes @p handle's texture out of the store, for free() once the GPU is done with it. Its bindless slot keeps
    /// the old view until a new texture takes the slot: partially bound, it is never read.
    /// https://docs.vulkan.org/spec/latest/chapters/features.html#features-descriptorBindingPartiallyBound
    [[nodiscard]] Entry take(TextureHandle handle);
    /// Destroys what take() returned.
    void free(Entry &entry) noexcept;
    /// @p handle's texture, which must exist.
    [[nodiscard]] const Entry &operator[](TextureHandle handle) const noexcept
    {
        return _entries[handle];
    }

  private:
    struct Sampler
    {
        SamplerDesc desc;
        VkSampler sampler = VK_NULL_HANDLE;
        u32 slot = 0; //!< In the bindless table.
    };

    //! create() and createAttachment(): the image, its first contents, and @p handle for both.
    [[nodiscard]] bool _make(TextureHandle handle, const TextureDesc &desc, VkImageUsageFlags usage,
                             std::span<const std::byte> pixels);
    /**
     * @brief The sampler for @p desc, created the first time it is asked for.
     *
     * Shared rather than one per texture: a device may allow as few as 4000 in all, fewer than there are textures.
     * https://docs.vulkan.org/spec/latest/chapters/limits.html#limits-maxSamplerAllocationCount
     */
    [[nodiscard]] const Sampler &_samplerFor(const SamplerDesc &desc);
    [[nodiscard]] bool _canGenerateMips(VkFormat format) const;
    void _destroy(Entry &entry) noexcept;

    VulkanMemoryManager &_memory;
    VkUploadQueue &_uploads;
    VkTimelineQueue &_queue;
    VkBindlessTable &_table;
    VkDevice _device;
    f32 _maxAnisotropy;
    gpu::HandleTable<TextureHandle, Entry> _entries;
    std::vector<Sampler> _samplers;
};

} // namespace vk
} // namespace aura3d

#endif // VKTEXTURESTORE_H
