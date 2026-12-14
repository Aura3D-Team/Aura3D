// A mesh placed by the Constants every pipeline here but invert.wgsl takes, at group 2.
struct Constants {
    viewProj : mat4x4f,
    tint : vec4f,
}
@group(2) @binding(0) var<uniform> constants : Constants;

struct Out {
    @builtin(position) position : vec4f,
    @location(0) uv : vec2f,
}

@vertex
fn vs_main(@location(0) position : vec3f, @location(1) uv : vec2f) -> Out {
    return Out(constants.viewProj * vec4f(position, 1.0), uv);
}
