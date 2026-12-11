// How a surface is bound on WebGPU: a bind group per material, made once and kept. bindless.wgsl is Vulkan's side of
// the same functions.
//
// https://toji.dev/webgpu-best-practices/bind-groups.html

// #include "material.wgsl"

@group(1) @binding(0) var<uniform> boundMaterial : Material;
@group(1) @binding(1) var albedoMap : texture_2d<f32>;
@group(1) @binding(2) var albedoSampler : sampler;
@group(1) @binding(3) var normalMap : texture_2d<f32>;
@group(1) @binding(4) var normalSampler : sampler;
@group(1) @binding(5) var metallicRoughnessMap : texture_2d<f32>;
@group(1) @binding(6) var metallicRoughnessSampler : sampler;
@group(1) @binding(7) var emissiveMap : texture_2d<f32>;
@group(1) @binding(8) var emissiveSampler : sampler;

fn surfaceMaterial() -> Material {
    return boundMaterial;
}
fn sampleAlbedo(uv : vec2f) -> vec4f {
    return textureSample(albedoMap, albedoSampler, uv);
}
fn sampleNormal(uv : vec2f) -> vec4f {
    return textureSample(normalMap, normalSampler, uv);
}
fn sampleMetallicRoughness(uv : vec2f) -> vec4f {
    return textureSample(metallicRoughnessMap, metallicRoughnessSampler, uv);
}
fn sampleEmissive(uv : vec2f) -> vec4f {
    return textureSample(emissiveMap, emissiveSampler, uv);
}
