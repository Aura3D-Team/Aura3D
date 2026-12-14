// The lit scene shader of both GPU backends. What a material and its textures are bound to is the one thing that differs
// between them: bindless.wgsl and bind_groups.wgsl supply surfaceMaterial() and the sample*() functions.
//
// One vertex shader serves single, instanced and GPU-driven draws alike: every draw reads its matrices from a storage
// buffer at instance_index, which counts from the draw's firstInstance. A draw therefore switches no bind group, only
// its firstInstance: https://www.w3.org/TR/WGSL/#built-in-values-instance_index

// #include "frame.wgsl"
// #include "pbr.wgsl"

// Mirrors aura3d::InstanceTransform: the normal matrix is the first three columns of the second member.
struct Instance {
    model : mat4x4f,
    normal : mat4x4f,
}

@group(2) @binding(0) var<storage, read> instances : array<Instance>;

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
    return VertexOut(camera.viewProj * world, in.uv, in.color,
                     mat3x3f(normal[0].xyz, normal[1].xyz, normal[2].xyz) * in.normal, world.xyz);
}

@fragment
fn fs_main(in : VertexOut) -> @location(0) vec4f {
    let material = surfaceMaterial();
    let albedo = sampleAlbedo(in.uv) * in.color * material.tint;

    var normal = normalize(in.normal);
    if ((material.maps & kNormalMap) != 0u) {
        normal = perturbNormal(normal, in.position, in.uv, sampleNormal(in.uv).rgb);
    }
    var roughness = material.roughness;
    var metallic = material.metallic;
    if ((material.maps & kMetallicRoughnessMap) != 0u) {
        let mr = sampleMetallicRoughness(in.uv);
        roughness *= mr.g;
        metallic *= mr.b;
    }
    var emissive = material.emissive;
    if ((material.maps & kEmissiveMap) != 0u) {
        emissive *= sampleEmissive(in.uv).rgb;
    }

    let surface =
        Surface(albedo.rgb, normal, normalize(camera.position.xyz - in.position), in.position, roughness, metallic);
    return vec4f(shadeLights(surface) + emissive, albedo.a);
}
