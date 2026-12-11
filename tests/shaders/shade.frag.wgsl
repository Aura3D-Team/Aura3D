// WebGPU's side of shade.frag. A depth map is a type of its own here, which PipelineDesc::depthTextures declares.
@group(0) @binding(0) var tex0 : texture_depth_2d;
@group(0) @binding(1) var sam0 : sampler;

@fragment
fn fs_main(@location(0) uv : vec2f) -> @location(0) vec4f {
    let depth = textureSample(tex0, sam0, uv);
    return vec4f(depth, select(0.0, 1.0, depth < 0.9), 0.0, 1.0);
}
