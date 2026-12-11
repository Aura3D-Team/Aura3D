// A render target read back through a texture, inverted.
@group(0) @binding(0) var tex0 : texture_2d<f32>;
@group(0) @binding(1) var sam0 : sampler;

@fragment
fn fs_main(@location(0) uv : vec2f) -> @location(0) vec4f {
    return vec4f(1.0 - textureSample(tex0, sam0, uv).rgb, 1.0);
}
