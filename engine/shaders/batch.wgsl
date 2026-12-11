// IRenderer::drawBatch(): unlit, textured, straight-alpha triangles (text, UI, lines, sprites).
//
// batchTransform() and sampleAlbedo() come from the backend's side: bindless.wgsl or batch_webgpu.wgsl.

struct VertexOut {
    @builtin(position) clip : vec4f,
    @location(0) uv : vec2f,
    @location(1) color : vec4f,
}

@vertex
fn vs_main(@location(0) position : vec3f, @location(1) uv : vec2f, @location(2) color : vec4f) -> VertexOut {
    return VertexOut(batchTransform() * vec4f(position, 1.0), uv, color);
}

@fragment
fn fs_main(in : VertexOut) -> @location(0) vec4f {
    return sampleAlbedo(in.uv) * in.color;
}
