// Halves one mip level into the next. WebGPU has neither a blit nor generateMipmaps(), so a pass per level does it; an
// sRGB view decodes and encodes around the filter, which keeps the average in linear light.
// https://webgpufundamentals.org/webgpu/lessons/webgpu-importing-textures.html#a-generating-mips-on-the-gpu

@group(0) @binding(0) var source : texture_2d<f32>;
@group(0) @binding(1) var linearSampler : sampler;

struct VertexOut {
    @builtin(position) clip : vec4f,
    @location(0) uv : vec2f,
}

// One triangle over the whole target, built from the vertex index.
@vertex
fn vs_main(@builtin(vertex_index) index : u32) -> VertexOut {
    let corner = vec2f(f32((index << 1u) & 2u), f32(index & 2u));
    return VertexOut(vec4f(corner * 2.0 - 1.0, 0.0, 1.0), vec2f(corner.x, 1.0 - corner.y));
}

@fragment
fn fs_main(in : VertexOut) -> @location(0) vec4f {
    return textureSampleLevel(source, linearSampler, in.uv, 0.0);
}
