// How a surface is bound on Vulkan: every texture in one array and every material in one buffer, bound once per command
// buffer, so a draw only says which ones it wants. WebGPU has neither an array of textures nor immediates in its
// standard, so there bind_groups.wgsl supplies the same functions.
//
// https://docs.vulkan.org/samples/latest/samples/extensions/descriptor_indexing/README.html
enable wgpu_binding_array;

// #include "material.wgsl"

// Push constants. `transform` is a batch's; the scene leaves it alone.
struct Draw {
    transform : mat4x4f,
    texture : u32,
    material : u32,
}
var<immediate> draw : Draw;

@group(1) @binding(0) var<storage, read> materials : array<Material>;
// As long as vk::kBindlessTextures and vk::kBindlessSamplers.
@group(1) @binding(1) var textures : binding_array<texture_2d<f32>, 4096>;
@group(1) @binding(2) var samplers : binding_array<sampler, 128>;

// A reference is a texture's index in the low half and its sampler's in the high one: textures share samplers, and a
// device has room for far fewer of those.
//
// Each index is spelled out from `draw`, or from the material it names, rather than passed to a function: the compiler
// then sees it is the same for the whole draw, and asks no device feature for indices that are not.
// https://docs.vulkan.org/spec/latest/appendices/glossary.html#glossary-dynamically-uniform
fn sampleAlbedo(uv : vec2f) -> vec4f {
    return textureSample(textures[draw.texture & 0xffffu], samplers[draw.texture >> 16u], uv);
}
fn sampleNormal(uv : vec2f) -> vec4f {
    let reference = materials[draw.material].normalRef;
    return textureSample(textures[reference & 0xffffu], samplers[reference >> 16u], uv);
}
fn sampleMetallicRoughness(uv : vec2f) -> vec4f {
    let reference = materials[draw.material].metallicRoughnessRef;
    return textureSample(textures[reference & 0xffffu], samplers[reference >> 16u], uv);
}
fn sampleEmissive(uv : vec2f) -> vec4f {
    let reference = materials[draw.material].emissiveRef;
    return textureSample(textures[reference & 0xffffu], samplers[reference >> 16u], uv);
}

fn surfaceMaterial() -> Material {
    return materials[draw.material];
}
fn batchTransform() -> mat4x4f {
    return draw.transform;
}
