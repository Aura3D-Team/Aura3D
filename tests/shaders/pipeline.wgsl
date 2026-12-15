// texN at group 0 binding 2N, its sampler at 2N + 1; buffer N at group 1 binding N.
// #include "transform.wgsl"

@group(0) @binding(0) var tex0 : texture_2d<f32>;
@group(0) @binding(1) var sam0 : sampler;
@group(1) @binding(0) var<uniform> palette : array<vec4f, 4>;

@fragment
fn fs_main(@location(0) uv : vec2f) -> @location(0) vec4f {
    let blue = textureSample(tex0, sam0, uv).b * palette[1].z + palette[2].z;
    return vec4f(uv * constants.tint.xy, blue, 1.0);
}
