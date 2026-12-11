// IRenderer::drawBatch(): unlit, textured, straight-alpha triangles (text, UI, lines, sprites).

struct Batch {
    transform : mat4x4f,
}

@group(0) @binding(0) var<uniform> batch : Batch;
@group(1) @binding(0) var colourMap : texture_2d<f32>;
@group(1) @binding(1) var colourSampler : sampler;

struct VertexOut {
    @builtin(position) clip : vec4f,
    @location(0) uv : vec2f,
    @location(1) color : vec4f,
}

@vertex
fn vs_main(@location(0) position : vec3f, @location(1) uv : vec2f, @location(2) color : vec4f) -> VertexOut {
    return VertexOut(batch.transform * vec4f(position, 1.0), uv, color);
}

@fragment
fn fs_main(in : VertexOut) -> @location(0) vec4f {
    return textureSample(colourMap, colourSampler, in.uv) * in.color;
}
