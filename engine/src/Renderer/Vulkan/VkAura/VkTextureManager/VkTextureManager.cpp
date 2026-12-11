#include "aura/Renderer/Vulkan/VkAura/VkTextureManager/VkTextureManager.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>

#include "aura/Core/AuraException/AuraException.h"
#include "aura/Renderer/Vulkan/VkAura/VkBarrier/VkBarrier.h"
#include "aura/Renderer/Vulkan/VkAura/VkWindowAttachments/VkWindowAttachments.h"

namespace aura3d
{
namespace vk
{
namespace
{
[[nodiscard]] VkDeviceSize textureByteSize(u32 width, u32 height, u32 bytesPerTexel) noexcept
{
    constexpr VkDeviceSize maxBytes =
        std::min<VkDeviceSize>(std::numeric_limits<VkDeviceSize>::max(), std::numeric_limits<usize>::max());
    if (width == 0 || height == 0 || bytesPerTexel == 0 || width > static_cast<u32>(std::numeric_limits<i32>::max()) ||
        height > static_cast<u32>(std::numeric_limits<i32>::max()) ||
        static_cast<VkDeviceSize>(width) > maxBytes / bytesPerTexel / height)
        return 0;
    return static_cast<VkDeviceSize>(width) * height * bytesPerTexel;
}
[[nodiscard]] VkFormat vulkanFormat(TextureFormat format) noexcept
{
    switch (format)
    {
    case TextureFormat::Rgba8Unorm:
        return VK_FORMAT_R8G8B8A8_UNORM;
    case TextureFormat::Rgba8Srgb:
        return VK_FORMAT_R8G8B8A8_SRGB;
    case TextureFormat::Rgba16Float:
        return VK_FORMAT_R16G16B16A16_SFLOAT;
    case TextureFormat::Depth: //! Never a colour image: createDepthAttachment() picks its own.
        break;
    }
    return VK_FORMAT_R8G8B8A8_UNORM;
}

[[nodiscard]] u32 formatBytes(VkFormat format) noexcept
{
    return format == VK_FORMAT_R8_UNORM ? 1u : format == VK_FORMAT_R16G16B16A16_SFLOAT ? 8u : 4u;
}

//! Coverage textures sample as white with the coverage in alpha, as the CPU-side RGBA they replace did.
constexpr VkComponentMapping kCoverageSwizzle{VK_COMPONENT_SWIZZLE_ONE, VK_COMPONENT_SWIZZLE_ONE,
                                              VK_COMPONENT_SWIZZLE_ONE, VK_COMPONENT_SWIZZLE_R};

constexpr SamplerDesc kClampedSampler{.wrapU = TextureWrap::ClampToEdge, .wrapV = TextureWrap::ClampToEdge};
constexpr SamplerDesc kDepthSampler{.magFilter = TextureFilter::Nearest,
                                    .minFilter = TextureFilter::Nearest,
                                    .mipFilter = TextureFilter::Nearest,
                                    .wrapU = TextureWrap::ClampToEdge,
                                    .wrapV = TextureWrap::ClampToEdge};

[[nodiscard]] VkFilter vulkanFilter(TextureFilter filter) noexcept
{
    return filter == TextureFilter::Nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
}

[[nodiscard]] VkSamplerAddressMode vulkanWrap(TextureWrap wrap) noexcept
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

} // namespace

VkTextureManager::VkTextureManager(VulkanMemoryManager &memory, VkUploadQueue &uploads, VkTimelineQueue &queue,
                                   VkDevice device, f32 maxAnisotropy)
    : _memory(memory), _uploads(uploads), _queue(queue), _device(device), _maxAnisotropy(maxAnisotropy)
{
}

VkTextureManager::~VkTextureManager()
{
    for (TextureData &texture : _textures)
        destroyTextureData(texture);
    for (const auto &[desc, sampler] : _samplers)
        vkDestroySampler(_device, sampler, nullptr);
}

void VkTextureManager::destroyTextureData(TextureData &texture) noexcept
{
    vkDestroyImageView(_device, texture.view, nullptr);
    _memory.destroyImage(texture.image);
    texture.view = VK_NULL_HANDLE;
}

VkTextureManager::TextureId VkTextureManager::createSolidColorTexture(u8 r, u8 g, u8 b, u8 a)
{
    const u8 pixel[4] = {r, g, b, a};
    return createTextureFromPixels(pixel, 1, 1);
}

VkTextureManager::TextureId VkTextureManager::createTextureFromPixels(const u8 *rgba, u32 width, u32 height)
{
    if (!rgba)
    {
        INK_ERROR << "VkTextureManager: refusing to upload an empty texture";
        return kInvalidTextureId;
    }
    return createTexture(width, height, VK_FORMAT_R8G8B8A8_UNORM, rgba);
}

VkTextureManager::TextureId VkTextureManager::createDynamicTexture(u32 width, u32 height)
{
    return createTexture(width, height, VK_FORMAT_R8G8B8A8_UNORM);
}

VkTextureManager::TextureId VkTextureManager::createCoverageTexture(u32 width, u32 height)
{
    return createTexture(width, height, VK_FORMAT_R8_UNORM);
}

VkTextureManager::TextureId VkTextureManager::createTexture(const TextureDesc &desc, std::span<const std::byte> pixels)
{
    const VkFormat format = vulkanFormat(desc.format);
    if (pixels.size() != textureByteSize(desc.width, desc.height, formatBytes(format)))
    {
        INK_ERROR << "VkTextureManager: createTexture pixels do not match the descriptor's size and format";
        return kInvalidTextureId;
    }
    u32 mipLevels = desc.mipmaps ? mipLevelCount(desc.width, desc.height) : 1u;
    if (mipLevels > 1 && !canGenerateMips(format))
    {
        INK_WARN << "VkTextureManager: this device cannot filter-blit format " << format << "; keeping one mip level";
        mipLevels = 1;
    }
    return createTexture(desc.width, desc.height, format, pixels.data(), mipLevels, desc.sampler);
}

bool VkTextureManager::canGenerateMips(VkFormat format) const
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

VkTextureManager::TextureId VkTextureManager::createAttachment(u32 width, u32 height, TextureFormat format,
                                                               TextureId replace)
{
    const TextureId id = createTexture(width, height, vulkanFormat(format), nullptr, 1, kClampedSampler,
                                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, replace);
    if (id != kInvalidTextureId)
        _textures[id - 1].attachment = true;
    return id;
}

VkTextureManager::TextureId VkTextureManager::createDepthAttachment(u32 width, u32 height, VkFormat format,
                                                                    TextureId replace)
{
    TextureData texture{};
    texture.width = width;
    texture.height = height;
    texture.format = format;
    texture.attachment = true;
    try
    {
        texture.image = _memory.createImage2D(format, {width, height}, VK_SAMPLE_COUNT_1_BIT,
                                              VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        texture.view = createImageView(_device, texture.image.image, format, VK_IMAGE_ASPECT_DEPTH_BIT);
        texture.sampler = samplerFor(kDepthSampler);
        //! Sampled before anything was drawn into it, the image is at least in the layout its descriptor names.
        recordTransition(_uploads.commands(), {.image = texture.image.image,
                                               .from = ImageUse::None,
                                               .to = ImageUse::Sampled,
                                               .aspect = VK_IMAGE_ASPECT_DEPTH_BIT});
        return store(texture, replace);
    }
    catch (...)
    {
        destroyTextureData(texture);
        throw;
    }
}

VkTextureManager::TextureId VkTextureManager::store(const TextureData &texture, TextureId replace)
{
    if (replace != kInvalidTextureId && replace <= _textures.size())
    {
        destroyTextureData(_textures[replace - 1]);
        _textures[replace - 1] = texture;
        return replace;
    }
    _textures.push_back(texture);
    return static_cast<TextureId>(_textures.size());
}

bool VkTextureManager::readPixels(TextureId id, std::span<u8> rgba)
{
    const TextureData *texture = getTexture(id);
    if (!texture || !texture->image.image || texture->format == VK_FORMAT_R8_UNORM ||
        rgba.size() != static_cast<usize>(texture->width) * texture->height * 4)
        return false;

    const VkDeviceSize bytes = textureByteSize(texture->width, texture->height, texture->bytesPerTexel);
    AllocatedBuffer readback =
        _memory.createBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE, VMA_MEMORY_USAGE_AUTO,
                             VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
    INK_DEFER
    {
        _memory.destroyBuffer(readback);
    };

    //! After the uploads already in the batch, and after every frame submitted so far.
    VkCommandBuffer cmd = _uploads.commands();
    const VkImage image = texture->image.image;
    recordTransition(cmd, {.image = image, .from = ImageUse::Sampled, .to = ImageUse::TransferSrc});
    const VkBufferImageCopy region{
        .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .imageExtent = {texture->width, texture->height, 1},
    };
    vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
    recordTransition(cmd, {.image = image, .from = ImageUse::TransferSrc, .to = ImageUse::Sampled});
    recordMemoryBarrier(cmd, {VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT},
                        {VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT});
    _uploads.flush();
    _queue.waitSubmitted();
    VK_RESULT_CHECK(vmaInvalidateAllocation(_memory.getAllocator(), readback.allocation, 0, bytes));

    const auto *source = static_cast<const u8 *>(readback.mappedData);
    if (texture->format != VK_FORMAT_R16G16B16A16_SFLOAT)
    {
        std::memcpy(rgba.data(), source, rgba.size());
        return true;
    }
    for (usize i = 0; i < rgba.size(); ++i)
    {
        u16 half = 0;
        std::memcpy(&half, source + i * 2, sizeof(half));
        const f32 value = halfToFloat(half);
        rgba[i] = value > 0.0f ? static_cast<u8>(std::lround(std::min(value, 1.0f) * 255.0f)) : u8{0};
    }
    return true;
}

VkTextureManager::TextureId VkTextureManager::createTexture(u32 width, u32 height, VkFormat format, const void *pixels,
                                                            u32 mipLevels, const SamplerDesc &sampler,
                                                            VkImageUsageFlags extraUsage, TextureId replace)
{
    const u32 bytesPerTexel = formatBytes(format);
    const VkDeviceSize imageBytes = textureByteSize(width, height, bytesPerTexel);
    if (imageBytes == 0 || _textures.size() >= std::numeric_limits<TextureId>::max())
    {
        INK_ERROR << "VkTextureManager: invalid texture dimensions or exhausted texture ids";
        return kInvalidTextureId;
    }
    const VkPhysicalDeviceProperties *properties = nullptr;
    vmaGetPhysicalDeviceProperties(_memory.getAllocator(), &properties);
    if (width > properties->limits.maxImageDimension2D || height > properties->limits.maxImageDimension2D)
    {
        INK_ERROR << "VkTextureManager: texture dimensions exceed the device limit";
        return kInvalidTextureId;
    }

    TextureData textureData{};
    textureData.width = width;
    textureData.height = height;
    textureData.format = format;
    textureData.bytesPerTexel = bytesPerTexel;
    textureData.mipLevels = mipLevels;

    VkUploadQueue::Staged source;
    TextureId id = kInvalidTextureId;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    try
    {
        // NOLINTNEXTLINE(bugprone-signed-bitwise): Vulkan flag bits are C enums.
        const VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                        (mipLevels > 1 ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0u) | extraUsage;
        textureData.image = _memory.createImage2D(format, {width, height}, VK_SAMPLE_COUNT_1_BIT, usage, mipLevels);
        textureData.view =
            createImageView(_device, textureData.image.image, format, VK_IMAGE_ASPECT_COLOR_BIT, mipLevels,
                            format == VK_FORMAT_R8_UNORM ? kCoverageSwizzle : VkComponentMapping{});
        textureData.sampler = samplerFor(sampler);
        if (pixels)
            source = _uploads.stage({static_cast<const std::byte *>(pixels), static_cast<usize>(imageBytes)});
        cmd = _uploads.commands();
        id = store(textureData, replace);
    }
    catch (...)
    {
        // No commands reference this image until every fallible allocation succeeds.
        destroyTextureData(textureData);
        throw;
    }

    const VkImage image = textureData.image.image;
    recordTransition(cmd,
                     {.image = image, .from = ImageUse::None, .to = ImageUse::TransferDst, .mipLevels = mipLevels});
    if (pixels)
        recordRegionCopy(cmd, source, image, 0, 0, width, height);
    else
    {
        // Device-side clear avoids staging an entire empty atlas.
        const VkClearColorValue transparentBlack{{0.0f, 0.0f, 0.0f, 0.0f}};
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &transparentBlack, 1, &range);
    }

    if (mipLevels > 1)
        recordMipChain(cmd, image, width, height, mipLevels);
    else
        recordTransition(cmd, {.image = image, .from = ImageUse::TransferDst, .to = ImageUse::Sampled});
    return id;
}

void VkTextureManager::recordMipChain(VkCommandBuffer cmd, VkImage image, u32 width, u32 height, u32 mipLevels)
{
    auto sourceWidth = static_cast<i32>(width);
    auto sourceHeight = static_cast<i32>(height);
    for (u32 level = 1; level < mipLevels; ++level)
    {
        const i32 targetWidth = std::max(sourceWidth / 2, 1);
        const i32 targetHeight = std::max(sourceHeight / 2, 1);
        recordTransition(
            cmd, {.image = image, .from = ImageUse::TransferDst, .to = ImageUse::TransferSrc, .baseMip = level - 1});
        const VkImageBlit blit{
            .srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, 1},
            .srcOffsets = {{0, 0, 0}, {sourceWidth, sourceHeight, 1}},
            .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1},
            .dstOffsets = {{0, 0, 0}, {targetWidth, targetHeight, 1}},
        };
        vkCmdBlitImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                       &blit, VK_FILTER_LINEAR);
        sourceWidth = targetWidth;
        sourceHeight = targetHeight;
    }
    //! Every level but the last ended as a blit source. Moved together, once, rather than one wait per level.
    const std::array<ImageTransition, 2> toSampled{
        ImageTransition{.image = image,
                        .from = ImageUse::TransferSrc,
                        .to = ImageUse::Sampled,
                        .baseMip = 0,
                        .mipLevels = mipLevels - 1},
        ImageTransition{
            .image = image, .from = ImageUse::TransferDst, .to = ImageUse::Sampled, .baseMip = mipLevels - 1}};
    recordTransitions(cmd, toSampled);
}

void VkTextureManager::updateRegion(TextureId id, u32 x, u32 y, u32 width, u32 height, const u8 *rgba)
{
    updateRegion(id, x, y, width, height, rgba, VK_FORMAT_R8G8B8A8_UNORM);
}

void VkTextureManager::updateCoverageRegion(TextureId id, u32 x, u32 y, u32 width, u32 height, const u8 *coverage)
{
    updateRegion(id, x, y, width, height, coverage, VK_FORMAT_R8_UNORM);
}

void VkTextureManager::updateRegion(TextureId id, u32 x, u32 y, u32 width, u32 height, const u8 *pixels,
                                    VkFormat format)
{
    if (!pixels || width == 0 || height == 0)
        return;

    if (id == kInvalidTextureId || id > _textures.size())
    {
        INK_ERROR << "VkTextureManager: updateRegion on an unknown texture id " << id;
        return;
    }

    TextureData &textureData = _textures[id - 1];
    //! Colour updates are RGBA8 bytes, which an sRGB texture takes as they are; a mip chain would go stale.
    if ((textureData.format == VK_FORMAT_R8_UNORM) != (format == VK_FORMAT_R8_UNORM) ||
        textureData.bytesPerTexel != formatBytes(format) || textureData.mipLevels > 1 || textureData.attachment)
    {
        INK_ERROR << "VkTextureManager: updateRegion does not match the format of texture " << id
                  << ", or the texture is mipmapped";
        return;
    }
    if (!regionFits(x, y, width, height, textureData.width, textureData.height))
    {
        INK_ERROR << "VkTextureManager: updateRegion rectangle exceeds the bounds of texture " << id;
        return;
    }

    const VkDeviceSize regionBytes = textureByteSize(width, height, textureData.bytesPerTexel);

    const VkUploadQueue::Staged source =
        _uploads.stage({reinterpret_cast<const std::byte *>(pixels), static_cast<usize>(regionBytes)});
    VkCommandBuffer cmd = _uploads.commands();
    const VkImage image = textureData.image.image;
    recordTransition(cmd, {.image = image, .from = ImageUse::Sampled, .to = ImageUse::TransferDst});
    recordRegionCopy(cmd, source, image, x, y, width, height);
    recordTransition(cmd, {.image = image, .from = ImageUse::TransferDst, .to = ImageUse::Sampled});
}

const VkTextureManager::TextureData *VkTextureManager::getTexture(TextureId id) const noexcept
{
    if (id == kInvalidTextureId || id > _textures.size())
        return nullptr;
    return &_textures[id - 1];
}

VkSampler VkTextureManager::samplerFor(const SamplerDesc &desc)
{
    const auto existing = std::ranges::find(_samplers, desc, &std::pair<SamplerDesc, VkSampler>::first);
    if (existing != _samplers.end())
        return existing->second;

    const f32 anisotropy = std::clamp(desc.maxAnisotropy, 1.0f, _maxAnisotropy);
    const VkSamplerCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = vulkanFilter(desc.magFilter),
        .minFilter = vulkanFilter(desc.minFilter),
        .mipmapMode =
            desc.mipFilter == TextureFilter::Nearest ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR,
        .addressModeU = vulkanWrap(desc.wrapU),
        .addressModeV = vulkanWrap(desc.wrapV),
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
    _samplers.emplace_back(desc, sampler);
    return sampler;
}

void VkTextureManager::recordRegionCopy(VkCommandBuffer cmd, const VkUploadQueue::Staged &source, VkImage image, u32 x,
                                        u32 y, u32 width, u32 height)
{
    //! bufferRowLength 0: rows are tightly packed at the region's own width, which is how callers stage them.
    const VkBufferImageCopy region{
        .bufferOffset = source.offset,
        .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .imageOffset = {static_cast<i32>(x), static_cast<i32>(y), 0},
        .imageExtent = {width, height, 1},
    };
    vkCmdCopyBufferToImage(cmd, source.buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
}

} // namespace vk
} // namespace aura3d
