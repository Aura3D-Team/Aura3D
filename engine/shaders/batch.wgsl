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

// IRenderer::drawQuads(): one gfx::Quad per instance, drawn as a four-vertex strip with fs_main.
// The decodes are gfx::packSize(), packColor() and packUv() reversed; expandQuads() mirrors them on the CPU.
//   Attribute formats: https://www.w3.org/TR/webgpu/#enumdef-gpuvertexformat
//   vertex_index:      https://www.w3.org/TR/WGSL/#built-in-values-vertex_index
@vertex
fn vs_quad(@builtin(vertex_index) vertex : u32, @location(0) position : vec2f, @location(1) size : vec2f,
           @location(2) encoded : vec4f, @location(3) rect : vec4u) -> VertexOut {
    // Strip order (0,0) (1,0) (0,1) (1,1), from the index's bits: no array a backend might spill to memory.
    let corner = vec2f(f32(vertex & 1u), f32(vertex >> 1u));
    // 65535 stands for 1, so every texel edge of a power-of-two texture is exact.
    let uv = select(vec4f(rect) / 65536.0, vec4f(1.0), rect == vec4u(65535u));
    // sRGB8 RGB keeps dark shades' precision; blending stays linear. The sRGB EOTF:
    // https://registry.khronos.org/DataFormat/specs/1.3/dataformat.1.3.html#TRANSFER_SRGB
    let low = encoded.rgb / 12.92;
    let high = pow((encoded.rgb + 0.055) / 1.055, vec3f(2.4));
    let color = vec4f(select(high, low, encoded.rgb <= vec3f(0.04045)), encoded.a);
    return VertexOut(batchTransform() * vec4f(position + corner * size, 0.0, 1.0), mix(uv.xy, uv.zw, corner), color);
}
