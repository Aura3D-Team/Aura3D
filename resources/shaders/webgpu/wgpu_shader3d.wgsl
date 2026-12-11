// The lit scene shader of the WebGPU backend; wgpu_pbr.wgsl is compiled in front of it.
//
// One vertex shader serves single, instanced and GPU-driven draws alike: every draw reads its matrices from a storage
// buffer at instance_index, which counts from the draw's firstInstance. A draw therefore switches no bind group, only
// its firstInstance: https://www.w3.org/TR/WGSL/#built-in-values-instance_index

struct Camera {
    viewProj : mat4x4f,
    position : vec4f,
}

// Mirrors aura3d::InstanceTransform: the normal matrix is the first three columns of the second member.
struct Instance {
    model : mat4x4f,
    normal : mat4x4f,
}

// Mirrors aura3d::gfx::MaterialUniforms, whose bindless indices mean nothing here.
struct Material {
    tint : vec4f,
    emissive : vec3f,
    roughness : f32,
    metallic : f32,
    maps : u32,
    unused0 : vec2u,
    unused1 : vec4u,
}

// Ordered by how often they change, as the groups' numbers should be:
// https://toji.dev/webgpu-best-practices/bind-groups.html
@group(0) @binding(0) var<uniform> camera : Camera;
// Group 0 binding 1 is wgpu_pbr.wgsl's lighting.

@group(1) @binding(0) var<storage, read> instances : array<Instance>;

@group(2) @binding(0) var<uniform> material : Material;
@group(2) @binding(1) var albedoMap : texture_2d<f32>;
@group(2) @binding(2) var albedoSampler : sampler;
@group(2) @binding(3) var normalMap : texture_2d<f32>;
@group(2) @binding(4) var normalSampler : sampler;
@group(2) @binding(5) var metallicRoughnessMap : texture_2d<f32>;
@group(2) @binding(6) var metallicRoughnessSampler : sampler;
@group(2) @binding(7) var emissiveMap : texture_2d<f32>;
@group(2) @binding(8) var emissiveSampler : sampler;

struct VertexIn {
    @location(0) position : vec3f,
    @location(1) uv : vec2f,
    @location(2) color : vec4f,
    @location(3) normal : vec3f,
    @builtin(instance_index) instance : u32,
}

struct VertexOut {
    @builtin(position) clip : vec4f,
    @location(0) uv : vec2f,
    @location(1) color : vec4f,
    @location(2) normal : vec3f,
    @location(3) position : vec3f,
}

@vertex
fn vs_main(in : VertexIn) -> VertexOut {
    let instance = &instances[in.instance];
    let world = instance.model * vec4f(in.position, 1.0);
    let normal = instance.normal;

    var out : VertexOut;
    out.clip = camera.viewProj * world;
    out.uv = in.uv;
    out.color = in.color;
    out.normal = mat3x3f(normal[0].xyz, normal[1].xyz, normal[2].xyz) * in.normal;
    out.position = world.xyz;
    return out;
}

@fragment
fn fs_main(in : VertexOut) -> @location(0) vec4f {
    let albedo = textureSample(albedoMap, albedoSampler, in.uv) * in.color * material.tint;

    var normal = normalize(in.normal);
    if ((material.maps & kNormalMap) != 0u) {
        normal = perturbNormal(normal, in.position, in.uv, textureSample(normalMap, normalSampler, in.uv).rgb);
    }
    var roughness = material.roughness;
    var metallic = material.metallic;
    if ((material.maps & kMetallicRoughnessMap) != 0u) {
        let mr = textureSample(metallicRoughnessMap, metallicRoughnessSampler, in.uv);
        roughness *= mr.g;
        metallic *= mr.b;
    }
    var emissive = material.emissive;
    if ((material.maps & kEmissiveMap) != 0u) {
        emissive *= textureSample(emissiveMap, emissiveSampler, in.uv).rgb;
    }

    let surface =
        Surface(albedo.rgb, normal, normalize(camera.position.xyz - in.position), in.position, roughness, metallic);
    return vec4f(shadeLights(surface) + emissive, albedo.a);
}
