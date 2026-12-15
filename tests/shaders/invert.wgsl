// No vertex input: one triangle covering the target, from the vertex index.
struct Out {
    @builtin(position) position : vec4f,
    @location(0) uv : vec2f,
}

@vertex
fn vs_main(@builtin(vertex_index) index : u32) -> Out {
    let corner = vec2f(f32((index << 1u) & 2u), f32(index & 2u));
    return Out(vec4f(corner * 2.0 - 1.0, 0.0, 1.0), vec2f(corner.x, 1.0 - corner.y));
}

// A render target read back through a texture, inverted.
@group(0) @binding(0) var tex0 : texture_2d<f32>;
@group(0) @binding(1) var sam0 : sampler;

@fragment
fn fs_main(@location(0) uv : vec2f) -> @location(0) vec4f {
    return vec4f(1.0 - textureSample(tex0, sam0, uv).rgb, 1.0);
}
