#include "aura/Renderer/Vulkan/VkAura/VkTextureStore/VkTextureStore.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

#include "aura/Core/AuraException/AuraException.h"
#include "aura/Renderer/Vulkan/VkAura/VkBarrier/VkBarrier.h"
#include "aura/Renderer/Vulkan/VkAura/VkWindowAttachments/VkWindowAttachments.h"

namespace aura3d
{
namespace vk
{

namespace
{

//! Coverage samples as white with the coverage in alpha, which is what glyphs are drawn with.
constexpr VkComponentMapping kCoverageSwizzle{VK_COMPONENT_SWIZZLE_ONE, VK_COMPONENT_SWIZZLE_ONE,
                                              VK_COMPONENT_SWIZZLE_ONE, VK_COMPONENT_SWIZZLE_R};

[[nodiscard]] VkImageAspectFlags aspectOf(TextureFormat format) noexcept
{
    return static_cast<VkImageAspectFlags>(format == TextureFormat::Depth ? VK_IMAGE_ASPECT_DEPTH_BIT
                                                                          : VK_IMAGE_ASPECT_COLOR_BIT);
}

[[nodiscard]] VkFilter nativeFilter(TextureFilter filter) noexcept
{
    return filter == TextureFilter::Nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
}

[[nodiscard]] VkSamplerAddressMode nativeWrap(TextureWrap wrap) noexcept
{
    switch (wrap)
    {
    case TextureWrap::Repeat:
        return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    case TextureWrap::MirroredRepeat:
        return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case TextureWrap::ClampToEdge:
        return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }
    return VK_SAMPLER_ADDRESS_MODE_REPEAT;
}

//! bufferRowLength stays 0: rows are tightly packed at the region's own width.
[[nodiscard]] VkBufferImageCopy regionCopy(VkDeviceSize bufferOffset, glm::uvec2 at, glm::uvec2 size) noexcept
{
    return {.bufferOffset = bufferOffset,
            .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
            .imageOffset = {static_cast<i32>(at.x), static_cast<i32>(at.y), 0},
            .imageExtent = {size.x, size.y, 1}};
}

//! An image in TRANSFER_DST as transparent black, or as far as depth goes. The GPU clears, so an atlas stages nothing.
void recordClear(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect)
{
    const VkImageSubresourceRange range{aspect, 0, 1, 0, 1};
    if (aspect == VK_IMAGE_ASPECT_DEPTH_BIT)
    {
        constexpr VkClearDepthStencilValue kFar{1.0f, 0};
        vkCmdClearDepthStencilImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &kFar, 1, &range);
        return;
    }
    constexpr VkClearColorValue kTransparentBlack{};
    vkCmdClearColorImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &kTransparentBlack, 1, &range);
}

//! Blits level 0 down the chain, leaving every level sampled.
//! https://docs.vulkan.org/tutorial/latest/09_Generating_Mipmaps.html
void recordMipChain(VkCommandBuffer cmd, VkImage image, glm::uvec2 size, u32 levels)
{
    glm::ivec2 source{size};
    for (u32 level = 1; level < levels; ++level)
    {
        const glm::ivec2 target = glm::max(source / 2, glm::ivec2{1});
        recordTransition(
            cmd, {.image = image, .from = ImageUse::TransferDst, .to = ImageUse::TransferSrc, .baseMip = level - 1});
        const VkImageBlit blit{
            .srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, 1},
            .srcOffsets = {{0, 0, 0}, {source.x, source.y, 1}},
            .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1},
            .dstOffsets = {{0, 0, 0}, {target.x, target.y, 1}},
        };
        vkCmdBlitImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                       &blit, VK_FILTER_LINEAR);
        source = target;
    }
    //! Every level but the last ended as a blit source. Moved together, once, rather than one wait per level.
    const std::array toSampled{
        ImageTransition{
            .image = image, .from = ImageUse::TransferSrc, .to = ImageUse::Sampled, .mipLevels = levels - 1},
        ImageTransition{.image = image, .from = ImageUse::TransferDst, .to = ImageUse::Sampled, .baseMip = levels - 1}};
    recordTransitions(cmd, toSampled);
}

} // namespace

VkFormat nativeFormat(TextureFormat format) noexcept
{
    switch (format)
    {
    case TextureFormat::Rgba8Unorm:
        return VK_FORMAT_R8G8B8A8_UNORM;
    case TextureFormat::Rgba8Srgb:
        return VK_FORMAT_R8G8B8A8_SRGB;
    case TextureFormat::Rgba16Float:
        return VK_FORMAT_R16G16B16A16_SFLOAT;
    case TextureFormat::Depth:
        return kDepthFormat;
    case TextureFormat::Coverage8:
        return VK_FORMAT_R8_UNORM;
    }
    return VK_FORMAT_R8G8B8A8_UNORM;
}

VkTextureStore::VkTextureStore(VulkanMemoryManager &memory, VkUploadQueue &uploads, VkTimelineQueue &queue,
                               VkBindlessTable &table, VkDevice device, f32 maxAnisotropy)
    : _memory(memory), _uploads(uploads), _queue(queue), _table(table), _device(device), _maxAnisotropy(maxAnisotropy)
{
}

VkTextureStore::~VkTextureStore()
{
    for (Entry &entry : _entries)
        _destroy(entry);
    for (const Sampler &sampler : _samplers)
        vkDestroySampler(_device, sampler.sampler, nullptr);
}

void VkTextureStore::_destroy(Entry &entry) noexcept
{
    vkDestroyImageView(_device, entry.view, nullptr);
    _memory.destroyImage(entry.image);
    entry = {};
}

bool VkTextureStore::create(TextureHandle handle, const TextureDesc &desc, std::span<const std::byte> pixels)
{
    if (desc.format == TextureFormat::Depth)
        return createAttachment(handle, {desc.width, desc.height}, desc.format);
    return _make(handle, desc, 0, pixels);
}

VkTextureStore::Entry VkTextureStore::take(TextureHandle handle)
{
    Entry entry = std::exchange(_entries[handle], Entry{});
    _entries.remove(handle);
    return entry;
}

void VkTextureStore::free(Entry &entry) noexcept
{
    _destroy(entry);
}

bool VkTextureStore::createAttachment(TextureHandle handle, glm::uvec2 size, TextureFormat format)
{
    const bool depth = format == TextureFormat::Depth;
    // NOLINTBEGIN(bugprone-signed-bitwise): Vulkan flag bits are C enums.
    const VkImageUsageFlags usage =
        depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
              : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    // NOLINTEND(bugprone-signed-bitwise)
    return _make(handle,
                 {.width = size.x,
                  .height = size.y,
                  .format = format,
                  .mipmaps = false,
                  .sampler = depth ? gpu::kDepthMapSampler : gpu::kTargetSampler},
                 usage, {});
}

bool VkTextureStore::_make(TextureHandle handle, const TextureDesc &desc, VkImageUsageFlags usage,
                           std::span<const std::byte> pixels)
{
    const VkFormat format = nativeFormat(desc.format);
    const VkImageAspectFlags aspect = aspectOf(desc.format);
    u32 levels = desc.mipmaps ? mipLevelCount(desc.width, desc.height) : 1u;
    if (levels > 1 && !_canGenerateMips(format))
    {
        INK_WARN << "VkTextureStore: this device cannot blit VkFormat " << format
                 << " with a filter; keeping one mip level";
        levels = 1;
    }
    // NOLINTNEXTLINE(bugprone-signed-bitwise): Vulkan flag bits are C enums.
    usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (levels > 1)
        usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

    Entry entry{.size = {desc.width, desc.height}, .format = desc.format};
    VkUploadQueue::Staged source;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    try
    {
        entry.image =
            _memory.createImage2D(format, {desc.width, desc.height}, VK_SAMPLE_COUNT_1_BIT, usage, levels);
        entry.view = createImageView(_device, entry.image.image, format, aspect, levels,
                                     desc.format == TextureFormat::Coverage8 ? kCoverageSwizzle : VkComponentMapping{});
        const Sampler &sampler = _samplerFor(desc.sampler);
        entry.sampler = sampler.sampler;
        entry.reference = (handle.slot() - 1) | sampler.slot << 16U;
        if (!pixels.empty())
            source = _uploads.stage(pixels);
        cmd = _uploads.commands();
    }
    catch (const AuraException &error)
    {
        //! Nothing recorded names the image yet.
        INK_ERROR << "VkTextureStore: no memory for a texture of " << desc.width << "x" << desc.height << ": "
                  << error.what();
        _destroy(entry);
        return false;
    }

    const VkImage image = entry.image.image;
    recordTransition(cmd, {.image = image,
                           .from = ImageUse::None,
                           .to = ImageUse::TransferDst,
                           .aspect = aspect,
                           .mipLevels = levels});
    if (pixels.empty())
        recordClear(cmd, image, aspect);
    else
    {
        const VkBufferImageCopy region = regionCopy(source.offset, glm::uvec2{0}, entry.size);
        vkCmdCopyBufferToImage(cmd, source.buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    }
    if (levels > 1)
        recordMipChain(cmd, image, entry.size, levels);
    else
        recordTransition(
            cmd, {.image = image, .from = ImageUse::TransferDst, .to = ImageUse::Sampled, .aspect = aspect});

    _table.setTexture(handle.slot() - 1, entry.view);
    if (Entry *existing = _entries.find(handle))
    {
        _destroy(*existing);
        *existing = entry;
    }
    else
        _entries.put(handle, entry);
    return true;
}

bool VkTextureStore::_canGenerateMips(VkFormat format) const
{
    VmaAllocatorInfo allocator{};
    vmaGetAllocatorInfo(_memory.getAllocator(), &allocator);
    VkFormatProperties properties{};
    vkGetPhysicalDeviceFormatProperties(allocator.physicalDevice, format, &properties);
    // NOLINTNEXTLINE(bugprone-signed-bitwise): Vulkan flag bits are C enums.
    constexpr VkFormatFeatureFlags kNeeded = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
                                             VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    return (properties.optimalTilingFeatures & kNeeded) == kNeeded;
}

void VkTextureStore::write(TextureHandle handle, glm::uvec2 at, glm::uvec2 size, std::span<const std::byte> texels)
{
    const VkUploadQueue::Staged source = _uploads.stage(texels);
    VkCommandBuffer cmd = _uploads.commands();
    const VkImage image = _entries[handle].image.image;
    const VkBufferImageCopy region = regionCopy(source.offset, at, size);
    recordTransition(cmd, {.image = image, .from = ImageUse::Sampled, .to = ImageUse::TransferDst});
    vkCmdCopyBufferToImage(cmd, source.buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    recordTransition(cmd, {.image = image, .from = ImageUse::TransferDst, .to = ImageUse::Sampled});
}

bool VkTextureStore::read(TextureHandle handle, std::span<std::byte> texels)
{
    const Entry &entry = _entries[handle];
    AllocatedBuffer readback = _memory.createBuffer(
        texels.size(), VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE, VMA_MEMORY_USAGE_AUTO,
        VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
    INK_DEFER
    {
        _memory.destroyBuffer(readback);
    };

    //! After the uploads already in the batch, and after every frame submitted so far.
    VkCommandBuffer cmd = _uploads.commands();
    const VkImage image = entry.image.image;
    const VkBufferImageCopy region = regionCopy(0, glm::uvec2{0}, entry.size);
    recordTransition(cmd, {.image = image, .from = ImageUse::Sampled, .to = ImageUse::TransferSrc});
    vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
    recordTransition(cmd, {.image = image, .from = ImageUse::TransferSrc, .to = ImageUse::Sampled});
    recordMemoryBarrier(cmd, {VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT},
                        {VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT});
    _uploads.flush();
    _queue.waitSubmitted();
    VK_RESULT_CHECK(vmaInvalidateAllocation(_memory.getAllocator(), readback.allocation, 0, VK_WHOLE_SIZE));
    std::memcpy(texels.data(), readback.mappedData, texels.size());
    return true;
}

const VkTextureStore::Sampler &VkTextureStore::_samplerFor(const SamplerDesc &desc)
{
    if (const auto existing = std::ranges::find(_samplers, desc, &Sampler::desc); existing != _samplers.end())
        return *existing;

    const f32 anisotropy = std::clamp(desc.maxAnisotropy, 1.0f, _maxAnisotropy);
    const VkSamplerCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = nativeFilter(desc.magFilter),
        .minFilter = nativeFilter(desc.minFilter),
        .mipmapMode =
            desc.mipFilter == TextureFilter::Nearest ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR,
        .addressModeU = nativeWrap(desc.wrapU),
        .addressModeV = nativeWrap(desc.wrapV),
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .anisotropyEnable = anisotropy > 1.0f ? VK_TRUE : VK_FALSE,
        .maxAnisotropy = anisotropy,
        .compareOp = VK_COMPARE_OP_ALWAYS,
        //! The view already limits a texture to the levels it has.
        .maxLod = VK_LOD_CLAMP_NONE,
        .borderColor = VK_BORDER_COLOR_INT_OPAQUE_BLACK,
    };
    _samplers.reserve(_samplers.size() + 1);
    VkSampler sampler = VK_NULL_HANDLE;
    VK_RESULT_CHECK(vkCreateSampler(_device, &info, nullptr, &sampler));
    return _samplers.emplace_back(desc, sampler, _table.addSampler(sampler));
}

} // namespace vk
} // namespace aura3d
