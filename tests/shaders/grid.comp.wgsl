// WebGPU's side of grid.comp: buffers at group 0, the constants a uniform buffer at group 1.
struct Instance {
    model : mat4x4f,
    normal : mat4x4f,
}

struct DrawArgs {
    indexCount : u32,
    instanceCount : atomic<u32>,
    firstIndex : u32,
    vertexOffset : i32,
    firstInstance : u32,
}

struct Constants {
    count : u32,
    columns : u32,
    spacing : f32,
    scale : f32,
}

@group(0) @binding(0) var<storage, read_write> instances : array<Instance>;
@group(0) @binding(1) var<storage, read_write> args : DrawArgs;
@group(1) @binding(0) var<uniform> constants : Constants;

@compute @workgroup_size(64)
fn main(@builtin(global_invocation_id) id : vec3u) {
    let i = id.x;
    if (i >= constants.count || (i & 1u) != 0u) {
        return;
    }
    let slot = atomicAdd(&args.instanceCount, 1u);
    let middle = f32(constants.columns - 1u) * 0.5;
    let at = (vec2f(f32(i % constants.columns), f32(i / constants.columns)) - middle) * constants.spacing;
    let s = constants.scale;
    instances[slot].model = mat4x4f(vec4f(s, 0, 0, 0), vec4f(0, s, 0, 0), vec4f(0, 0, s, 0), vec4f(at, 0.0, 1.0));
    instances[slot].normal = mat4x4f(vec4f(1, 0, 0, 0), vec4f(0, 1, 0, 0), vec4f(0, 0, 1, 0), vec4f(0, 0, 0, 1));
}
