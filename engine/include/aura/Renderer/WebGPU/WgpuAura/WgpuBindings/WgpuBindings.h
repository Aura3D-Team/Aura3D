#ifndef WGPUBINDINGS_H
#define WGPUBINDINGS_H

#pragma once

#include <span>

#include "aura/Renderer/WebGPU/WgpuAura/WgpuDevice/WgpuDevice.h"

namespace aura3d
{
namespace webgpu
{

/**
 * @file WgpuBindings.h
 * @brief Bind group layouts and bind groups, an entry at a time.
 *
 * https://www.w3.org/TR/webgpu/#bindgroup-creation
 */

/// @name What a shader declares
/// @{
/// @p bytes is the least a binding must show, 0 to have it checked against the shader at each draw.
[[nodiscard]] WGPUBindGroupLayoutEntry uniformEntry(u32 binding, WGPUShaderStage stages, u64 bytes, bool dynamicOffset);
[[nodiscard]] WGPUBindGroupLayoutEntry storageEntry(u32 binding, WGPUShaderStage stages, WGPUBufferBindingType type);
[[nodiscard]] WGPUBindGroupLayoutEntry textureEntry(u32 binding, WGPUShaderStage stages, bool depth = false);
[[nodiscard]] WGPUBindGroupLayoutEntry samplerEntry(u32 binding, WGPUShaderStage stages, bool depth = false);
/// @}

/// @name What is bound there
/// @{
[[nodiscard]] WGPUBindGroupEntry boundBuffer(u32 binding, WGPUBuffer buffer, u64 bytes = WGPU_WHOLE_SIZE);
[[nodiscard]] WGPUBindGroupEntry boundTexture(u32 binding, WGPUTextureView view);
[[nodiscard]] WGPUBindGroupEntry boundSampler(u32 binding, WGPUSampler sampler);
/// @}

[[nodiscard]] Ref<WGPUBindGroupLayout> createBindGroupLayout(const WgpuDevice &device,
                                                             std::span<const WGPUBindGroupLayoutEntry> entries);
[[nodiscard]] Ref<WGPUPipelineLayout> createPipelineLayout(const WgpuDevice &device,
                                                           std::span<const WGPUBindGroupLayout> groups);
[[nodiscard]] Ref<WGPUBindGroup> createBindGroup(const WgpuDevice &device, WGPUBindGroupLayout layout,
                                                 std::span<const WGPUBindGroupEntry> entries);

} // namespace webgpu
} // namespace aura3d

#endif // WGPUBINDINGS_H
