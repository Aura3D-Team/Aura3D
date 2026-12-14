#include "aura/Renderer/WebGPU/WgpuAura/WgpuBindings/WgpuBindings.h"

namespace aura3d
{
namespace webgpu
{

WGPUBindGroupLayoutEntry uniformEntry(u32 binding, WGPUShaderStage stages, u64 bytes, bool dynamicOffset)
{
    WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    entry.binding = binding;
    entry.visibility = stages;
    entry.buffer.type = WGPUBufferBindingType_Uniform;
    entry.buffer.hasDynamicOffset = dynamicOffset;
    entry.buffer.minBindingSize = bytes;
    return entry;
}

WGPUBindGroupLayoutEntry storageEntry(u32 binding, WGPUShaderStage stages, WGPUBufferBindingType type)
{
    WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    entry.binding = binding;
    entry.visibility = stages;
    entry.buffer.type = type;
    return entry;
}

WGPUBindGroupLayoutEntry textureEntry(u32 binding, WGPUShaderStage stages, bool depth)
{
    WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    entry.binding = binding;
    entry.visibility = stages;
    entry.texture.sampleType = depth ? WGPUTextureSampleType_Depth : WGPUTextureSampleType_Float;
    entry.texture.viewDimension = WGPUTextureViewDimension_2D;
    return entry;
}

WGPUBindGroupLayoutEntry samplerEntry(u32 binding, WGPUShaderStage stages, bool depth)
{
    WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
    entry.binding = binding;
    entry.visibility = stages;
    entry.sampler.type = depth ? WGPUSamplerBindingType_NonFiltering : WGPUSamplerBindingType_Filtering;
    return entry;
}

WGPUBindGroupEntry boundBuffer(u32 binding, WGPUBuffer buffer, u64 bytes)
{
    WGPUBindGroupEntry entry = WGPU_BIND_GROUP_ENTRY_INIT;
    entry.binding = binding;
    entry.buffer = buffer;
    entry.size = bytes;
    return entry;
}

WGPUBindGroupEntry boundTexture(u32 binding, WGPUTextureView view)
{
    WGPUBindGroupEntry entry = WGPU_BIND_GROUP_ENTRY_INIT;
    entry.binding = binding;
    entry.textureView = view;
    return entry;
}

WGPUBindGroupEntry boundSampler(u32 binding, WGPUSampler sampler)
{
    WGPUBindGroupEntry entry = WGPU_BIND_GROUP_ENTRY_INIT;
    entry.binding = binding;
    entry.sampler = sampler;
    return entry;
}

Ref<WGPUBindGroupLayout> createBindGroupLayout(const WgpuDevice &device,
                                               std::span<const WGPUBindGroupLayoutEntry> entries)
{
    WGPUBindGroupLayoutDescriptor descriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    descriptor.entries = entries.data();
    descriptor.entryCount = entries.size();
    return Ref{wgpuDeviceCreateBindGroupLayout(device.device(), &descriptor)};
}

Ref<WGPUPipelineLayout> createPipelineLayout(const WgpuDevice &device, std::span<const WGPUBindGroupLayout> groups)
{
    WGPUPipelineLayoutDescriptor descriptor = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    descriptor.bindGroupLayouts = groups.data();
    descriptor.bindGroupLayoutCount = groups.size();
    return Ref{wgpuDeviceCreatePipelineLayout(device.device(), &descriptor)};
}

Ref<WGPUBindGroup> createBindGroup(const WgpuDevice &device, WGPUBindGroupLayout layout,
                                   std::span<const WGPUBindGroupEntry> entries)
{
    WGPUBindGroupDescriptor descriptor = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    descriptor.layout = layout;
    descriptor.entries = entries.data();
    descriptor.entryCount = entries.size();
    return Ref{wgpuDeviceCreateBindGroup(device.device(), &descriptor)};
}

} // namespace webgpu
} // namespace aura3d
