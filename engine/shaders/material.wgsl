// A surface's factors, as every backend stores them.

const kNormalMap : u32 = 1u;
const kMetallicRoughnessMap : u32 = 2u;
const kEmissiveMap : u32 = 4u;

// Mirrors aura3d::gfx::MaterialUniforms. The references are Vulkan's (see bindless.wgsl); elsewhere nothing reads them.
struct Material {
    tint : vec4f,
    emissive : vec3f,
    roughness : f32,
    metallic : f32,
    maps : u32, // which of the k*Map textures there are
    normalRef : u32,
    metallicRoughnessRef : u32,
    emissiveRef : u32,
    pad0 : u32,
    pad1 : u32,
    pad2 : u32,
}
